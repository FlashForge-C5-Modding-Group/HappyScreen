#include "message_sheet.h"
#include "message_log.h"
#include "config.h"
#include "error_help.h"
#include "sheet.h"
#include "theme.h"
#include "utils.h"

#include <ctime>
#include <fmt/format.h>

using namespace Theme;

// "3x  •  17:39  •  12 min ago", the clock only once its zone is chosen
static std::string when(const MessageLog::Entry &entry) {
  const uint32_t seconds = lv_tick_elaps(entry.tick) / 1000;
  std::string text = entry.count > 1 ? fmt::format("{}x  •  ", entry.count) : "";
  const Config *conf = Config::get_instance();
  const int offset = KUtils::clock_offset();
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

static void add_entry(lv_obj_t *list, const std::string &text, bool error, const char *help, const char *note) {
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
  lv_obj_set_style_text_color(mark, col(error ? DANGER : WARNING), 0);

  auto *lines = create_row(row);
  lv_obj_set_height(lines, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(lines, 1);
  lv_obj_set_flex_flow(lines, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lines, scale_r(2), 0);
  if (help != nullptr) {
    add_line(lines, I18n::tr(help), false);
  }
  add_line(lines, text.c_str(), help != nullptr);
  add_line(lines, note, true);
}

void open_message_sheet() {
  const Sheet sheet = open_sheet("Notifications");
  if (MessageLog::size() > 0) {
    auto *empty = create_text_btn(sheet.head, LV_SYMBOL_TRASH, [](lv_event_t *) {
      MessageLog::clear();
      close_sheet();
    }, nullptr);
    lv_obj_set_size(empty, scale_r(44), scale_r(34));
    lv_obj_move_to_index(empty, 1);
  }
  lv_obj_set_style_pad_row(sheet.list, 0, 0);
  for (const std::string &warning : MessageLog::warnings()) {
    add_entry(sheet.list, warning, false, nullptr, I18n::tr("Stays here until it is fixed"));
  }
  for (size_t i = 0; i < MessageLog::size(); ++i) {
    const MessageLog::Entry &entry = MessageLog::recent(i);
    add_entry(sheet.list, entry.text, entry.error, error_help(entry.text), when(entry).c_str());
  }
  if (MessageLog::size() == 0 && MessageLog::warnings().empty()) {
    auto *none = add_line(sheet.list, I18n::tr("No errors or warnings"), true);
    lv_obj_set_style_pad_ver(none, 4 * gap(), 0);
    lv_obj_set_style_text_align(none, LV_TEXT_ALIGN_CENTER, 0);
  }
  settle_sheet(sheet);
  MessageLog::mark_read();
}
