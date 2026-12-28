#include "console_panel.h"
#include "android_app.h"
#include "easter_eggs.h"
#include "console_colour.h"
#include "config.h"
#include "state.h"
#include "logger.h"
#include "klipper_temp_filter.h"
#include "message_sheet.h"
#include "mmu_panel.h"  // create_popout
#include "print_panel.h"
#include "setting_panel.h"  // create_setting_row
#include "sheet.h"
#include "icons.h"
#include "theme.h"
#include "utils.h"

using namespace Theme;

#include <algorithm>
#include <cstdio>
#include <cctype>
#include <ctime>

LV_FONT_DECLARE(dejavusans_mono_14);
static const lv_font_t *mono_font() {
#ifdef __ANDROID__
  return AndroidApp::console_font();
#else
  return &dejavusans_mono_14;
#endif
}

static constexpr size_t HISTORY = 5;  // as many as fit above each other

ConsolePanel::ConsolePanel(KWebSocketClient &websocket_client, std::mutex &lock, lv_obj_t *parent)
  : ws(websocket_client)
  , lv_lock(lock)
  , console_cont(create_screen(parent))
  , top_cont(create_row(console_cont))
  , output(lv_textarea_create(top_cont))
  , lower_cont(create_row(console_cont))
  , bottom_cont(create_row(lower_cont))
  , input(lv_textarea_create(bottom_cont))
  , kb(lv_keyboard_create(lower_cont))
  , eggs_btn(bottom_cont, Icons::EGG, "", [](lv_event_t *e) {
      static_cast<ConsolePanel *>(lv_event_get_user_data(e))->open_eggs();
    }, this)
  , history_btn(bottom_cont, Icons::CLOCK_IMG, "", [](lv_event_t *e) {
      static_cast<ConsolePanel *>(lv_event_get_user_data(e))->open_history();
    }, this)
  , messages_btn(bottom_cont, Icons::INFO_IMG, "", [](lv_event_t *) { open_message_sheet(); }, nullptr)
  , delete_btn(bottom_cont, Icons::DELETE_IMG, "", &ConsolePanel::_handle_delete_btn, this)
{
  lv_obj_set_flex_flow(console_cont, LV_FLEX_FLOW_COLUMN);

  lv_obj_set_flex_grow(top_cont, 1);
  lv_obj_set_width(top_cont, LV_PCT(100));

  // The log is a textarea wearing the panel look over the theme's input look
  // (panel is added later, so its bg/border/radius/pad win): a log, not an
  // entry. The mono face is the one fixed-width font compiled in and has no
  // scaled sizes, so it is the one unscaled font in the UI, worn by the log only.
  lv_obj_add_style(output, &styles().panel, 0);
  lv_obj_set_style_text_font(output, mono_font(), 0);
  lv_obj_set_size(output, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_border_width(output, 0, LV_STATE_FOCUSED | LV_PART_CURSOR);
  // a tap must not move the place the next line goes to
  lv_textarea_set_cursor_click_pos(output, false);
  lv_obj_add_event_cb(output, [](lv_event_t *e) {
    static_cast<ConsolePanel *>(lv_event_get_user_data(e))->handle_scroll();
  }, LV_EVENT_SCROLL, this);
  lv_obj_add_event_cb(output, [](lv_event_t *e) {
    static_cast<ConsolePanel *>(lv_event_get_user_data(e))->close_keyboard();
  }, LV_EVENT_CLICKED, this);
  // each line coloured by what it is (see colourize); the log's label reads the
  // #rrggbb ...# colour commands
  colours = Config::get_instance()->get<bool>("/ui/console_colors", true);
  lv_label_set_recolor(lv_textarea_get_label(output), colours);

  // A gcode entry line under the log, beside its tiles; the keyboard
  // slides over the log while the line has focus and sends on enter. The entry
  // row and its keyboard share a box that is content-sized while the keyboard
  // is away and most of the tab while it is up; the log takes the rest.
  lv_obj_set_size(lower_cont, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(lower_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_size(bottom_cont, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(bottom_cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bottom_cont, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  // the same height as the clear tile beside it, with the text centred in it:
  // a one-line textarea draws its text at the top, so on a taller line the
  // box has to give up the extra height as padding above and below
  const int line_h = scale_r(34);
  const lv_font_t *input_font = lv_obj_get_style_text_font(input, LV_PART_MAIN);
  const int text_pad = std::max(0, (line_h - lv_font_get_line_height(input_font)) / 2
                                   - lv_obj_get_style_border_width(input, LV_PART_MAIN));
  lv_obj_set_size(input, 0, line_h);
  lv_obj_set_style_pad_ver(input, text_pad, 0);
  lv_obj_set_flex_grow(input, 1);
  lv_textarea_set_one_line(input, true);
  lv_textarea_set_placeholder_text(input, "Send gcode...");
  lv_obj_set_hidden(kb, true);
  lv_obj_set_width(kb, LV_PCT(100));
  lv_obj_set_flex_grow(kb, 1);
  lv_keyboard_set_textarea(kb, input);
  for (lv_event_code_t c : {LV_EVENT_FOCUSED, LV_EVENT_DEFOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL}) {
    lv_obj_add_event_cb(input, &ConsolePanel::_handle_input, c, this);
  }
  // A finger on the keyboard's bottom row often lands a few pixels past it, on
  // the panel margin. Plain containers take click focus by default, which
  // defocused the entry and closed the keyboard without sending; the
  // scaffolding must not be a focus target. The log still is, so tapping it
  // dismisses the keyboard.
  for (lv_obj_t *o : {console_cont, top_cont, lower_cont, bottom_cont}) {
    lv_obj_set_click_focusable(o, false);
  }

  // square icon-only tiles the height of the entry line
  for (auto *tile : {&eggs_btn, &history_btn, &messages_btn, &delete_btn}) {
    tile->use_plain();
    tile->hide_label();
    lv_obj_set_size(tile->get_container(), scale_r(34), scale_r(34));
  }
  update_history_btn();
  EasterEggs::changed = [this] { lv_obj_set_hidden(eggs_btn.get_container(), EasterEggs::found().empty()); };
  EasterEggs::changed();

  lv_obj_set_size(console_cont, LV_PCT(100), LV_PCT(100));

  ws.set_gcode_sent_callback([this](const std::string &gcode) { append_gcode(gcode); });
  ws.register_method_callback("notify_gcode_response",
			      "ConsolePanel",
			      [this](json& d) { this->handle_macro_response(d); });
}

ConsolePanel::~ConsolePanel() {
  EasterEggs::changed = nullptr;
  ws.set_gcode_sent_callback({});
  lv_obj_delete(console_cont);
}

lv_obj_t *ConsolePanel::get_container() {
  return console_cont;
}

void ConsolePanel::set_gcode_input_enabled(bool enabled) {
  gcode_input_enabled = enabled;
  update_history_btn();
  if (enabled) {
    lv_obj_remove_state(input, LV_STATE_DISABLED);
    return;
  }

  lv_obj_add_state(input, LV_STATE_DISABLED);
  close_history();
  close_keyboard();
}

void ConsolePanel::close_keyboard() {
  lv_obj_set_hidden(kb, true);
  lv_obj_set_height(lower_cont, LV_SIZE_CONTENT);
  lv_obj_remove_state(input, LV_STATE_FOCUSED);
  // the indev only sends FOCUSED when a different object is pressed; forget
  // this one so the next tap on it focuses again
  lv_indev_reset(NULL, input);
}

// thanks Chad
void ConsolePanel::add_line(const std::string &line) {
  lv_obj_t *ta = output;
  // Always append a newline at the end
  std::string msg = line + "\n";
  if (reading) {
    // past the textarea, which would scroll to it
    lv_label_ins_text(lv_textarea_get_label(ta), LV_LABEL_POS_LAST, msg.c_str());
  } else {
    lv_textarea_add_text(ta, msg.c_str());
  }

  // Get the full text after appending
  const char * full = lv_textarea_get_text(ta);

  // Count lines
  int line_count = 0;
  const char *p = full;
  while (*p) {
    if(*p == '\n') {
      line_count++;
    }
    p++;
  }

  if (p != full && *(p-1) != '\n') {
    line_count++;
  }

  // Trim if too many lines, but not while someone reads the ones to go
  if (reading && line_count <= 200) {
    return;
  }
  if (line_count > 100) {
    int drop = line_count - 100;

    // Find pointer to first line we want to keep
    const char * keep = full;
    while(drop > 0 && *keep) {
        if(*keep == '\n') {
          drop--;
        }
        keep++;
    }

    size_t keep_len = strlen(keep);
    std::string trimmed_text(keep, keep_len);
    lv_textarea_set_text(ta, trimmed_text.c_str());
  }

  // Auto-scroll to bottom
  if (reading) {
    follow();
  } else {
    lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
  }
}

static std::string hex_colour(lv_color_t c) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02x%02x%02x", c.red, c.green, c.blue);
  return buf;
}

// errors, what was sent, the prompt protocol's own lines, echo output and
// warnings, in the theme's colours
std::string ConsolePanel::colourize(const std::string &text) const {
  return colourize_console(text, [](ConsoleLine kind) -> std::string {
    switch (kind) {
      case ConsoleLine::ERROR: return hex_colour(col(DANGER));
      case ConsoleLine::SENT: return hex_colour(theme_primary());
      case ConsoleLine::PROMPT: return hex_colour(col(TEXT_DIM));
      case ConsoleLine::ECHO: return hex_colour(col(SUCCESS));
      case ConsoleLine::WARNING: return hex_colour(col(WARNING));
      case ConsoleLine::INFO: return hex_colour(col(INFO));
      case ConsoleLine::SECONDARY: return hex_colour(theme_secondary());
      default: return "";
    }
  }, colours);
}

// "14:05:32", in UTC without a time zone, or "" when it is not wanted
static std::string time_now() {
  const auto *conf = Config::get_instance();
  if (!conf->get<bool>("/ui/console_times", true)) {
    return "";
  }
  const int offset = KUtils::clock_offset();
  const std::time_t local = std::time(nullptr) + (offset == KUtils::CLOCK_OFF ? 0 : offset * 60);
  std::tm at = {};
  gmtime_r(&local, &at);
  char text[16];
  std::strftime(text, sizeof(text), conf->get<bool>("/ui/clock_24h", true) ? "%H:%M:%S" : "%I:%M:%S %p", &at);
  return text;
}

void ConsolePanel::append_output(const std::string &text) {
  if (text.empty()) {
    return;
  }
  const std::string stamp = time_now();
  std::string line = colourize(text);
  if (colours) {
    lv_obj_update_layout(output);
    int columns = lv_obj_get_content_width(output) / lv_font_get_glyph_width(mono_font(), 'M', 0);
    if (!stamp.empty()) {
      columns -= static_cast<int>(stamp.size()) + 1;
    }
    line = wrap_console(line, std::max(20, columns));
  }
  add_line(stamp.empty() ? line : stamp_console(line, stamp, colours ? hex_colour(col(TEXT_DIM)) : ""));
}

void ConsolePanel::handle_macro_response(json &j) {
  if (get_log_level() <= LogLevel::TRACE) {
    LOG_TRACE("console macro response {}", j.dump());
  }

  if (j.contains("params")) {
    std::lock_guard<std::mutex> lock(lv_lock);
    for (auto &l : j["params"]) {
      std::string v = l.template get<std::string>();
      if (klipper_is_temp_report(v.c_str())) {
          // Ignore TEMPERATURE_WAIT spam
          continue;
      }
      append_output(v);
    }
  }
}

void ConsolePanel::append_gcode(const std::string &gcode) {
  // Klipper does not echo commands. Mark every line of a script as sent,
  // without changing the active panel or tab.
  std::string text;
  size_t start = 0;
  while (start < gcode.size()) {
    const size_t end = gcode.find('\n', start);
    if (!text.empty()) {
      text += '\n';
    }
    text += "> " + gcode.substr(start, end == std::string::npos ? end : end - start);
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  append_output(text);
}

void ConsolePanel::handle_input(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (!gcode_input_enabled) {
    lv_obj_set_hidden(kb, true);
    lv_obj_set_height(lower_cont, LV_SIZE_CONTENT);
    return;
  }
  if (code == LV_EVENT_FOCUSED) {
    open_keyboard();
    return;
  }
  if (code == LV_EVENT_READY) {
    const char *text = lv_textarea_get_text(input);
    if (text != NULL && text[0] != '\0') {
      send(text);
      lv_textarea_set_text(input, "");
    }
  }
  close_keyboard();
}

void ConsolePanel::open_keyboard() {
  // keys big enough for a finger: the lower box takes most of the tab
  lv_obj_set_height(lower_cont, LV_PCT(65));
  lv_obj_set_hidden(kb, false);
  follow();
}

void ConsolePanel::send(const std::string &gcode) {
  // a copy: gcode may be the one in the list
  const std::string line = gcode;
  sent.erase(std::remove(sent.begin(), sent.end(), line), sent.end());
  sent.insert(sent.begin(), line);
  if (sent.size() > HISTORY) {
    sent.pop_back();
  }
  update_history_btn();
  follow();
  const std::string answer = EasterEggs::answer(line);
  if (!answer.empty()) {
    append_output("> " + line);
    append_output(answer);
    return;
  }
  ws.gcode_script(line);
}

void ConsolePanel::update_history_btn() {
  if (gcode_input_enabled && !sent.empty()) {
    history_btn.enable();
  } else {
    history_btn.disable();
  }
}

// What was found, first what there is to see and then what only has an answer.
// Each is played by typing what it listens to.
void ConsolePanel::open_eggs() {
  close_keyboard();
  const Sheet sheet = open_sheet("Easter eggs");
  auto eggs = EasterEggs::found();
  std::stable_partition(eggs.begin(), eggs.end(), [](const EasterEggs::Egg *egg) { return egg->title != nullptr; });
  for (const EasterEggs::Egg *egg : eggs) {
    const std::string line = std::string("> ") + egg->said;
    auto *row = egg->title != nullptr ? create_setting_row(sheet.list, egg->title, line.c_str())
                                      : create_setting_row(sheet.list, line.c_str(), egg->answer);
    auto *again = create_text_btn(row, LV_SYMBOL_PLAY, [](lv_event_t *e) {
      const auto *egg = static_cast<const EasterEggs::Egg *>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)));
      close_sheet();
      static_cast<ConsolePanel *>(lv_event_get_user_data(e))->send(egg->said);
    }, this);
    lv_obj_set_user_data(again, const_cast<EasterEggs::Egg *>(egg));
    lv_obj_set_size(again, scale_r(56), scale_r(30));
    take_line(again);
  }
  settle_sheet(sheet);
}

// The last commands typed here: a tap puts one in the entry line to change it,
// Send runs it as it is.
void ConsolePanel::open_history() {
  close_keyboard();
  close_history();
  auto *box = create_popout(&history_sheet, [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      static_cast<ConsolePanel *>(lv_event_get_user_data(e))->close_history();
    }
  }, this);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  auto *title = lv_label_create(box);
  lv_label_set_text(title, "Last commands");
  lv_obj_set_style_text_font(title, scale_font(18), 0);
  lv_obj_set_style_pad_ver(title, gap(), 0);
  auto *close = create_text_btn(box, LV_SYMBOL_CLOSE, [](lv_event_t *e) {
    static_cast<ConsolePanel *>(lv_event_get_user_data(e))->close_history();
  }, this);
  lv_obj_set_floating(close, true);
  lv_obj_set_size(close, scale_r(44), scale_r(34));
  lv_obj_align(close, LV_ALIGN_TOP_RIGHT, 0, 0);
  auto *list = create_row(box);
  lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  // a second tap would be too easy a way to disturb a print
  const bool can_send = !PrintPanel::printer_busy();
  for (const auto &gcode : sent) {
    auto *row = create_row(list);
    lv_obj_set_size(row, LV_PCT(100), scale_r(36));
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    auto *command = create_text_btn(row, "", [](lv_event_t *e) {
      auto *self = static_cast<ConsolePanel *>(lv_event_get_user_data(e));
      const char *text = lv_label_get_text(lv_obj_get_child(lv_event_get_current_target_obj(e), 0));
      lv_textarea_set_text(self->input, text);
      self->close_history();
      lv_obj_add_state(self->input, LV_STATE_FOCUSED);
      self->open_keyboard();
    }, this);
    lv_obj_set_height(command, LV_PCT(100));
    lv_obj_set_flex_grow(command, 1);
    lv_obj_set_style_pad_hor(command, 2 * gap(), 0);
    auto *text = lv_obj_get_child(command, 0);
    lv_obj_set_width(text, LV_PCT(100));
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_DOTS);
    (lv_label_set_text)(text, gcode.c_str());
    if (!can_send) {
      continue;
    }
    auto *again = create_text_btn(row, "Send", [](lv_event_t *e) {
      auto *self = static_cast<ConsolePanel *>(lv_event_get_user_data(e));
      const size_t index = lv_obj_get_index(lv_obj_get_parent(lv_event_get_current_target_obj(e)));
      self->close_history();
      self->send(self->sent[index]);
    }, this);
    lv_obj_set_size(again, scale_w(80), LV_PCT(100));
    set_action_btn(again, true, theme_primary());
  }
  show_popout(history_sheet);
}

