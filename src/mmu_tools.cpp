#include "mmu_tools.h"

#include <algorithm>
#include <cctype>
#include <cmath>

std::string mmu_normalise_hex(const std::string &colour) {
  if (colour.empty() || colour == "NONE") {
    return "";
  }
  std::string s = colour[0] == '#' ? colour.substr(1) : colour;
  std::transform(s.begin(), s.end(), s.begin(), ::toupper);
  return s;
}

bool mmu_same_material(const std::string &a, const std::string &b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
           return std::toupper(x) == std::toupper(y);
         });
}

std::string mmu_material_family(const std::string &material) {
  std::vector<std::string> words(1);
  for (unsigned char c : material) {
    if (std::isalnum(c)) {
      words.back() += (char)std::toupper(c);
    } else if (!words.back().empty()) {
      words.emplace_back();
    }
  }
  std::string out;
  for (const std::string &w : words) {
    if (w.empty() || w == "GENERIC") {
      continue;
    }
    if (out.empty()) {
      out = w;
      continue;
    }
    // what changes how it prints; anything else is a finish or a hardness
    for (const char *kept : {"CF", "GF", "ABS", "ASA", "PBT", "PC"}) {
      if (w == kept) {
        out += "-" + w;
      }
    }
  }
  return out;
}

bool mmu_same_family(const std::string &a, const std::string &b) {
  return mmu_material_family(a) == mmu_material_family(b);
}

const std::vector<MmuColour> &mmu_colours() {
  static const std::vector<MmuColour> colours = {
    {"Black", "212121"}, {"White", "FFFFFF"}, {"Grey", "9E9E9E"}, {"Red", "F44336"},
    {"Orange", "FF9800"}, {"Yellow", "FFEB3B"}, {"Green", "4CAF50"}, {"Cyan", "00BCD4"},
    {"Blue", "2196F3"}, {"Dark blue", "3F51B5"}, {"Purple", "9C27B0"}, {"Pink", "E91E63"},
    {"Brown", "795548"},
  };
  return colours;
}

std::string mmu_colour_name(const std::string &colour) {
  const char *best = "";
  double nearest = -1;
  for (const MmuColour &c : mmu_colours()) {
    const double d = mmu_colour_distance(colour, c.hex);
    if (d >= 0 && (nearest < 0 || d < nearest)) {
      nearest = d;
      best = c.name;
    }
  }
  // Shades far from the colour on offer that people still call by its name: with
  // only those on offer pure blue is nearest to purple, and a soft pink to grey.
  static const MmuColour shades[] = {
    {"Red", "B71C1C"}, {"Red", "4D0000"}, {"Red", "FF0000"},
    {"Orange", "FF5500"}, {"Orange", "FFD0A6"},
    {"Yellow", "FFFFB3"}, {"Yellow", "FFE08A"},
    {"Green", "1B5E20"}, {"Green", "B3FFC6"}, {"Green", "B3FFE0"}, {"Green", "80A080"},
    {"Cyan", "00FFFF"}, {"Cyan", "B3FFFF"}, {"Cyan", "006666"},
    {"Blue", "90CAF9"}, {"Blue", "0000FF"}, {"Blue", "0055FF"}, {"Blue", "6677FF"}, {"Blue", "005C8A"},
    {"Blue", "7D98B3"},
    {"Dark blue", "000080"}, {"Dark blue", "00264D"}, {"Dark blue", "293D66"}, {"Dark blue", "0000B3"},
    {"Dark blue", "00004D"},
    {"Purple", "7E57C2"}, {"Purple", "C6B3FF"}, {"Purple", "ECB3FF"}, {"Purple", "4D0040"},
    {"Purple", "662952"}, {"Purple", "3D004D"}, {"Purple", "6A00FF"}, {"Purple", "4B0082"},
    {"Purple", "A184B3"},
    {"Pink", "FFB3C6"}, {"Pink", "FFB3E6"}, {"Pink", "FF66B3"}, {"Pink", "FF00AA"}, {"Pink", "B37D8C"},
    {"Brown", "D2B48C"}, {"Brown", "B38F7D"},
    {"Grey", "616161"}, {"Grey", "C8C8C8"},
  };
  for (const MmuColour &c : shades) {
    const double d = mmu_colour_distance(colour, c.hex);
    if (d >= 0 && d < nearest) {
      nearest = d;
      best = c.name;
    }
  }
  return best;
}

