#include "print_status_panel.h"
#include "easter_eggs.h"
#include "party.h"
#include "preview.h"
#include "background.h"
#include "config.h"
#include "exclude_object_panel.h"
#include "fan_panel.h"
#include "finetune_panel.h"
#include "state.h"
#include "utils.h"
#include "logger.h"
#include "icons.h"
#include "theme.h"

#include <algorithm>
#include <vector>

using namespace Theme;

double pi() { return std::atan(1)*4; }

PrintStatusPanel::PrintStatusPanel(KWebSocketClient &websocket_client,
				   std::mutex &lock,
				   lv_obj_t *mini_parent)
  : NotifyConsumer(lock)
  , ws(websocket_client)
  , finetune_panel(websocket_client, lock)
  , exclude_object_panel(websocket_client, lock)
  , mini_print_status(mini_parent, &PrintStatusPanel::_handle_callback, this)
  , status_cont(lv_obj_create(lv_screen_active()))
  , back_btn(status_cont, Icons::BACK, "Printing", &PrintStatusPanel::_handle_callback, this)
  , body(create_row(status_cont))
  , buttons_cont(create_row(body))
  , finetune_btn(buttons_cont, Icons::FINE_TUNE_IMG, "Fine Tune", &PrintStatusPanel::_handle_callback, this)
  , objects_btn(buttons_cont, Icons::DELETE_IMG, "Objects", &PrintStatusPanel::_handle_callback, this)
  , pause_btn(buttons_cont, Icons::PAUSE_IMG, "Pause", &PrintStatusPanel::_handle_callback, this)
  , resume_btn(buttons_cont, Icons::RESUME, "Resume", &PrintStatusPanel::_handle_callback, this)
  , cancel_btn(buttons_cont, Icons::CANCEL, "Cancel", &PrintStatusPanel::_handle_callback, this,
	       "Cancel Print", "Do you want to cancel the print?", {"Back", "Cancel Print"})
  , again_btn(buttons_cont, Icons::RESTART_IMG, "Print again", &PrintStatusPanel::_handle_callback, this)
  , cool_btn(buttons_cont, Icons::COOLDOWN_IMG, "Cooldown", &PrintStatusPanel::_handle_callback, this)
  , thumbnail_cont(lv_obj_create(body))
  , thumbnail(lv_image_create(thumbnail_cont))
  , progress_card(lv_obj_create(body))
  , file_label(lv_label_create(progress_card))
  , progress_row(create_row(progress_card))
  , progress_label(lv_label_create(progress_row))
  , progress_bar(lv_bar_create(progress_card))
  , time_row(create_row(progress_card))
  , readings(lv_obj_create(body))
  , heat_row(create_row(readings))
  , motion_row(create_row(readings))
  , extruder_temp(heat_row, Icons::EXTRUDER, "--")
  , bed_temp(heat_row, Icons::BED, "--")
  , chamber_temp(heat_row, Icons::HEATER, "--")
  , print_speed(motion_row, Icons::SPEED_UP_IMG, "0 mm/s")
  , flow_rate(motion_row, Icons::EXTRUDE, "0.0 mm3/s")
  , layers(time_row, Icons::LAYERS_IMG, "...")
  , fans(motion_row, Icons::FAN, "0%")
  , elapsed(time_row, Icons::CLOCK_IMG, "0s")
  , time_left(progress_row, Icons::HOURGLASS, "...")
  , finish_label(lv_label_create(time_row))
  , estimated_time_s(0)
  , filament_diameter(1.75) // XXX: check config
  , extruder_target(-1)
  , active_extruder_("extruder")
  , heater_bed_target(-1)
  , chamber_sensor_key_(Config::get_instance()->get<std::string>("/ui/chamber_temp_sensor"))
{
  lv_obj_add_style(status_cont, &styles().screen, 0);
  Background::add_page(status_cont);
  close_page(status_cont);
  lv_obj_set_scrollable(status_cont, false);
  lv_obj_set_size(status_cont, LV_PCT(100), LV_PCT(100));
  back_btn.use_header("Printing");
  style_subpage(status_cont, body);

  // preview | progress over readings, and the buttons under both
  static int32_t rows[] = {LV_GRID_FR(1), (int32_t)scale_r(72), (int32_t)scale_r(40), LV_GRID_TEMPLATE_LAST};
  static int32_t cols[] = {LV_GRID_FR(4), LV_GRID_FR(7), LV_GRID_TEMPLATE_LAST};
  static int32_t one_col[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static int32_t tall_rows[] = {LV_GRID_FR(1), (int32_t)scale_r(122), (int32_t)scale_r(72),
                                   (int32_t)scale_r(54), LV_GRID_TEMPLATE_LAST};
  if (tall()) {
    lv_obj_set_grid_dsc_array(body, one_col, tall_rows);
    int row = 0;
    for (auto *part : {thumbnail_cont, progress_card, readings, buttons_cont}) {
      lv_obj_set_grid_cell(part, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, row++, 1);
    }
  } else {
    lv_obj_set_grid_dsc_array(body, cols, rows);
    lv_obj_set_grid_cell(thumbnail_cont, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 2);
    lv_obj_set_grid_cell(progress_card, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
    lv_obj_set_grid_cell(readings, LV_GRID_ALIGN_STRETCH, 1, 1, LV_GRID_ALIGN_STRETCH, 1, 1);
    lv_obj_set_grid_cell(buttons_cont, LV_GRID_ALIGN_STRETCH, 0, 2, LV_GRID_ALIGN_STRETCH, 2, 1);
  }
  for (auto *card : {thumbnail_cont, progress_card, readings}) {
    lv_obj_add_style(card, &styles().row_card, 0);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(card, 2 * gap(), 0);
    lv_obj_set_style_pad_row(card, 0, 0);
  }

  // The image is REAL-size: its box is its drawn size, so it centres without
  // any pivot arithmetic; handle_metadata zooms it to what the card leaves.
  lv_obj_set_flex_align(thumbnail_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(thumbnail_cont, gap(), 0);
  lv_obj_set_hidden(thumbnail, true);  // until a print has a preview

  lv_obj_set_width(file_label, LV_PCT(100));
  lv_obj_set_style_text_font(file_label, scale_font(14), 0);
  lv_label_set_text(file_label, "");
  fit_text(file_label);
  for (auto *row : {progress_row, time_row, heat_row, motion_row}) {
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  }
  lv_obj_set_height(progress_row, lv_font_get_line_height(figure_font()));
  lv_label_set_text(progress_label, "0%");
  lv_obj_set_style_text_font(progress_label, figure_font(), 0);
  lv_obj_set_size(progress_bar, LV_PCT(100), scale_r(12));
  style_progress(progress_bar);
  lv_bar_set_value(progress_bar, 0, LV_ANIM_OFF);
  time_left.use_inline(18);
  lv_obj_set_size(time_left.get_container(), LV_PCT(40), scale_r(22));
  lv_obj_set_flex_grow(progress_label, 1);
  for (ImageLabel *item : {&layers, &elapsed}) {
    item->use_inline(12);
    lv_obj_set_size(item->get_container(), item == &layers ? LV_PCT(56) : LV_PCT(42), scale_r(16));
    lv_obj_move_to_index(item->get_container(), -1);
  }
  lv_obj_set_height(time_row, scale_r(16));
  // under the time left, and in line with it
  lv_label_set_text(finish_label, "");
  lv_obj_set_width(finish_label, LV_PCT(40));
  lv_obj_set_style_text_font(finish_label, scale_font(12), 0);
  fit_text(finish_label);
  lv_obj_move_to_index(finish_label, -1);
  lv_obj_set_hidden(finish_label, true);

  if (chamber_sensor_key_.empty()) {
    lv_obj_set_hidden(chamber_temp.get_container(), true);
  }
  for (auto *row : {heat_row, motion_row}) {
    lv_obj_set_height(row, scale_r(20));
  }
  for (ImageLabel *item : {&extruder_temp, &bed_temp, &chamber_temp, &print_speed, &flow_rate, &fans}) {
    item->use_inline(9);  // one size the longest of them fits
    lv_obj_set_size(item->get_container(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(item->get_container(), 1);  // two rows of three, in line
    lv_obj_move_to_index(item->get_container(), -1);
  }

  // a row of equal buttons, the word beside its icon
  lv_obj_set_flex_flow(buttons_cont, LV_FLEX_FLOW_ROW);
  for (ButtonContainer *b : {&pause_btn, &resume_btn, &again_btn, &cool_btn, &cancel_btn, &finetune_btn, &objects_btn}) {
    if (tall() || lv_display_get_horizontal_resolution(NULL) < 640) {
      b->use_plain();  // no room beside the icon
    } else {
      b->use_line();
    }
    lv_obj_set_style_pad_column(b->get_container(), gap(), 0);
    lv_obj_set_style_pad_hor(b->get_container(), gap(), 0);
    lv_obj_set_style_text_font(lv_obj_get_child(b->get_container(), 1), scale_font(12), 0);
    lv_obj_set_size(b->get_container(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(b->get_container(), 1);
    lv_obj_move_to_index(b->get_container(), -1);
  }
  pause_btn.tint(col(WARNING));
  resume_btn.tint(col(SUCCESS));
  cancel_btn.tint(col(DANGER));
  again_btn.tint(theme_primary());
  show_print_state("printing");

  ws.register_notify_update(this);
}

PrintStatusPanel::~PrintStatusPanel() {
  if (status_cont != NULL) {
    lv_obj_delete(status_cont);
    status_cont = NULL;
  }

  ws.unregister_notify_update(this);
}

void PrintStatusPanel::foreground() {
  // populate();

  // if there was a filament runout on resume we need to re-enable resume button
  State* s = State::get_instance();
  auto &pstate = s->get_data("/printer_state/print_stats/state"_json_pointer);
  if (!pstate.is_null() && pstate.template get<std::string>() == "paused") {
    resume_btn.enable();
  }
  is_foreground_ = true;
  show_motion(s->get({"printer_state", "motion_report"}));
  open_page(status_cont);
}

void PrintStatusPanel::close() {
  if (is_foreground_) {
    background();
    if (closed) {
      closed();
    }
  }
}

void PrintStatusPanel::background() {
  is_foreground_ = false;
  close_page(status_cont);
}

// the fastest: a printer with a fan per tool only runs the one that prints
void PrintStatusPanel::show_fans() {
  int fastest = 0;
  for (const auto &fan : fan_speeds) {
    fastest = std::max(fastest, fan.second);
  }
  fans.update_label(fan_speeds.empty() ? "--" : fmt::format("{}%", fastest).c_str());
}

void PrintStatusPanel::show_filename() {
  // the name as the slicer gave it: no folder, no extension
  std::string name = filename.substr(filename.find_last_of('/') + 1);
  const size_t dot = name.rfind(".gcode");
  if (dot != std::string::npos && dot > 0) {
    name.erase(dot);
  }
  set_label_if_changed(file_label, name.c_str());
  mini_print_status.update_name(name);
}

void PrintStatusPanel::show_print_state(const std::string &state) {
  const bool finished = state == "complete";
  const bool paused = state == "paused";
  show_title(state);
  paint(progress_bar, finished ? col(SUCCESS) : paused ? col(WARNING) : theme_primary(), LV_PART_INDICATOR);
  const auto show = [](ButtonContainer &b, bool visible) {
    if (visible) {
      b.show();
    } else {
      b.hide();
    }
  };
  show(finetune_btn, !finished);
  show(objects_btn, !finished);
  show(cancel_btn, !finished);
  show(pause_btn, !finished && !paused);
  show(resume_btn, !finished && paused);
  show(again_btn, finished);
  show_cooldown();
  // nothing moves any more: what it used takes the place of these
  for (ImageLabel *item : {&print_speed, &flow_rate}) {
    if (finished) {
      lv_obj_set_hidden(item->get_container(), true);
    } else {
      lv_obj_set_hidden(item->get_container(), false);
    }
  }
  if (finished) {
    show_filament_used();
    // Klipper winds its progress back once the file is closed
    show_progress(100);
    lv_obj_set_hidden(time_left.get_container(), true);
  } else {
    lv_obj_set_hidden(time_left.get_container(), false);
  }
}

void PrintStatusPanel::show_title(const std::string &state) {
  std::string title = I18n::tr(state == "complete" ? "Print complete" : state == "paused" ? "Paused" : "Printing");
  if (state == "paused") {
    const std::string reason = pause_reason();
    if (!reason.empty()) {
      title += "  •  " + reason;
    }
    mini_print_status.update_note(reason);
  }
  set_label_if_changed(lv_obj_get_child(back_btn.get_container(), 1), title.c_str());
}

// The most telling first: a failed filament change also leaves the head empty.
std::string PrintStatusPanel::pause_reason() {
  // the guard stops a print once, and stays tripped for the rest of it
  if (!resumed_ && printer_value("/c5_motion_guard/tripped").is_string() &&
      printer_value("/c5_motion_guard/action") == "pause") {
    return I18n::tr("Skipped steps");
  }
  const json failed = printer_value("/AFC/error_state");
  if (failed.is_boolean() && failed.get<bool>()) {
    return I18n::tr("Filament system error");
  }
  // a printer with a sensor per head has empty ones all the time, so only the one that prints
  const std::string head = active_extruder_.size() > 8 ? active_extruder_.substr(8) : "0";
  json filament = printer_value("/filament_switch_sensor extruder" + head + "_tool_start/filament_detected");
  if (filament.is_null() && head == "0") {
    filament = printer_value("/filament_switch_sensor extruder_tool_start/filament_detected");
  }
  if (filament.is_boolean() && !filament.get<bool>()) {
    return fmt::format(I18n::tr("T{} is out of filament"), head);
  }
  return !pause_message_.empty() ? pause_message_ : paused_here_ ? I18n::tr("From this screen") : "";
}

// Most end their print with the heaters off, and then there is nothing to offer.
void PrintStatusPanel::show_cooldown() {
  bool hot = false;
  if (print_state_ == "complete") {
    for (const auto &object : State::get_instance()->get_data("/printer_state"_json_pointer).items()) {
      const std::string &name = object.key();
      const bool heater = name.rfind("extruder", 0) == 0 || name.rfind("heater_", 0) == 0;
      if (heater && object.value().is_object()) {
        const auto target = object.value().find("target");
        hot = hot || (target != object.value().end() && target->is_number() && target->get<double>() > 0);
      }
    }
  }
  if (hot) {
    cool_btn.show();
  } else {
    cool_btn.hide();
  }
}

void PrintStatusPanel::show_filament_used() {
  const json used = printer_value("/print_stats/filament_used");
  const double mm = used.is_number() ? used.get<double>() : 0;
  if (mm <= 0) {
    return;
  }
  std::string text = fmt::format("{:.{}f} m", mm / 1000, mm < 10000 ? 2 : 1);
  const auto of_file = [this](const char *key) {
    const json value = current_file.is_object() ? current_file.value(key, json()) : json();
    return value.is_number() ? value.get<double>() : 0;
  };
  // the file's weight for what really went through: objects can be left out
  const double weight = of_file("filament_weight_total"), length = of_file("filament_total");
  if (weight > 0 && length > 0) {
    text = fmt::format("{:.1f} g  •  {}", weight * mm / length, text);
  }
  if (!filament_used) {
    filament_used = std::make_unique<ImageLabel>(progress_row, Icons::NAV_SPOOL, "");
    filament_used->use_inline(16);
    lv_obj_set_size(filament_used->get_container(), LV_PCT(60), scale_r(22));
  }
  filament_used->update_label(text.c_str());
}

static bool under_way(const std::string &state) {
  return state == "printing" || state == "paused";
}

void PrintStatusPanel::note_state(const std::string &state) {
  if (state == noted_state_) {
    return;
  }
  // Not on a filename change: clearing a finished print sends an empty filename,
  // and reprinting the same file sends none
  if (under_way(state) && !under_way(noted_state_)) {
    new_print_ = true;
    finished_at = 0;
  } else if (state == "complete") {
    finished_at = std::time(nullptr);
  }
  noted_state_ = state;
}

void PrintStatusPanel::show_progress(int percent) {
  lv_bar_set_value(progress_bar, percent, LV_ANIM_OFF);
  set_label_if_changed(progress_label, fmt::format("{}%", percent).c_str());
  mini_print_status.update_progress(percent);
}

std::string PrintStatusPanel::finish_text(bool or_left) {
  Config *conf = Config::get_instance();
  // printers run on UTC, so there is no time of day until its zone is chosen
  const int offset = KUtils::clock_offset();
  const bool hours_24 = conf->get<bool>("/ui/clock_24h", true);
  if (print_state_ == "complete" && finished_at != 0 && offset != KUtils::CLOCK_OFF) {
    return fmt::format(I18n::tr("Done at {}"), KUtils::clock_text(finished_at + offset * 60, hours_24));
  }
  if (print_state_ != "printing" || remaining_s < 0) {
    return "";
  }
  std::string text;
  if (offset != KUtils::CLOCK_OFF) {
    const int64_t now = std::time(nullptr);
    // both only move in whole seconds: without this it would flip between two minutes
    if (std::abs(now + remaining_s - finish_at) >= 60) {
      finish_at = now + remaining_s;
    }
    text = fmt::format(I18n::tr("Done at {}"), KUtils::finish_text(now + offset * 60, finish_at + offset * 60,
                                                                   hours_24));
  } else if (or_left) {
    text = KUtils::eta_string(remaining_s);
  }
  return text;
}

void PrintStatusPanel::show_finish() {
  const std::string text = finish_text(false);
  const bool shown = !text.empty();
  if (shown == lv_obj_is_hidden(finish_label)) {
    if (shown) {
      lv_obj_set_hidden(finish_label, false);
    } else {
      lv_obj_set_hidden(finish_label, true);
    }
    lv_obj_set_width(layers.get_container(), shown ? LV_PCT(28) : LV_PCT(56));
    lv_obj_set_width(elapsed.get_container(), shown ? LV_PCT(28) : LV_PCT(42));
  }
  if (shown) {
    set_label_if_changed(finish_label, text.c_str());
  }
  if (print_state_ != "paused") {  // that says why instead
    mini_print_status.update_note(text);
  }
}

bool PrintStatusPanel::is_foreground() const {
  return is_foreground_;
}

void PrintStatusPanel::reset() {
  lv_bar_set_value(progress_bar, 0, LV_ANIM_OFF);
  lv_label_set_text(progress_label, "0%");
  print_speed.update_label("0 mm/s");
  flow_rate.update_label("0.0 mm3/s");
  elapsed.update_label("0s");
  time_left.update_label("...");
  estimated_time_s = 0;
  remaining_s = -1;
  current_file = json();
  filament_used.reset();
  resumed_ = false;
  finetune_panel.new_print();

  auto v = State::get_instance()->get_data("/printer_state/configfile/settings/extruder/filament_diameter"_json_pointer);
  filament_diameter = v.is_number() ? v.template get<double>() : 1.750;
  extruder_target = -1;
  active_extruder_.clear();
  heater_bed_target = -1;

  // no preview until the next print's metadata arrives. Drop the finished print's decoded preview from LVGL's
  // image cache as well: it is keyed by file name, so it would otherwise sit in RAM until evicted and a
  // re-sliced file of the same name would keep showing the old picture.
  lv_obj_set_hidden(thumbnail, true);
  const std::string old_thumbnail = Preview::path(thumbnail);
  lv_image_set_src(thumbnail, NULL);

  mini_print_status.reset();
  mini_print_status.hide();
  Preview::forget(old_thumbnail);
}

void PrintStatusPanel::init(json &fan_cfgs) {
  fan_speeds.clear();
  for (auto &f : fan_cfgs.items()) {
    std::string fan_name = f.key();
    if (!FanPanel::settable(fan_name)) {
      continue;
    }

    auto fan_value = State::get_instance()->get_data(json::json_pointer(fmt::format("/printer_state/{}/value", fan_name)));
    if (!fan_value.is_null()) {
      int v = static_cast<int>(fan_value.template get<double>() * 100);
      fan_speeds.insert({fan_name, v});
    }

    fan_value = State::get_instance()->get_data(json::json_pointer(fmt::format("/printer_state/{}/speed", fan_name)));
    if (!fan_value.is_null()) {
      int v = static_cast<int>(fan_value.template get<double>() * 100);
      fan_speeds.insert({fan_name, v});
    }
  }

  show_fans();

  reset();
  update_active_extruder(json::object());
  populate();
  json &pstat_state = State::get_instance()->get_data("/printer_state/print_stats/state"_json_pointer);
  print_state_ = pstat_state.is_null() ? "" : pstat_state.template get<std::string>();
  noted_state_ = print_state_;
  new_print_ = false;
  finished_at = 0;
  if (!pstat_state.is_null()) {
    auto pstatus = pstat_state.template get<std::string>();
    if (pstatus != "printing" && pstatus != "paused") {
      mini_print_status.hide();
    } else {
      mini_print_status.show();
    }
    mini_print_status.update_status(pstatus);
  } else {
    mini_print_status.hide();
  }
}

void PrintStatusPanel::populate() {
  State* s = State::get_instance();
  auto &pstate = s->get_data("/printer_state/print_stats/state"_json_pointer);
  json& printfile = s->get_data("/printer_state/print_stats/filename"_json_pointer);
  if (!printfile.is_null()) {
    const std::string fname = printfile.template get<std::string>();
    if (fname.length() > 0) {
      filename = fname;
      show_filename();
      json fname_input = {{"filename", fname }};
      ws.send_jsonrpc("server.files.metadata", fname_input,
		      [fname, this](json &d) { this->handle_metadata(fname, d); });

      mini_print_status.show();
    }
  }

  if (!pstate.is_null()) {
    show_print_state(pstate.template get<std::string>());
  }

  // progress percentage
  auto v = s->get_data("/printer_state/virtual_sdcard/progress"_json_pointer);
  if (!v.is_null()) {
    show_progress(static_cast<int>(v.template get<double>() * 100));
  }
}

void PrintStatusPanel::handle_metadata(const std::string &gcode_file, json &j) {
  if (gcode_file != filename) {
    return;  // another print has begun since
  }
  auto eta = j["/result/estimated_time"_json_pointer];
  if (!eta.is_null()) {
    estimated_time_s = static_cast<uint32_t>(eta.template get<float>());
    LOG_TRACE("updated eta {}", estimated_time_s);

    json &v = State::get_instance()->get_data("/printer_state/print_stats/print_duration"_json_pointer);
    if (!v.is_null()) {
      uint32_t passed = static_cast<uint32_t>(v.template get<float>());
      LOG_TRACE("updated time progress in handle metadata, passed {}", passed);

      std::lock_guard<std::mutex> lock(lv_lock);
      update_time_progress(passed);
    }
  }

  current_file = j["/result"_json_pointer];
  if (print_state_ == "complete") {
    std::lock_guard<std::mutex> lock(lv_lock);
    show_filament_used();  // now with its weight
  }

  auto thumb_detail = KUtils::get_thumbnail(gcode_file, j, scale_w(180));
  std::string fullpath = thumb_detail.first;
  if (fullpath.length() > 0) {
    LOG_TRACE("thumb path: {}", fullpath);
    std::lock_guard<std::mutex> lock(lv_lock);
    // reset() only drops the previous print's preview. This file may have been re-sliced under the same name
    // while the print list (which caches the same source) was never refreshed, so always decode it afresh.
    Preview::forget(fullpath);
    lv_image_set_src(thumbnail, NULL);
    // as large as the cell, whole and in proportion; a small bitmap is
    // enlarged at most 2x so it stays crisp
    lv_obj_set_hidden(thumbnail, false);
    lv_obj_update_layout(thumbnail_cont);
    const int avail_w = lv_obj_get_content_width(thumbnail_cont);
    const int avail_h = lv_obj_get_content_height(thumbnail_cont);
    Preview::show(thumbnail, fullpath, avail_w, avail_h);
    mini_print_status.update_img(fullpath);
  }
}

void PrintStatusPanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);

  const json &status = changed_status(j);
  const json &pstate = json_at(status, {"print_stats", "state"});
  if (!pstate.is_null()) {
    auto print_status = pstate.template get<std::string>();
	  
    note_state(print_status);
    if (new_print_) {
      new_print_ = false;
      print_state_.clear();  // the one before's
      reset();
      populate(); // State already holds this update's filename
      if (under_way(print_status)) {
        foreground(); // auto move to front when print is detected
      }
    }
    const bool just_finished = print_status == "complete" && print_state_ != "complete";
    if (print_status == "printing") {
      resumed_ = resumed_ || print_state_ == "paused";
      paused_here_ = false;
      pause_message_.clear();
    }
    print_state_ = print_status;
    show_print_state(print_status);
    if (just_finished) {
      std::string name = filename;
      std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
      if (name.find("benchy") != std::string::npos) {
        Party::benchy();
        EasterEggs::find("benchy");
        set_label_if_changed(lv_obj_get_child(back_btn.get_container(), 1), I18n::tr("Another Benchy for the fleet!"));
      }
    }

    if (print_status == "printing" || print_status == "paused") {
      mini_print_status.show();
    } else {
      mini_print_status.hide();
      // a finished print stays up, with its preview and time, until dismissed
      if (just_finished && Config::get_instance()->get<bool>("/ui/show_print_complete", true)) {
        foreground();
      } else {
        close();
      }
    }
    mini_print_status.update_status(print_status);
  }

  update_active_extruder(j);

  json v;
  if (!active_extruder_.empty()) {
    v = json_at(status, {active_extruder_, "target"});
    if (v.is_number()) {
      extruder_target = v.get<int>();
      extruder_temp.set_hot(extruder_target > 0);
    }
  }

  v = json_at(status, {"heater_bed", "target"});
  if (!v.is_null()) {
    heater_bed_target = v.template get<int>();
    bed_temp.set_hot(heater_bed_target > 0);
  }

  v = json_at(status, {active_extruder_, "temperature"});
  if (v.is_number()) {
    if (extruder_target > 0) {
      extruder_temp.update_label(fmt::format("{}° / {}°", v.template get<int>(), extruder_target).c_str());
    } else {
      extruder_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
    }
  }

  v = json_at(status, {"heater_bed", "temperature"});
  if (!v.is_null()) {
    if (heater_bed_target > 0) {
      bed_temp.update_label(fmt::format("{}° / {}°", v.template get<int>(), heater_bed_target).c_str());
    } else {
      bed_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
    }
  }

  v = json_at(status, {chamber_sensor_key_, "temperature"});
  if (!v.is_null()) {
    chamber_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
  }

  if (is_foreground_) {
    show_motion(json_at(status, {"motion_report"}));
  }
  
  for (auto &f : fan_speeds) {
    const json &fan = json_at(status, {f.first});
    for (const char *field : {"value", "speed"}) {
      const json &fan_value = json_at(fan, {field});
      if (!fan_value.is_null()) {
        f.second = static_cast<int>(fan_value.template get<double>() * 100);
      }
    }
  }

  show_fans();

  // progress
  v = json_at(status, {"print_stats", "print_duration"});
  if (!v.is_null()) {
    uint32_t passed = static_cast<uint32_t>(v.template get<float>());
    update_time_progress(passed);
  }
  show_finish();

  // progress percentage
  v = json_at(status, {"virtual_sdcard", "progress"});
  if (!v.is_null() && print_state_ != "complete") {
    show_progress(static_cast<int>(v.template get<double>() * 100));
  }

  v = json_at(status, {"pause_resume", "is_paused"});
  if (!v.is_null()) {
    bool is_paused = v.template get<bool>();
    if (is_paused) {
      resume_btn.enable();
      pause_btn.disable();
    } else {
      pause_btn.enable();
      resume_btn.disable();
    }
    show_print_state(is_paused ? "paused" : print_state_ == "paused" ? "printing" : print_state_);
  }

  if (print_state_ == "paused") {
    v = j["/params/0/display_status/message"_json_pointer];
    if (v.is_string()) {
      pause_message_ = v.template get<std::string>();
    }
    show_title(print_state_);  // the filament can be taken out, or put back in
  } else if (print_state_ == "complete") {
    show_cooldown();
  }

  // layers
  update_layers(json_at(status, {"print_stats", "info"}));
}

// New with every update, and only on this page: it is not kept up while closed.
void PrintStatusPanel::show_motion(const json &motion) {
  const json &speed = json_at(motion, {"live_velocity"});
  if (!speed.is_null()) {
    print_speed.update_label(fmt::format("{} mm/s", static_cast<int>(speed.template get<double>())).c_str());
  }
  const json &extruding = json_at(motion, {"live_extruder_velocity"});
  if (!extruding.is_null()) {
    double flow = pi() / 4 * std::pow(filament_diameter, 2) * extruding.template get<double>();
    flow_rate.update_label(fmt::format("{:.1f} mm3/s", flow > 0.0 ? flow : 0.0).c_str());
  }
}

void PrintStatusPanel::update_active_extruder(const json &update) {
  // toolhead.extruder is Klipper's active heater (also after ACTIVATE_EXTRUDER).
  // Notifications are patches, so use the saved state when this field is absent.
  const json &changed = json_at(changed_status(update), {"toolhead", "extruder"});
  const json &reported = !changed.is_null()
      ? changed : State::get_instance()->get({"printer_state", "toolhead", "extruder"});
  const std::string name = reported.is_string()
      ? reported.get<std::string>() : "extruder";
  if (name == active_extruder_) {
    return;
  }
  active_extruder_ = name;
  extruder_target = -1;
  if (name.empty()) {
    extruder_temp.update_label("--");
    return;
  }
  const json state = State::get_instance()->get_data(
      json::json_pointer("/printer_state/" + name));
  if (!state.is_object()) {
    extruder_temp.update_label("--");
    return;
  }
  const auto target = state.value("target", json());
  const auto temperature = state.value("temperature", json());
  if (target.is_number()) {
    extruder_target = target.get<int>();
  }
  extruder_temp.set_hot(extruder_target > 0);
  if (temperature.is_number()) {
    const int value = temperature.get<int>();
    const std::string label = extruder_target > 0
        ? fmt::format("{}° / {}°", value, extruder_target)
        : fmt::format("{}°", value);
    extruder_temp.update_label(label.c_str());
  } else {
    extruder_temp.update_label("--");
  }
}

void PrintStatusPanel::handle_callback(lv_event_t *event) {
  lv_obj_t *btn = lv_event_get_current_target_obj(event);
  if (btn == back_btn.get_container()) {
    close();
  } else if (btn == pause_btn.get_container()) {
    if (!pause_btn.start_pressed_transition(2000)) {
      return;
    }
    paused_here_ = true;
    ws.send_jsonrpc("printer.print.pause");
  } else if (btn == resume_btn.get_container()) {
    if (!resume_btn.start_pressed_transition(2000)) {
      return;
    }
    ws.send_jsonrpc("printer.print.resume");
  } else if (btn == cancel_btn.get_container()) {
    ws.send_jsonrpc("printer.print.cancel");
  } else if (btn == again_btn.get_container()) {
    if (!again_btn.start_pressed_transition(2000)) {
      return;
    }
    ws.send_jsonrpc("printer.print.start", {{"filename", filename}});
  } else if (btn == cool_btn.get_container()) {
    ws.gcode_script(Config::get_instance()->get<std::string>("/default_macros/cooldown"));
  } else if (btn == finetune_btn.get_container()) {
    finetune_panel.foreground();
  } else if (btn == objects_btn.get_container()) {
    exclude_object_panel.foreground();
  } else if (btn == mini_print_status.get_container()) {
    foreground();
  }
}

void PrintStatusPanel::update_time_progress(uint32_t time_passed) {
    int32_t remaining = estimated_time_s - time_passed;
    remaining_s = estimated_time_s > 0 && remaining >= 0 ? remaining : -1;
    if (remaining < 0) {
      // XXX: better estimate
      time_left.update_label("...");
    } else {
      auto eta_str = KUtils::eta_string(remaining);
      time_left.update_label(eta_str.c_str());
      mini_print_status.update_eta(eta_str);
    }

    elapsed.update_label(KUtils::eta_string(time_passed).c_str());
}

void PrintStatusPanel::update_layers(const json &info) {
  layers.update_label(fmt::format("{} / {}", current_layer(info), max_layer(info)).c_str());
}

int PrintStatusPanel::max_layer(const json &info) {
  const json &reported = json_at(info, {"total_layer"});
  if (!reported.is_null()) {
    return reported.template get<int>();
  }

  // Status notifications are patches, so print_stats.info is normally absent
  // from updates unrelated to a layer change.  State retains the last value
  // reported by SET_PRINT_STATS_INFO.
  const json &known = State::get_instance()->get({"printer_state", "print_stats", "info", "total_layer"});
  if (!known.is_null()) {
    return known.template get<int>();
  }

  if (!current_file.is_null()) {
    const json &v = json_at(current_file, {"layer_count"});
    if (!v.is_null()) {
      return v.template get<int>();
    } else {
      const json &first_layer_height = json_at(current_file, {"first_layer_height"});
      const json &layer_height = json_at(current_file, {"layer_height"});
      const json &object_height = json_at(current_file, {"object_height"});

      if (!first_layer_height.is_null() && !layer_height.is_null() && !object_height.is_null()) {
        auto layer = static_cast<int>(std::ceil((object_height.template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
        return layer > 0 ? layer : 0;
      }
    }
  }
  return 0;
}

int PrintStatusPanel::current_layer(const json &info) {
  const json &reported = json_at(info, {"current_layer"});
  if (!reported.is_null()) {
    return reported.template get<int>();
  }

  // See max_layer(): use the persisted slicer-reported layer before falling
  // back to an estimate derived from the current Z position.
  const json &known = State::get_instance()->get({"printer_state", "print_stats", "info", "current_layer"});
  if (!known.is_null()) {
    return known.template get<int>();
  }

  if (!current_file.is_null()) {
    State *s = State::get_instance();
    const json &pd = s->get({"printer_state", "print_stats", "print_duration"});
    const json &position = s->get({"printer_state", "gcode_move", "gcode_position"});

    const json &first_layer_height = json_at(current_file, {"first_layer_height"});
    const json &layer_height = json_at(current_file, {"layer_height"});

    if (!pd.is_null()
        && pd.template get<int>() > 0
        && position.is_array() && position.size() > 2
        && !first_layer_height.is_null()
        && !layer_height.is_null()) {
      auto layer = static_cast<int>(std::ceil((position[2].template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
      auto total = max_layer(info);
      if (layer > total) {
        return total;
      }

      if (layer > 0) {
        return layer;
      }
    }
  }

  return 0;
}

FineTunePanel &PrintStatusPanel::get_finetune_panel() {
  return finetune_panel;
}