void ConsolePanel::close_history() {
  if (history_sheet != nullptr) {
    lv_obj_delete_async(history_sheet);
    history_sheet = nullptr;
  }
}

// Back to the newest line, and along with the ones that come.
void ConsolePanel::follow() {
  reading = false;
  if (newest_btn != nullptr) {
    lv_obj_set_hidden(newest_btn, true);
  }
  lv_textarea_set_cursor_pos(output, LV_TEXTAREA_CURSOR_LAST);
  lv_obj_scroll_to_y(output, LV_COORD_MAX, LV_ANIM_OFF);
}

void ConsolePanel::handle_scroll() {
  // only a finger decides: a new line scrolls the log as well
  lv_indev_t *indev = lv_indev_active();
  if (indev == nullptr || lv_indev_get_scroll_obj(indev) != output) {
    return;
  }
  const bool up = lv_obj_get_scroll_bottom(output) > touch_h();
  if (up == reading) {
    return;
  }
  reading = up;
  if (newest_btn == nullptr) {
    newest_btn = create_text_btn(top_cont, LV_SYMBOL_DOWN, [](lv_event_t *e) {
      static_cast<ConsolePanel *>(lv_event_get_user_data(e))->follow();
    }, this);
    lv_obj_set_click_focusable(newest_btn, false);
    lv_obj_set_size(newest_btn, touch_h(), touch_h());
    lv_obj_align(newest_btn, LV_ALIGN_BOTTOM_RIGHT, -gap(), -gap());
    set_action_btn(newest_btn, true, theme_primary());
  }
  if (reading) {
    lv_obj_set_hidden(newest_btn, false);
  } else {
    lv_obj_set_hidden(newest_btn, true);
  }
}

void ConsolePanel::handle_delete_btn(lv_event_t *e) {
  lv_textarea_set_text(output, "");
  follow();
}
