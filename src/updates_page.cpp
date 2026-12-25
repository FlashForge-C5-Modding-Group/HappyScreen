#include "updates_page.h"

#ifndef COSMOS

#include "logger.h"
#include "mmu_panel.h"  // create_popout
#include "print_panel.h"
#include "simple_dialog.h"
#include "theme.h"

#include <algorithm>
#include <sys/sysinfo.h>

using namespace Theme;

static std::string text_at(const json &j, const char *key) {
  const auto found = j.find(key);
  return found != j.end() && found->is_string() ? found->get<std::string>() : "";
}

static int count_at(const json &j, const char *key) {
  const auto found = j.find(key);
  return found != j.end() && found->is_number_integer() ? found->get<int>() : 0;
}

static bool flag_at(const json &j, const char *key, bool missing) {
  const auto found = j.find(key);
  return found != j.end() && found->is_boolean() ? found->get<bool>() : missing;
}

static std::string error_text(const json &j) {
  const auto message = j.value("/error/message"_json_pointer, json());
  return message.is_string() ? message.get<std::string>() : I18n::tr("Update failed");
}

static std::string title_of(const std::string &name) {
  static const std::pair<const char *, const char *> TITLES[] = {
    {"opencreator", "OpenCreator"}, {"happyscreen", "HappyScreen"}, {"grumpyscreen", "GrumpyScreen"},
    {"helixscreen", "HelixScreen"}, {"klipper", "Klipper"}, {"moonraker", "Moonraker"}, {"fluidd", "Fluidd"},
    {"mainsail", "Mainsail"}, {"timelapse", "Timelapse"}};
  for (const auto &t : TITLES) {
    if (name == t.first) {
      return t.second;
    }
  }
  if (name == "system") {
    return I18n::tr("System packages");
  }
  return name.rfind("oc-plugin-", 0) == 0 ? name.substr(10) : name;
}

static bool has_small_memory() {
  struct sysinfo info {};
  return sysinfo(&info) == 0 && static_cast<uint64_t>(info.totalram) * info.mem_unit < (384ull << 20);
}

std::string UpdatesPage::changes_of(const json &info) {
  static constexpr int MOST = 30;  // Moonraker names no more commits either
  const bool git = text_at(info, "configured_type") == "git_repo";
  const auto list = info.find(git ? "commits_behind" : "package_list");
  if (list == info.end() || !list->is_array()) {
    return "";
  }
  std::string text;
  int shown = 0;
  for (const json &item : *list) {
    const std::string line = item.is_object() ? text_at(item, "subject") : item.is_string() ? item.get<std::string>() : "";
    if (!line.empty() && shown < MOST) {
      text += (text.empty() ? "• " : "\n• ") + line;
      shown++;
    }
  }
  const int all = count_at(info, git ? "commits_behind_count" : "package_count");
  if (shown > 0 && all > shown) {
    text += "\n" + fmt::format(I18n::tr("and {} more"), all - shown);
  }
  return text;
}

UpdatesPage::UpdatesPage(KWebSocketClient &c, std::mutex &l, lv_obj_t *p)
  : small_memory(has_small_memory())
  , ws(c)
  , lv_lock(l)
  , page(p)
{
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  manage_scroll(page);
}

void UpdatesPage::open() {
  if (is_open) {
    return;
  }
  is_open = true;
  if (!listening) {
    listening = true;
    ws.register_method_callback("notify_update_response", "UpdatesPage", [this](json &j) { handle_progress(j); });
  }
  show_message("Loading...");
  request_status();
}

void UpdatesPage::close() {
  if (!is_open) {
    return;
  }
  is_open = false;
  close_changes();
  lv_obj_clean(page);
  summary = nullptr;
  progress = nullptr;
  error.clear();
  std::vector<Entry>().swap(entries);
  std::vector<std::string>().swap(to_check);
}

