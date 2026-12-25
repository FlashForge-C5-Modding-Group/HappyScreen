#include "afc_backend.h"
#include "mmu_tools.h"
#include "state.h"
#include "logger.h"

#include <algorithm>
#include <cctype>
#include <map>

bool AfcBackend::detect() {
  json &objs = State::get_instance()->get_data("/printer_objs/objects"_json_pointer);
  if (!objs.is_array()) {
    return false;
  }
  return std::any_of(objs.begin(), objs.end(), [](const json &o) {
    return o.is_string() && o.template get<std::string>() == "AFC";
  });
}

bool AfcBackend::owns_update(json &j) {
  const json &status = changed_status(j);
  if (!status.is_object()) {
    return false;
  }
  for (auto &el : status.items()) {
    if (el.key().rfind("AFC", 0) == 0) {
      return true;
    }
  }
  return false;
}

// AFC's current_state is a closed enum (AFC.py State): Initialized, Idle,
// Error, Loading, Unloading, ToolSwap, ToolDock, ToolPickup, Ejecting, Moving,
// Restoring. Anything outside the resting states means the unit is mid-
// operation, so an unrecognised one maps to Moving rather than Idle.
static MmuActivity afc_activity(const std::string &state, bool error) {
  if (error || state == "Error") {
    return MmuActivity::Error;
  }
  if (state.empty() || state == "Idle" || state == "Initialized") {
    return MmuActivity::Idle;
  }
  if (state == "Loading") {
    return MmuActivity::Loading;
  }
  if (state == "Unloading") {
    return MmuActivity::Unloading;
  }
  if (state == "ToolSwap") {
    return MmuActivity::Swapping;
  }
  if (state == "Ejecting") {
    return MmuActivity::Ejecting;
  }
  return MmuActivity::Moving;
}

// "extruder" is head 0, "extruder2" head 2
static int head_number(const std::string &extruder) {
  size_t i = extruder.size();
  while (i > 0 && std::isdigit((unsigned char)extruder[i - 1])) {
    i--;
  }
  return i < extruder.size() && extruder.size() - i < 4 ? std::stoi(extruder.substr(i)) : 0;
}

static std::string text_field(const json &j, const char *key) {
  const auto it = j.find(key);
  return it != j.end() && it->is_string() ? it->template get<std::string>() : "";
}