static bool hex_rgb(const std::string &colour, int rgb[3]) {
  const std::string hex = mmu_normalise_hex(colour);
  if (hex.size() < 6) {
    return false;
  }
  try {
    const unsigned long v = std::stoul(hex.substr(0, 6), nullptr, 16);
    rgb[0] = (v >> 16) & 0xFF;
    rgb[1] = (v >> 8) & 0xFF;
    rgb[2] = v & 0xFF;
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

// sRGB -> CIE Lab under D65
static void lab(const int rgb[3], double out[3]) {
  double lin[3];
  for (int i = 0; i < 3; i++) {
    const double c = rgb[i] / 255.0;
    lin[i] = c > 0.04045 ? std::pow((c + 0.055) / 1.055, 2.4) : c / 12.92;
  }
  const double xyz[3] = {
    (lin[0] * 0.4124 + lin[1] * 0.3576 + lin[2] * 0.1805) / 0.95047,
    lin[0] * 0.2126 + lin[1] * 0.7152 + lin[2] * 0.0722,
    (lin[0] * 0.0193 + lin[1] * 0.1192 + lin[2] * 0.9505) / 1.08883,
  };
  double f[3];
  for (int i = 0; i < 3; i++) {
    f[i] = xyz[i] > 0.008856 ? std::cbrt(xyz[i]) : 7.787 * xyz[i] + 16.0 / 116.0;
  }
  out[0] = 116 * f[1] - 16;
  out[1] = 500 * (f[0] - f[1]);
  out[2] = 200 * (f[1] - f[2]);
}

double mmu_colour_distance(const std::string &a, const std::string &b) {
  int x[3], y[3];
  if (!hex_rgb(a, x) || !hex_rgb(b, y)) {
    return -1;
  }
  double p[3], q[3];
  lab(x, p);
  lab(y, q);
  return std::sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
                   (p[2] - q[2]) * (p[2] - q[2]));
}

bool mmu_has_filament(const MmuSlot &slot) {
  return slot.prepped || slot.ready || slot.tool_loaded;
}

std::vector<size_t> mmu_sharing_head(const std::vector<MmuSlot> &slots, size_t idx) {
  std::vector<size_t> others;
  for (size_t i = 0; i < slots.size() && slots[idx].head >= 0; i++) {
    if (i != idx && slots[i].head == slots[idx].head) {
      others.push_back(i);
    }
  }
  return others;
}

int mmu_slot_for_tool(const std::vector<MmuSlot> &slots, int tool) {
  const std::string want = "T" + std::to_string(tool);
  for (size_t i = 0; i < slots.size(); i++) {
    // whole entries of "T0,T1", so T1 never matches T10
    std::string entry;
    for (char ch : slots[i].map + ",") {
      if (ch != ',') { if (ch != ' ') {
        entry += ch;
      } continue; }
      if (mmu_same_material(entry, want)) {
        return (int)i;
      }
      entry.clear();
    }
  }
  return -1;
}

std::vector<int> mmu_suggest_slots(const std::vector<MmuSlot> &slots,
                                   const std::vector<MmuFileTool> &tools, bool share) {
  std::vector<int> want(tools.size(), -1);
  std::vector<int> mapped;
  std::vector<bool> used(slots.size(), false);
  std::vector<int> heads;   // heads a settled tool prints from
  auto settle = [&](size_t t, int slot) {
    want[t] = slot;
    used[slot] = !share;
    if (slots[slot].head >= 0) {
      heads.push_back(slots[slot].head);
    }
  };
  auto same_material = [&](size_t t, size_t s) {
    return mmu_has_filament(slots[s]) && !slots[s].material.empty() && !tools[t].material.empty() &&
           mmu_same_family(tools[t].material, slots[s].material);
  };

  for (size_t t = 0; t < tools.size(); t++) {
    const int slot = mmu_slot_for_tool(slots, tools[t].tool);
    mapped.push_back(slot);
    if (slot >= 0 && !used[slot] && same_material(t, slot) &&
        mmu_colour_distance(tools[t].colour, slots[slot].colour) <= MMU_COLOUR_MISMATCH) {
      settle(t, slot);
    }
  }

  // closest colours first, so one tool can't take another's exact match
  struct Pair {
    double distance;
    size_t tool, slot;
  };
  std::vector<Pair> pairs;
  for (size_t t = 0; t < tools.size(); t++) {
    for (size_t s = 0; s < slots.size(); s++) {
      if (want[t] < 0 && !used[s] && same_material(t, s)) {
        const double d = mmu_colour_distance(tools[t].colour, slots[s].colour);
        pairs.push_back({d < 0 ? MMU_COLOUR_MISMATCH : d, t, s});
      }
    }
  }
  std::stable_sort(pairs.begin(), pairs.end(),
                   [](const Pair &a, const Pair &b) { return a.distance < b.distance; });
  // a head of its own first: swapping filament in one head is slow and purges
  for (bool own_head : {true, false}) {
    for (const Pair &p : pairs) {
      if (want[p.tool] >= 0 || used[p.slot]) {
        continue;
      }
      if (own_head && (p.distance > MMU_COLOUR_MISMATCH ||
          std::find(heads.begin(), heads.end(), slots[p.slot].head) != heads.end())) {
        continue;
      }
      settle(p.tool, (int)p.slot);
    }
  }

  // no match: stay put, or take a slot its new user came from, as a swap would
  for (size_t t = 0; t < tools.size(); t++) {
    if (want[t] >= 0) {
      continue;
    }
    std::vector<int> options = {mapped[t]};
    options.insert(options.end(), mapped.begin(), mapped.end());
    for (int slot : options) {
      if (slot >= 0 && !used[slot]) {
        settle(t, slot);
        break;
      }
    }
  }
  return want;
}

// a slicer list field: an array, a JSON array in a string, or "a;b" (as
// Mainsail's convertStringToArray reads it)
static std::vector<std::string> string_list(const json &j) {
  std::vector<std::string> out;
  if (j.is_array()) {
    for (const auto &v : j) {
      out.push_back(v.is_string() ? v.template get<std::string>() : "");
    }
    return out;
  }
  if (!j.is_string()) {
    return out;
  }
  const std::string s = j.template get<std::string>();
  if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
    const json parsed = json::parse(s, nullptr, false);
    if (parsed.is_array()) {
      return string_list(parsed);
    }
  }
  size_t start = 0;
  while (start <= s.size()) {
    size_t end = s.find(';', start);
    if (end == std::string::npos) {
      end = s.size();
    }
    std::string v = s.substr(start, end - start);
    v.erase(0, v.find_first_not_of(" \t\""));
    v.erase(v.find_last_not_of(" \t\"") + 1);
    out.push_back(v);
    start = end + 1;
  }
  return out;
}

