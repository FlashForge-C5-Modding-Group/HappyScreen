#include "test_display.h"
#include "error_help.h"
#include "message_log.h"
#include "message_sheet.h"
#include "notification_banner.h"
#include "theme.h"
#include <cassert>
#include <cstdio>
#include <cstring>

uint32_t custom_tick_get() { return 0; }
namespace Theme {
int scale_r(int px) { return px; }
// Use a font distinct from LV_FONT_DEFAULT to catch unscaled overlay text.
const lv_font_t *scale_font(int) {
  return &lv_font_montserrat_20;
}
lv_color_t col(Colour colour) { return lv_color_hex(0x101010 * (int(colour) + 1)); }
lv_color_t text_on(lv_color_t) { return lv_color_white(); }
}
static int sheets_opened = 0;
void open_message_sheet() { ++sheets_opened; }

static void test_message_log() {
  MessageLog::clear();
  MessageLog::add("Filament jam", true);
  MessageLog::add("Filament jam", true);
  assert(MessageLog::size() == 1);
  assert(MessageLog::recent(0).count == 2);
  for (size_t i = 0; i < MessageLog::CAPACITY + 5; ++i) {
    MessageLog::add("Error " + std::to_string(i), i % 2 == 0);
  }
  assert(MessageLog::size() == MessageLog::CAPACITY);
  assert(MessageLog::recent(0).text == "Error 24");
  assert(MessageLog::recent(MessageLog::CAPACITY - 1).text == "Error 5");
  assert(!MessageLog::recent(MessageLog::CAPACITY - 1).error);

  // A long one is cut before a letter of several bytes, not through it, and
  // still counts as the same when it comes again.
  const std::string text = std::string(299, 'a') + "\xc3\xa4 and more";
  MessageLog::add(text, true);
  MessageLog::add(text, true);
  assert(MessageLog::recent(0).text == std::string(299, 'a'));
  assert(MessageLog::recent(0).count == 2);

  // The reason of a shutdown wins over the shutdown itself.
  assert(std::strstr(error_help("MCU 'mcu' shutdown: ADC out of range"), "sensor"));
  assert(std::strstr(error_help("MCU 'mcu' shutdown: Watchdog timer!"), "Restart the firmware"));
  assert(error_help("Filament jam") == nullptr);
  MessageLog::clear();
  assert(MessageLog::size() == 0);

  // New until it was on the screen, and again when an error comes back.
  int told = 0;
  MessageLog::changed = [&told] { ++told; };
  assert(!MessageLog::unread());
  MessageLog::add("Filament jam", true);
  assert(MessageLog::unread() && told == 1);
  MessageLog::mark_read();
  assert(!MessageLog::unread());
  MessageLog::add("Filament jam", true);
  assert(MessageLog::unread());
  MessageLog::clear();
  assert(!MessageLog::unread());

  // Klipper's own stay until it drops them, whatever is cleared here. One that
  // was read is not new after a restart, which takes them away for a moment.
  MessageLog::set_warnings({"old option"});
  assert(MessageLog::unread());
  MessageLog::mark_read();
  MessageLog::clear();
  assert(!MessageLog::unread() && MessageLog::warnings().size() == 1);
  MessageLog::set_warnings({});
  MessageLog::set_warnings({"old option"});
  assert(!MessageLog::unread());
  MessageLog::set_warnings({"old option", "old firmware"});
  assert(MessageLog::unread());
  told = 0;
  MessageLog::set_warnings({"old option", "old firmware"});
  assert(told == 0);
  MessageLog::set_warnings({});
  assert(!MessageLog::unread());
  MessageLog::changed = nullptr;
}

static void test_tap(NotificationBanner &banner, lv_obj_t *overlay, lv_obj_t *text) {
  using Source = NotificationBanner::Source;
  using Level = NotificationBanner::Level;
  int acknowledgements = 0;

  // What was said stays readable below the explanation, and messages that are
  // no problem are not kept.
  banner.show(Source::Display, "Heating", Level::Info);
  assert(!lv_obj_is_clickable(overlay));
  assert(MessageLog::size() == 0);
  banner.show(Source::Klipper, "Must home axis first: 0 0 5 [0]", Level::Error);
  assert(std::strcmp(lv_label_get_text(text), "Home the printer first.\nMust home axis first: 0 0 5 [0]") == 0);
  assert(MessageLog::recent(0).text == "Must home axis first: 0 0 5 [0]");

  // Reading an error puts it away; a fault that has to be acknowledged stays.
  lv_obj_send_event(overlay, LV_EVENT_CLICKED, nullptr);
  assert(sheets_opened == 1);
  assert(!banner.visible(Source::Klipper));
  banner.show(Source::Mmu, "Filament jam", Level::Error, [&]() { ++acknowledgements; });
  lv_obj_send_event(overlay, LV_EVENT_CLICKED, nullptr);
  assert(sheets_opened == 2);
  assert(banner.visible(Source::Mmu));
  assert(acknowledgements == 0);

  // Going offline takes the banner away, not the history.
  banner.clear_all();
  assert(MessageLog::size() == 2);
}

