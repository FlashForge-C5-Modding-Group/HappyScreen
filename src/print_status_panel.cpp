#include "print_status_panel.h"
#include "background.h"
#include "config.h"
#include "exclude_object_panel.h"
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
  , status_cont(lv_obj_create(lv_scr_act()))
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
  , thumbnail_cont(lv_obj_create(body))
  , thumbnail(lv_img_create(thumbnail_cont))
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
  lv_obj_clear_flag(status_cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(status_cont, LV_PCT(100), LV_PCT(100));
  back_btn.use_header("Printing");
  style_subpage(status_cont, body);

  // preview | progress over readings, and the buttons under both
  static lv_coord_t rows[] = {LV_GRID_FR(1), (lv_coord_t)scale_r(72), (lv_coord_t)scale_r(40), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t cols[] = {LV_GRID_FR(4), LV_GRID_FR(7), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t one_col[] = {LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t tall_rows[] = {LV_GRID_FR(1), (lv_coord_t)scale_r(122), (lv_coord_t)scale_r(72),
                                   (lv_coord_t)scale_r(54), LV_GRID_TEMPLATE_LAST};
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
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(card, 2 * gap(), 0);
    lv_obj_set_style_pad_row(card, 0, 0);
  }

  // The image is REAL-size: its box is its drawn size, so it centres without
  // any pivot arithmetic; handle_metadata zooms it to what the card leaves.
  lv_obj_set_flex_align(thumbnail_cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(thumbnail_cont, gap(), 0);
  lv_obj_add_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);  // until a print has a preview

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
  lv_obj_set_size(time_left.get_container(), LV_PCT(42), scale_r(22));
  lv_obj_set_flex_grow(progress_label, 1);
  for (ImageLabel *item : {&layers, &elapsed}) {
    item->use_inline(12);
    lv_obj_set_size(item->get_container(), item == &layers ? LV_PCT(56) : LV_PCT(42), scale_r(16));
    lv_obj_move_foreground(item->get_container());
  }
  lv_obj_set_height(time_row, scale_r(16));
  // under the time left, and in line with it
  lv_label_set_text(finish_label, "");
  lv_obj_set_width(finish_label, LV_PCT(42));
  lv_obj_set_style_text_font(finish_label, scale_font(12), 0);
  fit_text(finish_label);
  lv_obj_move_foreground(finish_label);
  lv_obj_add_flag(finish_label, LV_OBJ_FLAG_HIDDEN);

  if (chamber_sensor_key_.empty()) {
    lv_obj_add_flag(chamber_temp.get_container(), LV_OBJ_FLAG_HIDDEN);
  }
  for (auto *row : {heat_row, motion_row}) {
    lv_obj_set_height(row, scale_r(20));
  }
  for (ImageLabel *item : {&extruder_temp, &bed_temp, &chamber_temp, &print_speed, &flow_rate, &fans}) {
    item->use_inline(9);  // one size the longest of them fits
    lv_obj_set_size(item->get_container(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(item->get_container(), 1);  // two rows of three, in line
    lv_obj_move_foreground(item->get_container());
  }

  // a row of equal buttons, the word beside its icon
  lv_obj_set_flex_flow(buttons_cont, LV_FLEX_FLOW_ROW);
  for (ButtonContainer *b : {&pause_btn, &resume_btn, &again_btn, &cancel_btn, &finetune_btn, &objects_btn}) {
    if (tall() || lv_disp_get_hor_res(NULL) < 640) {
      b->use_plain();  // no room beside the icon
    } else {
      b->use_line();
    }
    lv_obj_set_style_pad_column(b->get_container(), gap(), 0);
    lv_obj_set_style_text_font(lv_obj_get_child(b->get_container(), 1), scale_font(9), 0);
    lv_obj_set_size(b->get_container(), 0, LV_PCT(100));
    lv_obj_set_flex_grow(b->get_container(), 1);
    lv_obj_move_foreground(b->get_container());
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
    lv_obj_del(status_cont);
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
  fans.update_label(fmt::format("{}%", fastest).c_str());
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
  back_btn.set_label(finished ? "Print complete" : paused ? "Paused" : "Printing");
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
  if (finished) {
    // Klipper winds its progress back once the file is closed
    show_progress(100);
    lv_obj_add_flag(time_left.get_container(), LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(time_left.get_container(), LV_OBJ_FLAG_HIDDEN);
  }
}

void PrintStatusPanel::show_progress(int percent) {
  lv_bar_set_value(progress_bar, percent, LV_ANIM_OFF);
  set_label_if_changed(progress_label, fmt::format("{}%", percent).c_str());
  mini_print_status.update_progress(percent);
}

std::string PrintStatusPanel::finish_text(bool or_left) {
  Config *conf = Config::get_instance();
  // printers run on UTC, so there is no time of day until its zone is chosen
  const int offset = conf->get<int32_t>("/ui/clock_utc_offset_min", KUtils::CLOCK_OFF);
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
                                                                   conf->get<bool>("/ui/clock_24h", true)));
  } else if (or_left) {
    text = KUtils::eta_string(remaining_s);
  }
  return text;
}

void PrintStatusPanel::show_finish() {
  const std::string text = finish_text(false);
  const bool shown = !text.empty();
  if (shown == lv_obj_has_flag(finish_label, LV_OBJ_FLAG_HIDDEN)) {
    if (shown) {
      lv_obj_clear_flag(finish_label, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(finish_label, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_width(layers.get_container(), shown ? LV_PCT(25) : LV_PCT(56));
    lv_obj_set_width(elapsed.get_container(), shown ? LV_PCT(28) : LV_PCT(42));
  }
  if (shown) {
    set_label_if_changed(finish_label, text.c_str());
  }
  mini_print_status.update_finish(text);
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

  auto v = State::get_instance()->get_data("/printer_state/configfile/settings/extruder/filament_diameter"_json_pointer);
  filament_diameter = v.is_number() ? v.template get<double>() : 1.750;
  extruder_target = -1;
  active_extruder_.clear();
  heater_bed_target = -1;

  // no preview until the next print's metadata arrives. Drop the finished print's decoded preview from LVGL's
  // image cache as well: it is keyed by file name, so it would otherwise sit in RAM until evicted and a
  // re-sliced file of the same name would keep showing the old picture.
  lv_obj_add_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);
  const void *old_src = lv_img_get_src(thumbnail);
  const std::string old_thumbnail = lv_img_src_get_type(old_src) == LV_IMG_SRC_FILE
      ? std::string(static_cast<const char *>(old_src)) : std::string();
  lv_img_set_src(thumbnail, NULL);

  mini_print_status.reset();
  mini_print_status.hide();
  if (!old_thumbnail.empty()) {
    lv_img_cache_invalidate_src(old_thumbnail.c_str());
  }
}

void PrintStatusPanel::init(json &fan_cfgs) {
  fan_speeds.clear();
  for (auto &f : fan_cfgs.items()) {
    std::string fan_name = f.key();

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

  auto thumb_detail = KUtils::get_thumbnail(gcode_file, j, scale_w(180));
  std::string fullpath = thumb_detail.first;
  if (fullpath.length() > 0) {
    LOG_TRACE("thumb path: {}", fullpath);
    std::lock_guard<std::mutex> lock(lv_lock);
    const std::string img_path = "A:" + fullpath;

    // reset() only drops the previous print's preview. This file may have been re-sliced under the same name
    // while the print list (which caches the same source) was never refreshed, so always decode it afresh.
    lv_img_cache_invalidate_src(img_path.c_str());
    lv_img_set_src(thumbnail, img_path.c_str());
    // as large as the cell, whole and in proportion; a small bitmap is
    // enlarged at most 2x so it stays crisp
    lv_obj_clear_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(thumbnail_cont);
    const int avail_w = lv_obj_get_content_width(thumbnail_cont);
    const int avail_h = lv_obj_get_content_height(thumbnail_cont);
    fit_img(thumbnail, avail_w, avail_h, 2 * LV_IMG_ZOOM_NONE);
    mini_print_status.update_img(img_path, thumb_detail.second);
  }
}

void PrintStatusPanel::consume(json &j) {
  std::lock_guard<std::mutex> lock(lv_lock);

  auto& pstate = j["/params/0/print_stats/state"_json_pointer];
  if (!pstate.is_null()) {
    auto print_status = pstate.template get<std::string>();
	  
    // a print starts on any move into printing except a resume. Not on a
    // filename change: clearing a finished print sends an empty filename, and
    // reprinting the same file sends none
    if (print_status == "printing" && print_state_ != "printing" && print_state_ != "paused") {
      reset();
      populate(); // State already holds this update's filename
      foreground(); // auto move to front when print is detected
    }
    const bool just_finished = print_status == "complete" && print_state_ != "complete";
    print_state_ = print_status;
    show_print_state(print_status);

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
    v = j[json::json_pointer("/params/0/" + active_extruder_ + "/target")];
    if (v.is_number()) {
      extruder_target = v.get<int>();
      extruder_temp.set_hot(extruder_target > 0);
    }
  }

  v = j["/params/0/heater_bed/target"_json_pointer];
  if (!v.is_null()) {
    heater_bed_target = v.template get<int>();
    bed_temp.set_hot(heater_bed_target > 0);
  }

  v = active_extruder_.empty() ? json()
      : j[json::json_pointer("/params/0/" + active_extruder_ + "/temperature")];
  if (v.is_number()) {
    if (extruder_target > 0) {
      extruder_temp.update_label(fmt::format("{}° / {}°", v.template get<int>(), extruder_target).c_str());
    } else {
      extruder_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
    }
  }

  v = j["/params/0/heater_bed/temperature"_json_pointer];
  if (!v.is_null()) {
    if (heater_bed_target > 0) {
      bed_temp.update_label(fmt::format("{}° / {}°", v.template get<int>(), heater_bed_target).c_str());
    } else {
      bed_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
    }
  }

  v = j[json::json_pointer(fmt::format("/params/0/{}/temperature", chamber_sensor_key_))];
  if (!v.is_null()) {
    chamber_temp.update_label(fmt::format("{}°", v.template get<int>()).c_str());
  }

  // speed
  auto speed = j["/params/0/motion_report/live_velocity"_json_pointer];
  if (!speed.is_null()) {
    int s = static_cast<int>(speed.template get<double>());
    print_speed.update_label((std::to_string(s) + " mm/s").c_str());
  }
  
  for (auto &f : fan_speeds) {
    std::string fan_name = f.first;

    int fv = f.second;
    auto fan_value = j[json::json_pointer(fmt::format("/params/0/{}/value", fan_name))];
    if (!fan_value.is_null()) {
      fv = static_cast<int>(fan_value.template get<double>() * 100);
      f.second = fv;
    }

    fan_value = j[json::json_pointer(fmt::format("/params/0/{}/speed", fan_name))];
    if (!fan_value.is_null()) {
      fv = static_cast<int>(fan_value.template get<double>() * 100);
      f.second = fv;
    }
  }

  show_fans();

  // progress
  v = j["/params/0/print_stats/print_duration"_json_pointer];
  if (!v.is_null()) {
    uint32_t passed = static_cast<uint32_t>(v.template get<float>());
    update_time_progress(passed);
  }
  show_finish();

  // progress percentage
  v = j["/params/0/virtual_sdcard/progress"_json_pointer];
  if (!v.is_null() && print_state_ != "complete") {
    show_progress(static_cast<int>(v.template get<double>() * 100));
  }

  v = j["/params/0/motion_report/live_extruder_velocity"_json_pointer];
  if (!v.is_null()) {
    double flow = pi() / 4 * std::pow(filament_diameter, 2) * v.template get<double>();
    flow_rate.update_label(fmt::format("{:.1f} mm3/s", flow > 0.0 ? flow : 0.0).c_str());
  }

  v = j["/params/0/pause_resume/is_paused"_json_pointer];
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

  // layers
  v = j["/params/0/print_stats/info"_json_pointer];
  update_layers(v);
}

void PrintStatusPanel::update_active_extruder(const json &update) {
  // toolhead.extruder is Klipper's active heater (also after ACTIVATE_EXTRUDER).
  // Notifications are patches, so use the saved state when this field is absent.
  json reported = update.value("/params/0/toolhead/extruder"_json_pointer, json());
  if (reported.is_null()) {
    reported = State::get_instance()->get_data(
        "/printer_state/toolhead/extruder"_json_pointer);
  }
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
  lv_obj_t *btn = lv_event_get_current_target(event);
  if (btn == back_btn.get_container()) {
    close();
  } else if (btn == pause_btn.get_container()) {
    if (!pause_btn.start_pressed_transition(2000)) {
      return;
    }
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

void PrintStatusPanel::update_layers(json &info) {
  layers.update_label(fmt::format("{} / {}", current_layer(info), max_layer(info)).c_str());
}

int PrintStatusPanel::max_layer(json &info) {
  if (!info.is_null()) {
    auto v = info["/total_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  // Status notifications are patches, so print_stats.info is normally absent
  // from updates unrelated to a layer change.  State retains the last value
  // reported by SET_PRINT_STATS_INFO.
  auto &stats_info = State::get_instance()->get_data("/printer_state/print_stats/info"_json_pointer);
  if (!stats_info.is_null()) {
    auto v = stats_info["/total_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  if (!current_file.is_null()) {
    auto v = current_file["/layer_count"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    } else {
      auto first_layer_height = current_file["/first_layer_height"_json_pointer];
      auto layer_height = current_file["/layer_height"_json_pointer];
      auto object_height = current_file["/object_height"_json_pointer];

      if (!first_layer_height.is_null() && !layer_height.is_null() && !object_height.is_null()) {
        auto layer = static_cast<int>(std::ceil((object_height.template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
        return layer > 0 ? layer : 0;
      }
    }
  }
  return 0;
}

int PrintStatusPanel::current_layer(json &info) {
  if (!info.is_null()) {
    auto v = info["/current_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  // See max_layer(): use the persisted slicer-reported layer before falling
  // back to an estimate derived from the current Z position.
  auto &stats_info = State::get_instance()->get_data("/printer_state/print_stats/info"_json_pointer);
  if (!stats_info.is_null()) {
    auto v = stats_info["/current_layer"_json_pointer];
    if (!v.is_null()) {
      return v.template get<int>();
    }
  }

  if (!current_file.is_null()) {
    State *s = State::get_instance();
    auto pd = s->get_data("/printer_state/print_stats/print_duration"_json_pointer);
    auto zpos = s->get_data("/printer_state/gcode_move/gcode_position/2"_json_pointer);

    auto first_layer_height = current_file["/first_layer_height"_json_pointer];
    auto layer_height = current_file["/layer_height"_json_pointer];

    if (!pd.is_null()
        && pd.template get<int>() > 0
        && !zpos.is_null()
        && !first_layer_height.is_null()
        && !layer_height.is_null()) {
      auto layer = static_cast<int>(std::ceil((zpos.template get<double>() - first_layer_height.template get<double>()) / layer_height.template get<double>() + 1));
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
