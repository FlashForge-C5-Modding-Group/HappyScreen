#include "history_page.h"

#include "config.h"
#include "i18n.h"
#include "icons.h"
#include "print_panel.h"
#include "print_result.h"
#include "simple_dialog.h"
#include "theme.h"
#include "utils.h"

#include <algorithm>
#include <ctime>
#include <fmt/core.h>

using namespace Theme;

namespace {

constexpr size_t PAGE = 30;  // jobs at a time, each comes with all the slicer said

double number(const json &object, const char *key) {
  const auto value = object.find(key);
  return value != object.end() && value->is_number() ? value->get<double>() : 0.0;
}

std::string text(const json &object, const char *key) {
  const auto value = object.find(key);
  return value != object.end() && value->is_string() ? value->get<std::string>() : "";
}

std::string print_name(const std::string &path) {
  const std::string name = path.substr(path.find_last_of('/') + 1);
  return name.substr(0, name.rfind(".gcode"));
}

}  // namespace

HistoryPage::~HistoryPage() {
  close();
}

HistoryPage::Job HistoryPage::read(const json &from) {
  Job job;
  job.file = text(from, "filename");
  job.status = text(from, "status");
  job.started = number(from, "start_time");
  job.seconds = number(from, "print_duration");
  job.exists = from.value("exists", json()) == true;
  const double used = number(from, "filament_used");
  job.metres = used / 1000;
  const auto metadata = from.find("metadata");
  if (metadata != from.end() && metadata->is_object()) {
    const double total = number(*metadata, "filament_total");
    if (total > 0) {  // a print that was stopped took a part of it
      job.grams = number(*metadata, "filament_weight_total") * std::min(1.0, used / total);
    }
    const std::string material = text(*metadata, "filament_type");
    job.material = material.substr(0, material.find(';'));  // one for each tool
  }
  return job;
}

std::string HistoryPage::line(const Job &job) {
  std::vector<std::string> parts;
  if (job.started > 0) {
    const int offset = KUtils::clock_offset();
    const std::time_t local = static_cast<std::time_t>(job.started) + (offset == KUtils::CLOCK_OFF ? 0 : offset * 60);
    std::tm date{};
    char day[24] = "";
    if (gmtime_r(&local, &date) != nullptr) {
      std::strftime(day, sizeof day, "%Y-%m-%d", &date);
    }
    // the printer runs on UTC: the hour only once its zone is known
    parts.push_back(offset == KUtils::CLOCK_OFF ? day
        : fmt::format("{} {}", day, KUtils::clock_text(local, Config::get_instance()->get<bool>("/ui/clock_24h", true))));
  }
  if (job.seconds >= 1) {
    parts.push_back(KUtils::eta_string(static_cast<int64_t>(job.seconds)));
  }
  std::string filament = job.grams >= 0.5 ? fmt::format("{:.0f} g", job.grams)
      : job.metres >= 0.05 ? fmt::format("{:.1f} m", job.metres) : "";
  if (!filament.empty() && !job.material.empty()) {
    filament += " " + job.material;
  }
  if (!filament.empty()) {
    parts.push_back(filament);
  }
  std::string out;
  for (const std::string &part : parts) {
    out += (out.empty() ? "" : "  •  ") + part;
  }
  return out;
}

void HistoryPage::open() {
  close();
  opened++;
  page = create_screen(NULL);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<HistoryPage *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header("Print history");
  auto *body = create_row(page);
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  auto *tabs = create_row(body);
  lv_obj_set_size(tabs, LV_PCT(100), scale_r(34));
  lv_obj_set_flex_flow(tabs, LV_FLEX_FLOW_ROW);
  static const char *const NAMES[] = {"All", "Finished", "Not finished"};
  for (int i = 0; i < 3; i++) {
    filters[i] = create_text_btn(tabs, NAMES[i], [](lv_event_t *e) {
      auto *self = static_cast<HistoryPage *>(lv_event_get_user_data(e));
      self->show(static_cast<Filter>(lv_obj_get_index(lv_event_get_current_target(e))));
    }, this);
    lv_obj_set_size(filters[i], 0, LV_PCT(100));
    lv_obj_set_flex_grow(filters[i], 1);
  }
  list = lv_table_create(body);
  lv_obj_set_width(list, LV_PCT(100));
  lv_obj_set_height(list, 0);
  lv_obj_set_flex_grow(list, 1);
  fill_table_width(list);
  const lv_font_t *font = lv_obj_get_style_text_font(list, LV_PART_ITEMS);
  lv_obj_set_style_pad_ver(list, (scale_r(42) - lv_font_get_line_height(font)) / 2, LV_PART_ITEMS);
  manage_scroll(list);
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    uint16_t row = LV_TABLE_CELL_NONE;
    uint16_t column = LV_TABLE_CELL_NONE;
    lv_table_get_selected_cell(lv_event_get_target(e), &row, &column);
    static_cast<HistoryPage *>(lv_event_get_user_data(e))->select(row);
  }, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    static_cast<HistoryPage *>(lv_event_get_user_data(e))->draw_row(e);
  }, LV_EVENT_DRAW_PART_END, this);
  lv_obj_add_event_cb(list, [](lv_event_t *e) {
    auto *self = static_cast<HistoryPage *>(lv_event_get_user_data(e));
    if (lv_obj_get_scroll_bottom(self->list) < lv_obj_get_height(self->list)) {
      self->load();
    }
  }, LV_EVENT_SCROLL_END, this);
  note = lv_label_create(body);
  lv_obj_add_flag(note, LV_OBJ_FLAG_IGNORE_LAYOUT);
  lv_obj_center(note);
  more = true;
  filter = ALL;
  refresh();
  load();
}