int main(int argc, char **argv) {
  const bool small = argc > 1 && std::strcmp(argv[1], "--small") == 0;
  lv_init();
  create_test_display(small ? 480 : 800, small ? 272 : 480);

  using Source = NotificationBanner::Source;
  using Level = NotificationBanner::Level;
  auto &banner = NotificationBanner::instance();
  int acknowledgements = 0;
  banner.show(Source::Display, "Ready", Level::Info);
  lv_obj_t *overlay = lv_obj_get_child(lv_layer_top(), 0);
  lv_obj_t *text = lv_obj_get_child(overlay, 0);
  lv_obj_t *close = lv_obj_get_child(overlay, 1);
  assert(lv_obj_get_child_count(overlay) == 2); // message and close button only
  lv_obj_update_layout(overlay);
  const auto font = Theme::scale_font(12);
  assert(lv_obj_get_style_text_font(text, LV_PART_MAIN) == font);
  assert(lv_obj_get_style_text_font(lv_obj_get_child(close, 0), LV_PART_MAIN) == font);
  const auto line_height = lv_font_get_line_height(lv_obj_get_style_text_font(text, LV_PART_MAIN));
  assert(lv_obj_get_height(overlay) == line_height + 16);
  assert(lv_obj_get_height(close) == line_height);
  assert(lv_obj_get_x(close) > lv_obj_get_x(text) + lv_obj_get_width(text));

  banner.show(Source::Mmu, "Filament jam", Level::Error,
              [&]() { ++acknowledgements; });
  assert(lv_obj_get_child_count(lv_layer_top()) == 1);
  assert(std::strcmp(lv_label_get_text(text), "Filament jam") == 0);
  assert(lv_obj_get_child_count(overlay) == 2);
  assert(acknowledgements == 0);
  lv_obj_update_layout(overlay);
  assert(lv_obj_get_height(overlay) == line_height + 16);

  // A later Klipper error takes the overlay; dismissal restores the MMU fault.
  banner.show(Source::Klipper, "Move out of range", Level::Error);
  assert(std::strcmp(lv_label_get_text(text), "Move out of range") == 0);
  lv_obj_send_event(close, LV_EVENT_CLICKED, nullptr);
  assert(std::strcmp(lv_label_get_text(text), "Filament jam") == 0);
  lv_obj_send_event(close, LV_EVENT_CLICKED, nullptr);
  assert(acknowledgements == 1);
  assert(std::strcmp(lv_label_get_text(text), "Ready") == 0);
  banner.show(Source::Mmu, "Filament jam", Level::Error);
  assert(!banner.visible(Source::Mmu)); // status updates don't reopen a fault
  banner.clear(Source::Mmu);
  banner.show(Source::Mmu, "Filament jam", Level::Error);
  assert(banner.visible(Source::Mmu)); // a cleared fault can recur

  // Information never replaces a fault, and long messages wrap beside X.
  banner.show(Source::Display, "Heating", Level::Info);
  assert(std::strcmp(lv_label_get_text(text), "Filament jam") == 0);
  banner.show(Source::Mmu,
              "A long MMU message that needs several lines to describe a filament loading failure. "
              "Check that the filament is free to move before retrying the load.", Level::Error);
  lv_obj_update_layout(overlay);
  assert(lv_obj_get_height(overlay) > line_height + 16);
  assert(lv_obj_get_x(close) >= lv_obj_get_x(text) + lv_obj_get_width(text));
  // Going offline clears active, queued and dismissed messages without
  // acknowledging faults or sending dismissal commands to the printer.
  banner.show(Source::Mmu, "Filament jam", Level::Error,
              [&]() { ++acknowledgements; });
  banner.clear_all();
  assert(!banner.visible(Source::Display));
  assert(!banner.visible(Source::Klipper));
  assert(!banner.visible(Source::Mmu));
  assert(lv_obj_is_hidden(overlay));
  assert(acknowledgements == 1);
  lv_obj_send_event(close, LV_EVENT_CLICKED, nullptr);
  assert(acknowledgements == 1);

  // Identical messages from a new session can appear again, including ones
  // that were dismissed in the previous session.
  banner.show(Source::Display, "Heating", Level::Info);
  assert(std::strcmp(lv_label_get_text(text), "Heating") == 0);
  banner.show(Source::Klipper, "Move out of range", Level::Error);
  assert(std::strcmp(lv_label_get_text(text), "Move out of range") == 0);
  banner.show(Source::Mmu, "Filament jam", Level::Error);
  assert(std::strcmp(lv_label_get_text(text), "Filament jam") == 0);
  lv_obj_send_event(close, LV_EVENT_CLICKED, nullptr);
  assert(acknowledgements == 1); // the old session's callback was discarded
  banner.clear_all();
  banner.clear_all(); // repeated disconnect/shutdown events are harmless
  assert(lv_obj_is_hidden(overlay));
  test_message_log();
  test_tap(banner, overlay, text);
  std::puts("notification banner tests passed");
}