void UpdatesPage::reconnected() {
  std::lock_guard<std::mutex> lock(lv_lock);
  updating.clear();  // its answer went with the old connection
  to_check.clear();
  if (is_open) {
    request_status();
  }
}

void UpdatesPage::show_message(const std::string &text) {
  lv_obj_clean(page);
  summary = nullptr;
  progress = nullptr;
  lv_obj_t *label = lv_label_create(page);
  lv_label_set_text(label, text.c_str());
  lv_obj_add_style(label, &styles().dim_label, 0);
  lv_obj_set_width(label, LV_PCT(100));
}

// Only what Moonraker already knows, which it looks up by itself once a day.
void UpdatesPage::request_status() {
  ws.send_jsonrpc("machine.update.status", {{"refresh", false}}, [this](json &j) {
    std::lock_guard<std::mutex> lock(lv_lock);
    handle_status(j);
  });
}

void UpdatesPage::handle_status(json &j) {
  if (!is_open) {
    return;
  }
  const auto list = j.value("/result/version_info"_json_pointer, json());
  if (!list.is_object()) {
    show_message(j.contains("error") ? error_text(j) : I18n::tr("Moonraker has no update manager."));
    return;
  }
  entries.clear();
  for (auto it = list.begin(); it != list.end(); ++it) {
    const json &info = it.value();
    if (!info.is_object()) {
      continue;
    }
    Entry e{it.key(), "", "", false, false};
    const std::string version = text_at(info, "version");
    const std::string remote = text_at(info, "remote_version");
    const int packages = count_at(info, "package_count");
    if (!flag_at(info, "is_valid", true) || flag_at(info, "is_dirty", false)) {
      e.broken = true;
      e.detail = I18n::tr("Changed on the printer, cannot be updated here");
    } else if (text_at(info, "configured_type") == "git_repo" ? count_at(info, "commits_behind_count") > 0
                                                              : !remote.empty() && remote != "?" && remote != version) {
      e.available = true;
      e.detail = version + "  " LV_SYMBOL_RIGHT "  " + remote;
    } else if (packages > 0) {
      e.available = true;
      e.detail = std::to_string(packages);
    } else {
      e.detail = version;
    }
    if (e.available) {
      e.changes = changes_of(info);
    }
    entries.push_back(std::move(e));
  }
  // what there is to do first, and OpenCreator before the rest
  std::stable_sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
    const auto rank = [](const Entry &e) {
      return (e.available ? 0 : 2) + (e.name == "opencreator" || e.name == "happyscreen" ? 0 : 1);
    };
    return rank(a) < rank(b);
  });
  render();
}