void AfcBackend::refresh() {
  State *state = State::get_instance();
  json &afc = state->get_data("/printer_state/AFC"_json_pointer);

  filament_info = false;
  slots.clear();
  lane_ids.clear();
  loaded_slot = -1;
  moving_slot = -1;
  activity = MmuActivity::Idle;
  message = "";
  message_error = false;
  error = false;
  bypass = false;
  multiple_mapping = false;

  // AFC drives its own toolchanges during a print; nothing the panel offers
  // may cut into that
  json &pstat = state->get_data("/printer_state/print_stats/state"_json_pointer);
  printing = pstat.is_string() && pstat.template get<std::string>() == "printing";

  if (!afc.is_object()) {
    return;
  }

  std::string current_load;
  auto &load_j = afc["/current_load"_json_pointer];
  if (load_j.is_string()) {
    current_load = load_j.template get<std::string>();
  }

  // message is a {message, type} pair. Reading it with a nested json pointer
  // would throw if AFC ever published something else there, and a throw on the
  // websocket thread takes the UI down, so resolve it a level at a time.
  auto msg_it = afc.find("message");
  if (msg_it != afc.end() && msg_it->is_object()) {
    auto text = msg_it->find("message");
    if (text != msg_it->end() && text->is_string()) {
      message = text->template get<std::string>();
    }
    // AFC tags queued messages "error" or "warning"; only the former is a fault
    auto type = msg_it->find("type");
    message_error = type != msg_it->end() && type->is_string() &&
                    type->template get<std::string>() == "error";
  }

  // AFC also sends an error to the console, so PromptPanel's banner already
  // shows it. Pop it from the queue here so the panel doesn't show it again and
  // it doesn't hide the messages behind it.
  if (message_error && !message.empty()) {
    if (message != acked_error) {
      acked_error = message;
      dismiss_message();
    }
    message.clear();
  } else {
    acked_error.clear();
  }

  auto &err = afc["/error_state"_json_pointer];
  if (err.is_boolean()) {
    error = err.template get<bool>();
  }

  auto &mm = afc["/multiple_tool_mapping"_json_pointer];
  has_multiple_mapping = mm.is_boolean();
  multiple_mapping = has_multiple_mapping && mm.template get<bool>();

  auto &byp = afc["/bypass_state"_json_pointer];
  if (byp.is_boolean()) {
    bypass = byp.template get<bool>();
  }

  auto &cur_state = afc["/current_state"_json_pointer];
  activity = afc_activity(cur_state.is_string() ? cur_state.template get<std::string>() : "", error);
  if (error) {
    message_error = true;
  }

  // AFC reports spoolman as a bool (or a URL string in some versions)
  auto &spm = afc["/spoolman"_json_pointer];
  spoolman = (spm.is_boolean() && spm.template get<bool>()) ||
             (spm.is_string() && !spm.template get<std::string>().empty());

  // track_filament_weight is config only, and on unless set off
  json &track = state->get_data("/printer_state/configfile/settings/afc/track_filament_weight"_json_pointer);
  weight_tracked = !track.is_boolean() || track.template get<bool>();

  // Lane state lives in a per-lane klipper object whose name AFC does not
  // report ("AFC_lane lane1", "AFC_stepper lane1", ... across versions), so
  // index the object list once by the name after the space rather than
  // re-scanning it for every lane
  std::map<std::string, std::string> lane_objs;
  json &objects = state->get_data("/printer_objs/objects"_json_pointer);
  if (objects.is_array()) {
    for (auto &o : objects) {
      if (!o.is_string()) {
        continue;
      }
      const std::string obj_name = o.template get<std::string>();
      if (obj_name.rfind("AFC_", 0) != 0) {
        continue;
      }
      auto space = obj_name.find(' ');
      if (space == std::string::npos) {
        continue;
      }
      const std::string suffix = obj_name.substr(space + 1);
      if (lane_objs.count(suffix)) {
        continue;
      }
      json &st = state->get_data(json::json_pointer(fmt::format("/printer_state/{}", obj_name)));
      // hubs, extruders and buffers share the naming; only a lane reports these
      if (st.is_object() && (st.contains("load") || st.contains("prep"))) {
        lane_objs[suffix] = obj_name;
      }
    }
  }

  std::vector<std::string> runout; // per-slot runout lane name, resolved below
  auto &lane_names = afc["/lanes"_json_pointer];
  std::vector<std::string> names;
  std::map<std::string, std::string> lane_extruder;
  std::vector<std::string> heads;
  if (lane_names.is_array()) {
    for (auto &l : lane_names) {
      if (!l.is_string() || !lane_objs.count(l.template get<std::string>())) {
        continue;
      }
      const std::string lane_name = l.template get<std::string>();
      names.push_back(lane_name);
      const std::string extruder = text_field(
          state->get_data(json::json_pointer(fmt::format("/printer_state/{}", lane_objs[lane_name]))), "extruder");
      lane_extruder[lane_name] = extruder;
      if (std::find(heads.begin(), heads.end(), extruder) == heads.end()) {
        heads.push_back(extruder);
      }
    }
  }
  // Several heads: slots go in head order, a unit's lanes with the head it
  // feeds. AFC lists the heads' own lanes first, whatever their number.
  const bool several_heads = heads.size() > 1;
  if (several_heads) {
    std::stable_sort(names.begin(), names.end(), [&](const std::string &a, const std::string &b) {
      return head_number(lane_extruder[a]) < head_number(lane_extruder[b]);
    });
  }
  // "ACE2 ACE_1" is an ACE called ACE_1
  std::vector<std::string> aces;
  auto &units = afc["/units"_json_pointer];
  if (units.is_array()) {
    for (auto &u : units) {
      const std::string unit = u.is_string() ? u.template get<std::string>() : "";
      const size_t space = unit.find(' ');
      if (unit.rfind("ACE", 0) == 0 && space != std::string::npos) {
        aces.push_back(unit.substr(space + 1));
      }
    }
  }
  std::map<std::string, int> ace_slots;
  {
    for (const std::string &lane_name : names) {
      json &st = state->get_data(json::json_pointer(fmt::format("/printer_state/{}", lane_objs[lane_name])));
      MmuSlot slot;
      // "lane12" reads awkwardly as a title; show "Lane 12". Custom names,
      // which AFC also allows, pass through untouched.
      slot.name = lane_name;
      if (lane_name.rfind("lane", 0) == 0 && lane_name.size() > 4 &&
          std::all_of(lane_name.begin() + 4, lane_name.end(),
                      [](unsigned char c) { return std::isdigit(c); })) {
        slot.name = fmt::format("Lane {}", lane_name.substr(4));
        // an ACE's lanes by the slot number on the unit
        const std::string unit = text_field(st, "unit");
        const auto ace = std::find(aces.begin(), aces.end(), unit);
        if (ace != aces.end()) {
          const auto index = st.find("lane");
          const int count = ++ace_slots[unit];
          const int number = index != st.end() && index->is_number_integer() &&
                             index->template get<int>() > 0 ? index->template get<int>() : count;
          slot.name = aces.size() > 1 ? fmt::format("ACE {}-{}", ace - aces.begin() + 1, number)
                                      : fmt::format("ACE {}", number);
        }
      }
      if (several_heads) {
        slot.head = head_number(lane_extruder[lane_name]);
        // a head with no unit behind it is its own lane, named after the extruder
        slot.direct = lane_name.rfind("extruder", 0) == 0;
        if (slot.direct) {
          slot.name = fmt::format("Head T{}", slot.head);
        }
      }
      std::string runout_lane;
      // AFC published `map` as a string until 1.2.x, then as a list of the
      // T(n) macros mapped to the lane. Accept both.
      if (st.contains("map")) {
        const json &m = st["map"];
        if (m.is_string()) {
          slot.map = m.template get<std::string>();
        } else if (m.is_array()) {
          for (const auto &t : m) {
            if (!t.is_string()) {
              continue;
            }
            if (!slot.map.empty()) {
              slot.map += ",";
            }
            slot.map += t.template get<std::string>();
          }
        }
      }
      if (st.contains("runout_lane") && st["runout_lane"].is_string()) {
        runout_lane = st["runout_lane"].template get<std::string>();
      }
      if (st.contains("material") && st["material"].is_string()) {
        slot.material = st["material"].template get<std::string>();
      }
      // spoolman's, a spool tag's, or typed in; lanes that also have a filament_id
      // are of an AFC that takes one without spoolman
      slot.vendor = text_field(st, "spool_vendor");
      filament_info = filament_info || st.contains("filament_id");
      if (st.contains("color") && st["color"].is_string()) {
        slot.colour = st["color"].template get<std::string>();
        if (!slot.colour.empty() && slot.colour[0] == '#') {
          slot.colour.erase(0, 1);
        }
      }
      if (st.contains("prep") && st["prep"].is_boolean()) {
        slot.prepped = st["prep"].template get<bool>();
      }
      // `load` is AFC's own loadable test (AFC_lane.load_state): the lane's
      // load switch on a physical hub, loaded_to_hub on a virtual one. It is
      // exactly what TOOL_LOAD refuses on, so `ready` follows it and nothing
      // else -- loaded_to_hub can stay latched on a lane whose spool has run
      // out, and offering a load there just manufactures a lane failure.
      if (st.contains("load") && st["load"].is_boolean()) {
        slot.ready = st["load"].template get<bool>();
      }
      if (st.contains("tool_loaded") && st["tool_loaded"].is_boolean()) {
        slot.tool_loaded = st["tool_loaded"].template get<bool>();
      }
      if (st.contains("weight") && st["weight"].is_number()) {
        slot.weight = st["weight"].template get<int>();
      }
      if (st.contains("initial_weight") && st["initial_weight"].is_number()) {
        slot.full_weight = st["initial_weight"].template get<int>();
      }
      // A lane with a spoolman spool assigned has its colour and material
      // refetched from spoolman at every PREP, so a local edit here would
      // apply and then quietly revert. Spoolman owns it; edit it there.
      if (spoolman && st.contains("spool_id") && st["spool_id"].is_number()) {
        slot.spool_id = st["spool_id"].template get<int>();
        slot.can_configure = slot.spool_id < 0;
        if (slot.vendor.empty() && slot.spool_id > 0) {
          slot.vendor = spoolman_brand(slot.spool_id);
        }
      }

      slots.push_back(slot);
      lane_ids.push_back(lane_name);
      runout.push_back(runout_lane);
    }
  }

  // AFC keeps the last lane it moved in current_lane, and does not set it for an eject
  const std::string moving = activity == MmuActivity::Swapping ? text_field(afc, "next_lane")
                             : activity == MmuActivity::Loading || activity == MmuActivity::Unloading
                                 ? text_field(afc, "current_lane") : "";
  for (size_t i = 0; i < slots.size(); i++) {
    if (lane_ids[i] == current_load) {
      loaded_slot = (int)i;
    }
    if (lane_ids[i] == moving) {
      moving_slot = (int)i;
    }
    if (runout[i].empty()) {
      continue;
    }
    for (size_t b = 0; b < slots.size(); b++) {
      if (lane_ids[b] == runout[i]) { slots[i].backup = (int)b; break; }
    }
  }
}

