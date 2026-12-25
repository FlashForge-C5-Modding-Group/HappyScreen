#include "file_panel.h"
#include "icons.h"
#include "mmu_panel.h"  // parse_colour
#include "mmu_tools.h"
#include "theme.h"
#include "utils.h"
#include "logger.h"

#include <algorithm>
#include <ctime>
#include <vector>

using namespace Theme;

static const size_t MAX_FILAMENTS = 8;  // chips that fit beside the preview; the rest are counted

FilePanel::FilePanel(lv_obj_t *parent)
  : file_cont(create_row(parent))
  , thumbnail_box(lv_obj_create(file_cont))
  , thumbnail(lv_img_create(thumbnail_box))
  , text(create_row(file_cont))
  , details(create_row(text))
  , fname_label(lv_label_create(details))
  , facts(create_row(details))
  , filaments(create_row(details))
  , message_label(lv_label_create(details))
  , action_row(NULL)
{
  // the preview on a card; the name, the facts and the actions beside it
  lv_obj_set_flex_flow(file_cont, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_row(file_cont, 2 * gap(), 0);
  lv_obj_set_style_pad_column(file_cont, 2 * gap(), 0);
  lv_obj_add_style(thumbnail_box, &styles().row_card, 0);
  lv_obj_clear_flag(thumbnail_box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(thumbnail_box, tall() ? LV_PCT(100) : LV_PCT(46), tall() ? LV_PCT(48) : LV_PCT(100));
  lv_obj_center(thumbnail);
  lv_obj_set_size(text, tall() ? LV_PCT(100) : 0, tall() ? 0 : LV_PCT(100));
  lv_obj_set_flex_grow(text, 1);
  lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(text, gap(), 0);
  // the height the actions leave
  lv_obj_set_width(details, LV_PCT(100));
  lv_obj_set_flex_grow(details, 1);
  lv_obj_set_flex_flow(details, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(details, 3 * gap() / 2, 0);
  manage_scroll(details);

  // REAL: the object is the zoomed bitmap; refresh_view() picks the zoom
  // that fits its card
  lv_img_set_size_mode(thumbnail, LV_IMG_SIZE_MODE_REAL);
  lv_obj_set_width(fname_label, LV_PCT(100));
  lv_label_set_long_mode(fname_label, LV_LABEL_LONG_WRAP);  // the one place with the whole name
  lv_obj_set_style_text_font(fname_label, scale_font(16), 0);
  lv_obj_set_style_max_height(fname_label, 3 * lv_font_get_line_height(scale_font(16)), 0);
  lv_label_set_text(fname_label, "");

  // how long, how much, how many layers, from when: two by two
  static lv_coord_t cols[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
  static lv_coord_t rows[] = {LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
  lv_obj_set_size(facts, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_row(facts, 2 * gap(), 0);
  lv_obj_set_grid_dsc_array(facts, cols, rows);
  const lv_img_dsc_t *const icons[] = {Icons::HOURGLASS, Icons::NAV_SPOOL, Icons::LAYERS_IMG, Icons::CLOCK_IMG};
  for (int i = 0; i < 4; i++) {
    lv_obj_t *cell = create_row(facts);
    lv_obj_set_height(cell, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_grid_cell(cell, LV_GRID_ALIGN_STRETCH, i % 2, 1, LV_GRID_ALIGN_CENTER, i / 2, 1);
    lv_obj_t *icon = lv_img_create(cell);
    lv_img_set_src(icon, icons[i]);
    style_icon(icon);
    fit_img(icon, scale_r(16), scale_r(16));
    fact_labels[i] = lv_label_create(cell);
    lv_obj_set_width(fact_labels[i], 0);
    lv_obj_set_flex_grow(fact_labels[i], 1);
    lv_obj_set_style_text_font(fact_labels[i], scale_font(14), 0);
    lv_label_set_text(fact_labels[i], "");
    fit_text(fact_labels[i]);
  }

  lv_obj_set_size(filaments, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(filaments, LV_FLEX_FLOW_ROW_WRAP);

  lv_obj_add_style(message_label, &styles().dim_label, 0);
  lv_obj_set_width(message_label, LV_PCT(100));
  lv_label_set_long_mode(message_label, LV_LABEL_LONG_WRAP);
  lv_label_set_text(message_label, "");
  lv_label_set_recolor(message_label, true);

  action_row = create_row(text);
  lv_obj_set_size(action_row, LV_PCT(100), scale_r(50));
  lv_obj_set_flex_flow(action_row, LV_FLEX_FLOW_ROW);

  lv_obj_add_event_cb(file_cont, [](lv_event_t *e) {
    static_cast<FilePanel *>(lv_event_get_user_data(e))->file_cont = NULL;
  }, LV_EVENT_DELETE, this);
}

FilePanel::~FilePanel() {
  if (file_cont != NULL) {
    lv_obj_del(file_cont);
    file_cont = NULL;
  }
}

void FilePanel::show_details(bool shown) {
  for (lv_obj_t *obj : {facts, filaments}) {
    if (shown) {
      lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

void FilePanel::clear_view(const std::string &gcode_path, const char *message) {
  lv_label_set_text(fname_label, gcode_path.c_str());
  lv_label_set_text(message_label, message);
  show_details(false);
  lv_obj_scroll_to_y(details, 0, LV_ANIM_OFF);
  lv_img_set_src(thumbnail, NULL);
  lv_obj_add_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);
}

void FilePanel::refresh_view(json &j, const std::string &gcode_path, const std::string &thumbnail_path) {
  const json &file = j["result"];
  const auto number = [&file](const char *key) {
    const auto found = file.find(key);
    return found != file.end() && found->is_number() ? found->get<double>() : 0.0;
  };
  lv_label_set_text(fname_label, gcode_path.c_str());
  lv_label_set_text(message_label, "");
  show_details(true);

  const double eta = number("estimated_time");
  const double weight = number("filament_weight_total");
  const double layers = number("layer_count");
  const double height = number("object_height");
  const std::time_t modified = (std::time_t)number("modified");
  char date[24] = "-";
  if (modified > 0) {
    std::strftime(date, sizeof date, "%Y-%m-%d", std::localtime(&modified));
  }
  lv_label_set_text(fact_labels[0], eta > 0 ? KUtils::eta_string((int)eta).c_str() : "-");
  lv_label_set_text(fact_labels[1], weight > 0 ? fmt::format("{:.1f} g", weight).c_str() : "-");
  lv_label_set_text(fact_labels[2], layers > 0 ? fmt::format("{:.0f}", layers).c_str()
                                    : height > 0 ? fmt::format("{:.1f} mm", height).c_str() : "-");
  lv_label_set_text(fact_labels[3], date);

  // what it prints with
  lv_obj_clean(filaments);
  const std::vector<MmuFileTool> tools = mmu_file_tools(j);
  const auto chip = [this](const std::string &words, bool known, lv_color_t colour) {
    lv_obj_t *label = lv_label_create(filaments);
    (lv_label_set_text)(label, words.c_str());
    lv_obj_set_style_text_font(label, scale_font(12), 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(label, known ? colour : col(RAISED), 0);
    lv_obj_set_style_text_color(label, known ? text_on(colour) : col(TEXT), 0);
    lv_obj_set_style_border_color(label, col(TEXT_DIM), 0);
    lv_obj_set_style_border_width(label, known && lv_color_brightness(colour) < 60 ? 1 : 0, 0);
    lv_obj_set_style_radius(label, radius_sm(), 0);
    lv_obj_set_style_pad_hor(label, gap(), 0);
    lv_obj_set_style_pad_ver(label, gap() / 2, 0);
  };
  for (size_t i = 0; i < std::min(tools.size(), MAX_FILAMENTS); i++) {
    lv_color_t colour;
    const bool known = parse_colour(tools[i].colour, &colour);
    chip(tools[i].material.empty() ? fmt::format("T{}", tools[i].tool)
                                   : fmt::format("T{}  {}", tools[i].tool, tools[i].material), known, colour);
  }
  if (tools.size() > MAX_FILAMENTS) {
    chip(fmt::format("+{}", tools.size() - MAX_FILAMENTS), false, lv_color_t());
  }
  refresh_scroll(details);

  if (!thumbnail_path.empty()) {
    lv_img_set_src(thumbnail, ("A:" + thumbnail_path).c_str());
    lv_obj_clear_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);
    // a small thumbnail may grow to fill its card, but no further than 2x or
    // it blurs
    lv_obj_update_layout(file_cont);
    fit_img(thumbnail, lv_obj_get_content_width(thumbnail_box), lv_obj_get_content_height(thumbnail_box),
            2 * LV_IMG_ZOOM_NONE);
  } else {
    lv_img_set_src(thumbnail, NULL);
    lv_obj_add_flag(thumbnail, LV_OBJ_FLAG_HIDDEN);
  }
}

void FilePanel::show_note(const std::string &note) {
  lv_label_set_text(message_label, note.c_str());
  refresh_scroll(details);
}

lv_obj_t *FilePanel::get_container() {
  return file_cont;
}