std::vector<MmuFileTool> mmu_file_tools(const json &metadata) {
  std::vector<MmuFileTool> out;
  const auto res = metadata.find("result");
  if (res == metadata.end() || !res->is_object()) {
    return out;
  }

  const auto w = res->find("filament_weights");
  if (w == res->end() || !w->is_array()) {
    return out;
  }

  // extruder_colors for slicers that write no filament_colors
  std::vector<std::string> colours;
  for (const char *key : {"filament_colors", "extruder_colors"}) {
    const auto c = res->find(key);
    if (c != res->end()) {
      colours = string_list(*c);
    }
    if (!colours.empty()) {
      break;
    }
  }
  const auto t = res->find("filament_type");
  const std::vector<std::string> types = t != res->end() ? string_list(*t)
                                                         : std::vector<std::string>();

  for (size_t i = 0; i < w->size(); i++) {
    const json &g = (*w)[i];
    if (!g.is_number() || g.template get<double>() <= 0) {
      continue;
    }
    MmuFileTool tool;
    tool.tool = (int)i;
    tool.grams = g.template get<double>();
    if (i < colours.size()) {
      tool.colour = mmu_normalise_hex(colours[i]);
    }
    if (i < types.size()) {
      tool.material = types[i];
    }
    out.push_back(tool);
  }
  return out;
}