bool AfcBackend::can_load(int slot) const {
  // TOOL_LOAD needs the lane loaded to its switch -- a spool sitting on PREP
  // alone is not loadable and AFC raises a lane failure if asked.
  //
  // AFC also wants the hub clear, but only reaches that check after unloading
  // whatever is in the tool, and a hub reads occupied precisely while a lane
  // is loaded through it. Testing it here would grey out every swap, so it is
  // left to AFC, which refuses with "Hub not clear when trying to load".
  return motion_ok() && valid(slot) && slots[slot].ready && !slots[slot].tool_loaded;
}

bool AfcBackend::can_unload(int slot) const {
  return motion_ok() && valid(slot) && slots[slot].tool_loaded;
}

bool AfcBackend::can_eject(int slot) const {
  // LANE_UNLOAD refuses the lane that is loaded to the extruder, and a head's
  // own lane has no unit to wind it back into
  return motion_ok() && valid(slot) && !slots[slot].tool_loaded && !slots[slot].direct &&
         (slots[slot].prepped || slots[slot].ready);
}

bool AfcBackend::can_set_backup(int slot) const {
  // SET_RUNOUT only writes a lane-to-lane pointer: no filament needed, and no
  // reason to refuse it mid-print or mid-fault, which is exactly when a spool
  // is noticed running low
  return valid(slot) && slots.size() > 1;
}