void HistoryPage::close() {
  if (page == nullptr) {
    return;
  }
  header.reset();
  lv_obj_del(page);
  page = nullptr;
  list = nullptr;
  note = nullptr;
  std::vector<Job>().swap(jobs);
  std::vector<size_t>().swap(rows);
  asked = 0;
  loading = false;
  failed = false;
}

void HistoryPage::load() {
  if (page == nullptr || loading || !more) {
    return;
  }
  loading = true;
  const uint32_t mine = opened;
  ws.send_jsonrpc("server.history.list", {{"limit", PAGE}, {"start", asked}, {"order", "desc"}}, [this, mine](json &d) {
    std::vector<Job> read_jobs;
    size_t count = 0;
    const json answer = d.value("/result/jobs"_json_pointer, json());
    if (answer.is_array()) {
      count = answer.size();
      for (const json &job : answer) {
        if (job.is_object() && job.value("status", "") != "in_progress") {
          read_jobs.push_back(read(job));
        }
      }
    }
    std::lock_guard<std::mutex> lock(lv_lock);
    if (page == nullptr || mine != opened) {
      return;
    }
    loading = false;
    failed = !answer.is_array();
    asked += count;
    more = count == PAGE;
    jobs.insert(jobs.end(), read_jobs.begin(), read_jobs.end());
    refresh();
  });
}

void HistoryPage::show(Filter which) {
  if (which == filter) {
    return;
  }
  filter = which;
  lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
  refresh();
}

void HistoryPage::refresh() {
  rows.clear();
  for (size_t i = 0; i < jobs.size(); i++) {
    if (filter == ALL || (jobs[i].status == "completed") == (filter == FINISHED)) {
      rows.push_back(i);
    }
  }
  for (int i = 0; i < 3; i++) {
    set_action_btn(filters[i], true, i == filter ? theme_primary() : col(RAISED));
    lv_obj_set_style_text_color(lv_obj_get_child(filters[i], 0), col(i == filter ? ON_PRIMARY : TEXT), 0);
  }
  if (rows.empty()) {
    lv_obj_add_flag(list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(note, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(note, failed ? "Could not load the print history" : more ? "Loading..." : "No prints here yet");
  } else {
    lv_obj_clear_flag(list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
    set_drawn_rows(list, rows.size());
  }
  refresh_scroll(list);
  lv_obj_invalidate(list);
  // a filter can leave less than a page of them
  if (more && !failed && rows.size() * scale_r(42) < static_cast<size_t>(lv_disp_get_ver_res(NULL))) {
    load();
  }
}

void HistoryPage::draw_row(lv_event_t *e) {
  const lv_obj_draw_part_dsc_t *part = lv_event_get_draw_part_dsc(e);
  if (part->part != LV_PART_ITEMS || part->id >= rows.size()) {
    return;
  }
  const Job &job = jobs[rows[part->id]];
  const auto look = print_result(job.status);
  const lv_area_t &row = *part->draw_area;
  lv_draw_ctx_t *ctx = part->draw_ctx;
  const lv_coord_t middle = (row.y1 + row.y2) / 2;
  const lv_coord_t size = scale_r(24);
  const lv_coord_t start = row.x1 + 2 * gap();
  const lv_area_t mark = {start, static_cast<lv_coord_t>(middle - size / 2), static_cast<lv_coord_t>(start + size - 1),
                          static_cast<lv_coord_t>(middle + size / 2 - 1)};
  lv_draw_rect_dsc_t disc;
  lv_draw_rect_dsc_init(&disc);
  disc.radius = LV_RADIUS_CIRCLE;
  disc.bg_color = col(look.colour);
  lv_draw_rect(ctx, &disc, &mark);
  const lv_font_t *symbol = scale_font(12);
  lv_area_t inside = mark;
  inside.y1 = middle - lv_font_get_line_height(symbol) / 2;
  draw_text(ctx, inside, look.symbol, symbol, text_on(col(look.colour)), LV_TEXT_ALIGN_CENTER);

  const lv_font_t *big = scale_font(14);
  const lv_font_t *small = scale_font(10);
  const lv_coord_t top = middle - (lv_font_get_line_height(big) + lv_font_get_line_height(small)) / 2;
  const lv_coord_t left = mark.x2 + 2 * gap();
  const lv_coord_t right = row.x2 - 2 * gap();
  draw_text(ctx, {left, top, right, row.y2}, print_name(job.file), big, col(job.exists ? TEXT : TEXT_DIM));
  draw_text(ctx, {left, static_cast<lv_coord_t>(top + lv_font_get_line_height(big)), right, row.y2}, line(job), small,
            col(TEXT_DIM));
}

void HistoryPage::select(size_t row) {
  if (row >= rows.size()) {
    return;
  }
  const Job &job = jobs[rows[row]];
  selected = job.file;
  std::string detail = fmt::format(I18n::tr(print_result(job.status).text), "");
  detail = detail.substr(0, detail.find_last_not_of(' ') + 1) + "\n" + line(job);
  if (!job.exists) {
    detail += std::string("\n\n") + I18n::tr("This file is no longer on the printer");
  }
  static const char *again[] = {"Back", "Print again", ""};
  static const char *back[] = {"Back", ""};
  SimpleDialogOptions options;
  options.buttons = job.exists && !PrintPanel::printer_busy() ? again : back;
  options.user_data = this;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *user_data) {
    auto *self = static_cast<HistoryPage *>(user_data);
    if (button == 1 && self->print) {
      self->print(self->selected);
    }
  };
  create_configurable_dialog(lv_layer_top(), print_name(job.file).c_str(), detail.c_str(), options);
}
