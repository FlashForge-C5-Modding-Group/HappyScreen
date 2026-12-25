#include "message_sheet.h"
#include "message_log.h"
#include "config.h"
#include "error_help.h"
#include "mmu_panel.h"  // create_popout
#include "theme.h"
#include "utils.h"

#include <ctime>
#include <fmt/core.h>

using namespace Theme;

static lv_obj_t *sheet = nullptr;

static void close_sheet() {
  if (sheet != nullptr) {
    lv_obj_del_async(sheet);
    sheet = nullptr;
  }
}

// "3x  •  17:39  •  12 min ago", the clock only once its zone is chosen
static std::string when(const MessageLog::Entry &entry) {
  const uint32_t seconds = lv_tick_elaps(entry.tick) / 1000;
  std::string text = entry.count > 1 ? fmt::format("{}x  •  ", entry.count) : "";
  const Config *conf = Config::get_instance();
  const int offset = conf->get<int32_t>("/ui/clock_utc_offset_min", KUtils::CLOCK_OFF);
  if (offset != KUtils::CLOCK_OFF) {
    text += KUtils::clock_text(std::time(nullptr) - seconds + offset * 60, conf->get<bool>("/ui/clock_24h", true)) + "  •  ";
  }
  if (seconds < 60) {
    return text + I18n::tr("just now");
  }
  if (seconds < 3600) {
    return text + fmt::format(I18n::tr("{} min ago"), seconds / 60);
  }
  if (seconds < 86400) {
    return text + fmt::format(I18n::tr("{} h ago"), seconds / 3600);
  }
  return text + fmt::format(I18n::tr("{} d ago"), seconds / 86400);
}

static lv_obj_t *add_line(lv_obj_t *parent, const char *text, bool dim) {
  auto *label = lv_label_create(parent);
  lv_obj_set_width(label, LV_PCT(100));
  if (dim) {
    lv_obj_add_style(label, &styles().dim_label, 0);
  }
  (lv_label_set_text)(label, text);
  return label;
}

static void add_entry(lv_obj_t *list, const MessageLog::Entry &entry) {
  auto *row = create_row(list);
  lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, 2 * gap(), 0);
  lv_obj_set_style_pad_ver(row, gap(), 0);
  lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(row, border_w(), 0);
  lv_obj_set_style_border_color(row, col(BORDER), 0);

  auto *mark = lv_label_create(row);
  (lv_label_set_text)(mark, LV_SYMBOL_WARNING);
  lv_obj_set_style_text_color(mark, col(entry.error ? DANGER : WARNING), 0);

  auto *lines = create_row(row);
  lv_obj_set_height(lines, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(lines, 1);
  lv_obj_set_flex_flow(lines, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lines, scale_r(2), 0);
  const char *help = error_help(entry.text);
  if (help != nullptr) {
    add_line(lines, I18n::tr(help), false);
  }
  add_line(lines, entry.text.c_str(), help != nullptr);
  add_line(lines, when(entry).c_str(), true);
}

void open_message_sheet() {
  close_sheet();
  auto *box = create_popout(&sheet, [](lv_event_t *e) {
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
      close_sheet();
    }
  }, nullptr);
  lv_obj_set_parent(sheet, lv_layer_top());  // above the banner that opened it
  lv_obj_set_style_text_font(sheet, scale_font(14), 0);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);

  auto *head = create_row(box);
  lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *title = lv_label_create(head);
  lv_label_set_text(title, "Messages");
  lv_obj_set_flex_grow(title, 1);
  lv_obj_set_style_text_font(title, scale_font(18), 0);
  if (MessageLog::size() > 0) {
    auto *empty = create_text_btn(head, LV_SYMBOL_TRASH, [](lv_event_t *) {
      MessageLog::clear();
      close_sheet();
    }, nullptr);
    lv_obj_set_size(empty, scale_r(44), scale_r(34));
  }
  auto *close = create_text_btn(head, LV_SYMBOL_CLOSE, [](lv_event_t *) { close_sheet(); }, nullptr);
  lv_obj_set_size(close, scale_r(44), scale_r(34));

  auto *list = create_row(box);
  lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(list, 0, 0);
  for (size_t i = 0; i < MessageLog::size(); ++i) {
    add_entry(list, MessageLog::recent(i));
  }
  if (MessageLog::size() == 0) {
    auto *none = add_line(list, I18n::tr("No errors or warnings"), true);
    lv_obj_set_style_pad_ver(none, 4 * gap(), 0);
    lv_obj_set_style_text_align(none, LV_TEXT_ALIGN_CENTER, 0);
  }
  lv_obj_update_layout(box);
  if (lv_obj_get_height(box) >= popout_max_h()) {
    lv_obj_set_height(box, popout_max_h());
    lv_obj_set_flex_grow(list, 1);
  }
  manage_scroll(list);
}