void AfcBackend::load(int slot) {
  if (!valid(slot)) {
    return;
  }
  // CHANGE_TOOL unloads whatever is in the tool first; TOOL_LOAD assumes it is
  // already empty and errors otherwise. With several heads it is TOOL_LOAD that
  // picks up the slot's head and clears it; a Creator 5's CHANGE_TOOL may only
  // swap heads and load nothing.
  if (slots[slot].head < 0 && loaded_slot >= 0 && loaded_slot != slot) {
    ws.gcode_script(fmt::format("CHANGE_TOOL LANE={}", lane_id(slot)));
  } else {
    ws.gcode_script(fmt::format("TOOL_LOAD LANE={}", lane_id(slot)));
  }
}

// by lane: every head can hold one, and a bare TOOL_UNLOAD takes the current
void AfcBackend::unload(int slot) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("TOOL_UNLOAD LANE={}", lane_id(slot)));
}

void AfcBackend::eject(int slot) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("LANE_UNLOAD LANE={}", lane_id(slot)));
}

void AfcBackend::set_colour(int slot, const std::string &hex) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("SET_COLOR LANE={} COLOR={}", lane_id(slot), hex));
}

std::string AfcBackend::spoolman_brand(int spool_id) {
  constexpr auto ASK_AGAIN = std::chrono::minutes(5);
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lock(brands_lock);
    const auto known = brands.find(spool_id);
    if (known != brands.end() && (!known->second.name.empty() || now - known->second.asked < ASK_AGAIN)) {
      return known->second.name;
    }
    brands[spool_id].asked = now;
  }
  const json params = {{"request_method", "GET"}, {"path", fmt::format("/v1/spool/{}", spool_id)}};
  ws.send_jsonrpc("server.spoolman.proxy", params, [this, spool_id](json &d) {
    const json name = d.value("/result/filament/vendor/name"_json_pointer, json());
    if (!name.is_string() || name.get_ref<const std::string &>().empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(brands_lock);
      brands[spool_id].name = name.get<std::string>();
    }
    if (changed) {
      changed();
    }
  });
  return "";
}

