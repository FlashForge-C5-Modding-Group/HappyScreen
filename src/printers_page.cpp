#include "printers_page.h"
#include "icons.h"
#include "mmu_panel.h"  // create_popout
#include "self_update.h"
#include "simple_dialog.h"
#include "theme.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>

using namespace Theme;

static constexpr uint32_t USUAL_PORT = 7125;

bool PrintersPage::parse(const std::string &text, Config::Printer *printer) {
  std::string address = text;
  address.erase(std::remove_if(address.begin(), address.end(), [](unsigned char c) { return std::isspace(c); }),
                address.end());
  const size_t scheme = address.find("://");
  if (scheme != std::string::npos) {
    address.erase(0, scheme + 3);
  }
  address = address.substr(0, address.find('/'));
  uint32_t port = USUAL_PORT;
  const size_t colon = address.find(':');
  if (colon != std::string::npos) {
    const std::string digits = address.substr(colon + 1);
    if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos) {
      return false;
    }
    port = std::stoul(digits);
    if (port < 1 || port > 65535) {
      return false;
    }
    address.resize(colon);
    if (address.empty()) {
      return false;
    }
  }
  if (!std::all_of(address.begin(), address.end(), [](unsigned char c) { return std::isalnum(c) || c == '.' || c == '-'; })) {
    return false;
  }
  // only digits and dots: then it has to be four numbers
  if (!address.empty() && address.find_first_not_of("0123456789.") == std::string::npos) {
    int numbers = 0;
    size_t start = 0;
    while (start <= address.size()) {
      const size_t dot = std::min(address.find('.', start), address.size());
      if (dot == start || dot - start > 3 || std::stoi(address.substr(start, dot - start)) > 255) {
        return false;
      }
      numbers++;
      start = dot + 1;
    }
    if (numbers != 4) {
      return false;
    }
  }
  *printer = {address, port};
  return true;
}

std::string PrintersPage::text(const Config::Printer &printer) {
  return printer.host.empty() || printer.port == USUAL_PORT ? printer.host
                                                            : fmt::format("{}:{}", printer.host, printer.port);
}

PrintersPage::~PrintersPage() {
  close();
}

void PrintersPage::open() {
  close();
  page = create_screen(NULL);
  header = std::make_unique<ButtonContainer>(page, Icons::BACK, "", [](lv_event_t *e) {
    // the header is what was tapped: let its event finish first
    lv_async_call([](void *p) { static_cast<PrintersPage *>(p)->close(); }, lv_event_get_user_data(e));
  }, this);
  header->use_header("Printers");
  body = create_row(page);
  style_subpage(page, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  manage_scroll(body);
  build();
}

void PrintersPage::close() {
  close_editor();
  if (page != nullptr) {
    header.reset();
    lv_obj_delete(page);
    page = nullptr;
  }
}

void PrintersPage::build() {
  lv_obj_clean(body);
  const auto *conf = Config::get_instance();
  const int in_use = conf->printer_in_use();
  for (const int number : conf->printers()) {
    const Config::Printer printer = conf->printer(number);
    auto *card = lv_obj_create(body);
    lv_obj_add_style(card, &styles().row_card, 0);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_size(card, LV_PCT(100), scale_r(64));
    lv_obj_set_style_pad_hor(card, 2 * gap(), 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto *words = create_row(card);
    lv_obj_set_size(words, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(words, 1);
    lv_obj_set_flex_flow(words, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(words, 0, 0);
    auto *name = lv_label_create(words);
    lv_label_set_text(name, fmt::format("Printer {}", number).c_str());
    lv_obj_add_style(name, &styles().dim_label, 0);
    auto *address = lv_label_create(words);
    (lv_label_set_text)(address, printer.host.empty() ? I18n::tr("Not set") : text(printer).c_str());
    lv_obj_set_width(address, LV_PCT(100));
    lv_obj_set_style_text_font(address, scale_font(16), 0);
    fit_text(address);

    const auto button = [&](const char *label, lv_event_cb_t cb) {
      auto *b = create_text_btn(card, label, cb, this);
      lv_obj_set_size(b, scale_w(76), scale_r(38));
      lv_obj_set_user_data(b, reinterpret_cast<void *>(static_cast<intptr_t>(number)));
      return b;
    };
    button("Edit", [](lv_event_t *e) {
      static_cast<PrintersPage *>(lv_event_get_user_data(e))->edit(
          static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)))));
    });
    auto *choose = button(number == in_use ? "In use" : "Use", [](lv_event_t *e) {
      use(static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_current_target_obj(e)))));
    });
    set_action_btn(choose, number != in_use && !printer.host.empty(), theme_primary());
  }
  auto *add = create_text_btn(body, "Add printer", [](lv_event_t *e) {
    static_cast<PrintersPage *>(lv_event_get_user_data(e))->edit(Config::get_instance()->free_printer());
  }, this);
  lv_obj_set_size(add, LV_PCT(100), scale_r(38));
  auto *note = lv_label_create(body);
  lv_label_set_text(note, "Switching restarts the screen. The printers carry on with what they are doing.");
  lv_obj_set_width(note, LV_PCT(100));
  lv_obj_add_style(note, &styles().dim_label, 0);
  refresh_scroll(body);
}

