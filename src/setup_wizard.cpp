#include "setup_wizard.h"

#include "app_name.h"
#include "config.h"
#include "i18n.h"
#include "self_update.h"
#include "setting_panel.h"  // create_setting_row, take_line
#include "simple_dialog.h"
#include "theme.h"

#include <fmt/core.h>

#include <algorithm>
#include <cstdlib>

using namespace Theme;

static constexpr const char *STEP_ENV = "HAPPYSCREEN_SETUP_STEP";  // where a restart comes back to

#ifdef COSMOS
static constexpr int FIRST = 1;  // English only
#else
static constexpr int FIRST = 0;
#endif

SetupWizard::~SetupWizard() {
  closed = nullptr;
  close();
}

void SetupWizard::open() {
  if (!FirstConfig::pending() || page != nullptr) {
    return;
  }
  page = create_screen(NULL);
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(page, 2 * gap(), 0);
  lv_obj_set_style_pad_row(page, 2 * gap(), 0);

  auto *head = create_row(page);
  lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  auto *words = create_row(head);
  lv_obj_set_size(words, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(words, 1);
  lv_obj_set_flex_flow(words, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(words, 0, 0);
  title = lv_label_create(words);
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(18), 0);
  fit_text(title);
  about = lv_label_create(words);
  lv_obj_set_width(about, LV_PCT(100));
  lv_obj_add_style(about, &styles().dim_label, 0);
  count = lv_label_create(head);
  lv_obj_add_style(count, &styles().dim_label, 0);

  body = create_row(page);
  lv_obj_set_size(body, LV_PCT(100), 0);
  lv_obj_set_flex_grow(body, 1);
  manage_scroll(body);

  auto *foot = create_row(page);
  lv_obj_set_size(foot, LV_PCT(100), scale_r(40));
  lv_obj_set_flex_flow(foot, LV_FLEX_FLOW_ROW);
  const auto add = [this, foot](const char *text, lv_event_cb_t cb) {
    auto *button = create_text_btn(foot, text, cb, this);
    lv_obj_set_size(button, 0, LV_PCT(100));
    lv_obj_set_flex_grow(button, 1);
    return button;
  };
  back_btn = add("Back", [](lv_event_t *e) { static_cast<SetupWizard *>(lv_event_get_user_data(e))->back(); });
  skip_btn = add("Skip", [](lv_event_t *e) { static_cast<SetupWizard *>(lv_event_get_user_data(e))->skip(); });
  next_btn = add("Next", [](lv_event_t *e) { static_cast<SetupWizard *>(lv_event_get_user_data(e))->next(); });

  const char *before = std::getenv(STEP_ENV);
  show(std::clamp(before == nullptr ? FIRST : std::atoi(before), FIRST, static_cast<int>(PRINTER)));
}

void SetupWizard::close() {
  if (page != nullptr) {
    lv_obj_add_flag(page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_del_async(page);  // one of its own buttons may be closing it
    page = nullptr;
    state_label = nullptr;
    if (closed) {
      closed();
    }
  }
}

void SetupWizard::show(int which) {
  step = which;
  setenv(STEP_ENV, std::to_string(step).c_str(), 1);
  static const std::pair<const char *, const char *> WORDS[] = {
    {"Welcome", "Choose your language"},
    {"Your printer", "Where Moonraker runs. 127.0.0.1 is this device itself."},
    {"Nozzles and bed", "Found on your printer. Turn off what you do not want to see."},
    {"Fans and lights", "Found on your printer. Turn off what you do not want to see."},
    {"Filament changer", "Found on your printer, and set up by itself."},
    {"All set", "The language and the address can be changed later in Settings."}};
  lv_label_set_text(title, WORDS[step].first);
  lv_label_set_text(about, WORDS[step].second);
  show_count();
  state_label = nullptr;
  lv_obj_clean(body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  switch (step) {
    case LANGUAGE:
      add_languages();
      break;
    case PRINTER:
      add_printer();
      break;
    case HEATERS:
    case FANS:
      add_parts(step == HEATERS);
      break;
    case CHANGER:
      add_changer();
      break;
    default: {
      auto *tick = lv_label_create(body);
      (lv_label_set_text)(tick, LV_SYMBOL_OK);
      lv_obj_set_style_text_font(tick, scale_font(24), 0);
      lv_obj_set_style_text_color(tick, col(SUCCESS), 0);
      auto *names = lv_label_create(body);
      std::string text;
      for (const auto &part : parts) {
        if (part.on) {
          text += (text.empty() ? "" : ", ") + std::string(I18n::tr(part.name.c_str()));
        }
      }
      if (!changer.empty()) {
        text += (text.empty() ? "" : ", ") + changer;
      }
      (lv_label_set_text)(names, text.c_str());
      lv_obj_set_width(names, LV_PCT(100));
      lv_obj_set_style_text_align(names, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
  }
  lv_label_set_text(lv_obj_get_child(next_btn, 0), step == FINISH ? "Start" : "Next");
  (step == FINISH ? lv_obj_add_flag : lv_obj_clear_flag)(skip_btn, LV_OBJ_FLAG_HIDDEN);
  set_action_btn(back_btn, step > FIRST, col(RAISED));
  set_action_btn(next_btn, step != PRINTER || ready, theme_primary());
  refresh_scroll(body);
  lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF);
}

void SetupWizard::show_count() {
  const int left_out = changer.empty() ? 1 : 0;
  (lv_label_set_text)(count, fmt::format("{} / {}", step - FIRST + 1 - (step == FINISH ? left_out : 0),
                                         STEPS - FIRST - left_out).c_str());
}

void SetupWizard::add_languages() {
#ifndef COSMOS
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW_WRAP);
  for (const auto &language : I18n::available(I18n::default_dir())) {
    auto *button = create_text_btn(body, "", [](lv_event_t *e) {
      auto *self = static_cast<SetupWizard *>(lv_event_get_user_data(e));
      const auto all = I18n::available(I18n::default_dir());
      const uint32_t i = lv_obj_get_index(lv_event_get_current_target(e));
      if (i >= all.size() || !Config::get_instance()->set_language(all[i].code)) {
        create_simple_dialog(lv_layer_top(), "Unable to Save Setting", "The config file could not be updated.", true, true);
      } else if (all[i].code != I18n::current()) {
        SelfUpdate().restart();  // text on the screen is not translated again
      } else {
        self->next();
      }
    }, this);
    (lv_label_set_text)(lv_obj_get_child(button, 0), language.name.c_str());
    const int share = tall() ? 48 : 32;
    lv_obj_set_size(button, LV_PCT(share), scale_r(38));
    if (language.code == I18n::current()) {
      paint(button, theme_primary());
      lv_obj_set_style_text_color(button, col(ON_PRIMARY), 0);
    }
  }
#endif
}

void SetupWizard::add_printer() {
  auto *conf = Config::get_instance();
  [[maybe_unused]] auto *row = create_setting_row(body, "Address", PrintersPage::text(conf->printer(conf->printer_in_use())).c_str());
#ifndef __ANDROID__  // chosen in the app's list
  auto *change = create_text_btn(row, "Change", [](lv_event_t *e) {
    static_cast<SetupWizard *>(lv_event_get_user_data(e))->printers.edit(Config::get_instance()->printer_in_use());
  }, this);
  lv_obj_set_size(change, scale_w(90), scale_r(34));
  take_line(change);
#endif
  state_label = lv_label_create(create_setting_row(body, "Connection", nullptr));
  lv_obj_set_width(state_label, LV_PCT(60));
  lv_obj_set_style_text_align(state_label, LV_TEXT_ALIGN_RIGHT, 0);
  show_status();
}

void SetupWizard::show_status() {
  if (state_label == nullptr) {
    return;
  }
  lv_label_set_text(state_label, ready ? "Connected" : state.c_str());
  lv_obj_set_style_text_color(state_label, col(ready ? SUCCESS : state_bad ? DANGER : TEXT_DIM), 0);
  set_action_btn(next_btn, ready, theme_primary());
}

void SetupWizard::add_parts(bool heaters) {
  bool any = false;
  for (size_t i = 0; i < parts.size(); i++) {
    if ((parts[i].kind == FirstConfig::Kind::HEATER) != heaters) {
      continue;
    }
    any = true;
    auto *control = lv_switch_create(create_setting_row(body, parts[i].name.c_str(), parts[i].id.c_str()));
    lv_obj_set_size(control, scale_r(44), scale_r(24));
    take_line(control);
    if (parts[i].on) {
      lv_obj_add_state(control, LV_STATE_CHECKED);
    }
    lv_obj_set_user_data(control, reinterpret_cast<void *>(i));
    lv_obj_add_event_cb(control, [](lv_event_t *e) {
      auto *self = static_cast<SetupWizard *>(lv_event_get_user_data(e));
      auto *target = lv_event_get_target(e);
      self->parts[reinterpret_cast<size_t>(lv_obj_get_user_data(target))].on = lv_obj_has_state(target, LV_STATE_CHECKED);
    }, LV_EVENT_VALUE_CHANGED, this);
  }
  if (!any) {
    lv_label_set_text(lv_label_create(body), "None found");
  }
}

void SetupWizard::add_changer() {
  auto *row = create_setting_row(body, changer.c_str(), "Its spools are on the Filament page.");
  auto *tick = lv_label_create(row);
  (lv_label_set_text)(tick, LV_SYMBOL_OK);
  lv_obj_set_style_text_color(tick, col(SUCCESS), 0);
}

void SetupWizard::status(const std::string &text, bool error) {
  state = text;
  state_bad = error;
  ready = false;
  show_status();
}

void SetupWizard::found(const std::vector<std::string> &klipper_objects) {
  objects = klipper_objects;
  const auto before = std::move(parts);
  parts = FirstConfig::parts(objects);
  changer = FirstConfig::changer(objects);
  for (auto &part : parts) {  // Klipper can restart halfway
    const auto same = std::find_if(before.begin(), before.end(), [&part](const auto &p) { return p.id == part.id; });
    part.on = same == before.end() || same->on;
  }
  ready = true;
  if (page == nullptr) {
    open();  // it was put off until there is a printer
  } else if (step == HEATERS || step == FANS || step == CHANGER) {
    show(step == CHANGER && changer.empty() ? FANS : step);
  } else {
    show_count();
    show_status();
  }
}

void SetupWizard::next() {
  if (step == PRINTER && !ready) {
    return;
  }
  if (step == FINISH) {
    finish();
  } else {
    show(step == FANS && changer.empty() ? FINISH : step + 1);
  }
}

void SetupWizard::back() {
  if (step > FIRST) {
    show(step == FINISH && changer.empty() ? FANS : step - 1);
  }
}

void SetupWizard::skip() {
  if (ready) {
    finish();
  } else {
    close();
  }
}

void SetupWizard::finish() {
  if (!FirstConfig::finish(parts, objects)) {
    create_simple_dialog(lv_layer_top(), "Unable to Save Setting", "The config file could not be updated.", true, true);
    return;
  }
  unsetenv(STEP_ENV);
  SelfUpdate().restart();  // with all of it
}