void AfcBackend::assign_spool(int slot, int spool_id) {
  if (!valid(slot)) {
    return;
  }
  // AFC then pulls the lane's colour, material and weight from spoolman
  // an empty SPOOL_ID clears the lane's spool
  ws.gcode_script(fmt::format("SET_SPOOL_ID LANE={} SPOOL_ID={}", lane_id(slot),
                              spool_id >= 0 ? std::to_string(spool_id) : ""));
}

void AfcBackend::set_material(int slot, const std::string &material) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("SET_MATERIAL LANE={} MATERIAL={}",
                              lane_id(slot), KWebSocketClient::quote_arg(material)));
}

void AfcBackend::set_vendor(int slot, const std::string &vendor) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("SET_FILAMENT_INFO LANE={} VENDOR={}", lane_id(slot),
                              vendor.empty() ? "\"\"" : KWebSocketClient::quote_arg(vendor)));
}

void AfcBackend::set_weight(int slot, int grams) {
  if (!valid(slot)) {
    return;
  }
  ws.gcode_script(fmt::format("SET_WEIGHT LANE={} WEIGHT={}", lane_id(slot), grams));
}

void AfcBackend::set_backup(int slot, int backup) {
  if (!valid(slot) || (backup >= 0 && !valid(backup))) {
    return;
  }
  if (backup < 0) {
    ws.gcode_script(fmt::format("SET_RUNOUT LANE={} RUNOUT=NONE", lane_id(slot)));
  } else {
    ws.gcode_script(fmt::format("SET_RUNOUT LANE={} RUNOUT={}", lane_id(slot), lane_id(backup)));
  }
}

// not mid-print: it would re-point a toolchange AFC may be running. Not in
// bypass either: AFC skips tool loads then, so the print-start mapping screen
// is skipped rather than blocking Print on empty lanes.
bool AfcBackend::can_map_tool(int tool) const {
  return !printing && !bypass && mmu_slot_for_tool(slots, tool) >= 0;
}

void AfcBackend::map_tool(int tool, int slot) {
  if (!valid(slot) || !can_map_tool(tool)) {
    return;
  }
  ws.gcode_script(fmt::format("SET_MAP LANE={} MAP=T{}", lane_id(slot), tool));
}

// AFC writes this to its config, so it stays on
void AfcBackend::allow_sharing() {
  ws.gcode_script("AFC_ENABLE_MULTIPLE_MAPPING ENABLE=1");
}

void AfcBackend::reset_tool_map() {
  ws.gcode_script("AFC_RESET_MAPPING RUNOUT=no");  // leaves infinite spool alone
}

void AfcBackend::reset_failure() {
  ws.gcode_script("RESET_FAILURE");
}

// AFC exposes message[0] of a queue it only pops on request, so an
// unacknowledged message hides every one behind it.
void AfcBackend::dismiss_message() {
  ws.gcode_script("AFC_CLEAR_MESSAGE");
}