void UpdatesPage::render() {
  lv_obj_clean(page);
  progress = nullptr;
  const bool printing = PrintPanel::printer_busy();
  const bool idle = updating.empty() && to_check.empty() && !printing;
  const auto add_row = [this] {
    lv_obj_t *row = lv_obj_create(page);
    lv_obj_add_style(row, &styles().row_card, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, touch_h(), 0);
    lv_obj_set_style_pad_hor(row, 2 * gap(), 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
  };
  const auto add_button = [this](lv_obj_t *row, const char *text, bool enabled, lv_color_t colour, lv_event_cb_t cb) {
    lv_obj_t *button = create_text_btn(row, text, cb, this);
    lv_obj_set_size(button, scale_w(90), scale_r(34));
    set_action_btn(button, enabled, colour);
    return button;
  };

  lv_obj_t *top = add_row();
  summary = lv_label_create(top);
  lv_obj_set_flex_grow(summary, 1);
  const long waiting = std::count_if(entries.begin(), entries.end(), [](const Entry &e) { return e.available; });
  const std::string text = !error.empty() ? error
                           : printing     ? I18n::tr("Updates have to wait until the print is done")
                           : waiting == 0 ? I18n::tr("Everything is up to date")
                           : fmt::format(I18n::tr("Updates available: {}"), waiting);
  (lv_label_set_text)(summary, text.c_str());
  if (!error.empty()) {
    lv_obj_set_style_text_color(summary, col(DANGER), 0);
  }
  add_button(top, "Check", idle, col(RAISED), [](lv_event_t *e) {
    auto *self = static_cast<UpdatesPage *>(lv_event_get_user_data(e));
    self->to_check.clear();
    for (const Entry &entry : self->entries) {
      self->to_check.push_back(entry.name);
    }
    self->error.clear();
    set_action_btn(lv_event_get_current_target(e), false, col(RAISED));
    self->check_next();
  });

  for (size_t i = 0; i < entries.size(); i++) {
    const Entry &entry = entries[i];
    const bool now = entry.name == updating;
    lv_obj_t *row = add_row();
    lv_obj_t *words = create_row(row);
    lv_obj_clear_flag(words, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(words, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(words, 1);
    lv_obj_set_flex_flow(words, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(words, 0, 0);
    lv_obj_t *head = create_row(words);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(head, 2 * gap(), 0);
    lv_obj_t *title = lv_label_create(head);
    (lv_label_set_text)(title, title_of(entry.name).c_str());
    if (!entry.changes.empty()) {
      lv_obj_t *more = lv_label_create(head);
      (lv_label_set_text)(more, (std::string(I18n::tr("What's new")) + " " LV_SYMBOL_RIGHT).c_str());
      lv_obj_set_style_text_color(more, theme_primary(), 0);
      lv_obj_set_flex_grow(more, 1);
      fit_text(more);
      lv_obj_add_style(row, &styles().card_pressed, LV_STATE_PRESSED);
      lv_obj_set_user_data(row, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
      lv_obj_add_event_cb(row, [](lv_event_t *e) {
        static_cast<UpdatesPage *>(lv_event_get_user_data(e))->show_changes(
            reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e))));
      }, LV_EVENT_CLICKED, this);
    }
    lv_obj_t *detail = lv_label_create(words);
    lv_obj_add_style(detail, &styles().dim_label, 0);
    lv_obj_set_width(detail, LV_PCT(100));
    lv_label_set_long_mode(detail, LV_LABEL_LONG_DOT);
    lv_obj_set_height(detail, lv_font_get_line_height(lv_obj_get_style_text_font(detail, 0)));
    (lv_label_set_text)(detail, now ? I18n::tr("Updating...") : entry.detail.c_str());
    if (now) {
      progress = detail;
      lv_obj_set_style_text_color(detail, theme_primary(), 0);
    } else if (entry.broken) {
      lv_obj_set_style_text_color(detail, col(WARNING), 0);
    }
    if (entry.available && !now) {
      lv_obj_t *button = add_button(row, "Update", idle, theme_primary(), [](lv_event_t *e) {
        auto *self = static_cast<UpdatesPage *>(lv_event_get_user_data(e));
        self->ask(self->entries[reinterpret_cast<uintptr_t>(lv_obj_get_user_data(lv_event_get_current_target(e)))].name);
      });
      lv_obj_set_user_data(button, reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
    }
  }
  refresh_scroll(page);
}

void UpdatesPage::show_changes(size_t index) {
  const Entry &entry = entries[index];
  chosen = entry.name;
  lv_obj_t *box = create_popout(&sheet, [](lv_event_t *e) {
    static_cast<UpdatesPage *>(lv_event_get_user_data(e))->close_changes();
  }, this);
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  lv_obj_t *title = lv_label_create(box);
  (lv_label_set_text)(title, (title_of(chosen) + "  " + entry.detail).c_str());
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  fit_text(title);

  lv_obj_t *list = create_row(box);
  lv_obj_set_size(list, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_max_height(list, popout_max_h() - 2 * touch_h() - 6 * gap(), 0);
  lv_obj_t *changes = lv_label_create(list);
  lv_obj_set_width(changes, LV_PCT(100));
  lv_obj_set_style_text_line_space(changes, gap() / 2, 0);
  (lv_label_set_text)(changes, entry.changes.c_str());

  lv_obj_t *buttons = create_row(box);
  lv_obj_set_size(buttons, LV_PCT(100), touch_h());
  lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
  lv_obj_t *back = create_text_btn(buttons, "Close", [](lv_event_t *e) {
    static_cast<UpdatesPage *>(lv_event_get_user_data(e))->close_changes();
  }, this);
  lv_obj_t *go = create_text_btn(buttons, "Update", [](lv_event_t *e) {
    auto *self = static_cast<UpdatesPage *>(lv_event_get_user_data(e));
    self->close_changes();
    self->ask(self->chosen);
  }, this);
  for (lv_obj_t *button : {back, go}) {
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
  }
  set_action_btn(go, updating.empty() && to_check.empty() && !PrintPanel::printer_busy(), theme_primary());
  show_popout(sheet);
  manage_scroll(list);
}

void UpdatesPage::close_changes() {
  if (sheet != nullptr) {
    lv_obj_del_async(sheet);
    sheet = nullptr;
  }
}

// One at a time, so that neither Moonraker nor the network has it all at once.
void UpdatesPage::check_next() {
  if (to_check.empty()) {
    request_status();
    return;
  }
  const std::string name = to_check.back();
  if (summary != nullptr) {
    (lv_label_set_text)(summary, fmt::format(I18n::tr("Checking {}..."), title_of(name)).c_str());
    lv_obj_set_style_text_color(summary, col(TEXT), 0);
  }
  ws.send_jsonrpc("machine.update.refresh", {{"name", name}}, [this](json &j) {
    std::lock_guard<std::mutex> lock(lv_lock);
    if (!is_open || to_check.empty()) {
      return;  // left, or connected anew
    }
    to_check.pop_back();
    if (j.contains("error")) {
      error = error_text(j);  // printing, or no internet: the others would say the same
      to_check.clear();
    }
    check_next();
  });
}

void UpdatesPage::ask(const std::string &name) {
  chosen = name;
  static const char *buttons[] = {"Back", "Update", ""};
  SimpleDialogOptions options;
  options.buttons = buttons;
  options.user_data = this;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *user_data) {
    if (button == 1) {
      static_cast<UpdatesPage *>(user_data)->update();
    }
  };
  const bool risky = small_memory && chosen == "klipper";
  options.error = risky;
  options.highlighted_button_idx = risky ? 1 : -1;
  create_configurable_dialog(lv_layer_top(), fmt::format(I18n::tr("Update {}?"), title_of(chosen)).c_str(),
                             I18n::tr(risky ? "This printer has little memory and may freeze for minutes. Turn the heaters off first, and keep it on until it is done."
                                            : "Keep the printer on until it is done."), options);
}

void UpdatesPage::update() {
  if (!updating.empty()) {
    return;
  }
  updating = chosen;
  error.clear();
  if (is_open) {
    render();
  }
  ws.send_jsonrpc("machine.update.client", {{"name", updating}}, [this](json &j) {
    std::lock_guard<std::mutex> lock(lv_lock);
    updating.clear();
    if (is_open) {
      error = j.contains("error") ? error_text(j) : "";
      request_status();
    }
  });
}

// what it is doing, a line at a time
void UpdatesPage::handle_progress(json &j) {
  const auto message = j.value("/params/0/message"_json_pointer, json());
  std::lock_guard<std::mutex> lock(lv_lock);
  if (progress == nullptr || !message.is_string()) {
    return;
  }
  std::string text = message.get<std::string>();
  while (!text.empty() && text.back() == '\n') {
    text.pop_back();
  }
  const size_t line = text.rfind('\n');
  set_label_if_changed(progress, line == std::string::npos ? text.c_str() : text.c_str() + line + 1);
}

#endif