void PrintersPage::use(int number) {
  if (Config::get_instance()->use_printer(number)) {
    SelfUpdate().restart();
  }
  create_simple_dialog(lv_layer_top(), "Unable to Save Setting", "The config file could not be updated.", true, true);
}

// The address over a keypad with what an IP address is made of; abc is for a name.
void PrintersPage::edit(int number) {
  close_editor();
  editing = number;
  auto *box = create_popout(&editor, [](lv_event_t *e) {
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) {
      static_cast<PrintersPage *>(lv_event_get_user_data(e))->close_editor();
    }
  }, this);
  lv_obj_set_height(box, std::min(popout_max_h(), scale_r(262)));
  lv_obj_set_scrollable(box, false);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  auto *title = lv_label_create(box);
  lv_label_set_text(title, fmt::format("Printer {}", number).c_str());
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  input = lv_textarea_create(box);
  lv_textarea_set_one_line(input, true);
  lv_textarea_set_max_length(input, 64);
  lv_obj_set_width(input, LV_PCT(100));
  lv_textarea_set_placeholder_text(input, "192.168.1.50");
  const std::string address = text(Config::get_instance()->printer(number));
  lv_textarea_set_text(input, address.c_str());
  hint = lv_label_create(box);
  // the first is always there to go back to
  lv_label_set_text(hint, number == 1 || address.empty() ? "The printer's IP address or name"
                                                         : "Leave it empty to remove this printer");
  lv_obj_set_width(hint, LV_PCT(100));
  lv_obj_add_style(hint, &styles().dim_label, 0);
  auto *keys = lv_keyboard_create(box);
  lv_obj_set_width(keys, LV_PCT(100));
  lv_obj_set_flex_grow(keys, 1);
  static const char *map[] = {"1", "2", "3", LV_SYMBOL_BACKSPACE, "\n", "4", "5", "6", ":", "\n",
                              "7", "8", "9", "abc", "\n", LV_SYMBOL_CLOSE, "0", ".", LV_SYMBOL_OK, NULL};
  static constexpr auto KEY = LV_BUTTONMATRIX_CTRL_WIDTH_1;
  static const lv_buttonmatrix_ctrl_t ctrl[] = {
    KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY, KEY};
  lv_keyboard_set_map(keys, LV_KEYBOARD_MODE_USER_1, map, ctrl);
  lv_keyboard_set_mode(keys, LV_KEYBOARD_MODE_USER_1);
  lv_keyboard_set_textarea(keys, input);
  lv_obj_add_event_cb(input, [](lv_event_t *e) {
    // the keyboard is still in its own event
    lv_async_call([](void *p) { static_cast<PrintersPage *>(p)->save(); }, lv_event_get_user_data(e));
  }, LV_EVENT_READY, this);
  lv_obj_add_event_cb(input, [](lv_event_t *e) {
    lv_async_call([](void *p) { static_cast<PrintersPage *>(p)->close_editor(); }, lv_event_get_user_data(e));
  }, LV_EVENT_CANCEL, this);
  show_popout(editor);
}

void PrintersPage::close_editor() {
  if (editor != nullptr) {
    lv_obj_delete_async(editor);
    editor = nullptr;
    input = nullptr;
    hint = nullptr;
  }
}

void PrintersPage::save() {
  if (editor == nullptr) {
    return;
  }
  Config::Printer printer;
  auto *conf = Config::get_instance();
  // nothing removes one that was there, but not the first
  if (!parse(lv_textarea_get_text(input), &printer) ||
      (printer.host.empty() && (editing == 1 || conf->printer(editing).host.empty()))) {
    lv_label_set_text(hint, "That is not an address. It looks like 192.168.1.50");
    lv_obj_set_style_text_color(hint, col(DANGER), 0);
    return;
  }
  const int before = conf->printer_in_use();
  const std::string old = text(conf->printer(before));
  if (!conf->set_printer(editing, printer)) {
    create_simple_dialog(lv_layer_top(), "Unable to Save Setting", "The config file could not be updated.", true, true);
    return;
  }
  close_editor();
  if (text(conf->printer(conf->printer_in_use())) != old) {
    SelfUpdate().restart();  // it was the one on the screen
  }
  if (page != nullptr) {
    build();
  }
}
