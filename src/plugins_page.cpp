#ifdef HAPPY_PLUGINS
#include "plugins_page.h"
#include "setting_panel.h"  // create_setting_row
#include "simple_dialog.h"
#include "theme.h"

#include <fmt/format.h>

#include <memory>
#include <string>
#include <utility>

using namespace Theme;

PluginsPage::PluginsPage(Plugins &p, lv_obj_t *parent, std::function<void()> top)
  : plugins(p)
  , page(parent)
  , first(std::move(top))
  , timer(lv_timer_create([](lv_timer_t *t) { static_cast<PluginsPage *>(lv_timer_get_user_data(t))->build(); }, 5000, this))
{
  lv_timer_pause(timer);
  plugins.changed = [this] {
    if (shown) {
      build();
    }
  };
}

PluginsPage::~PluginsPage() {
  plugins.changed = nullptr;
  lv_timer_delete(timer);
  if (question != nullptr) {
    lv_obj_delete(question);
  }
}

static std::string question_text(const PluginUses &uses) {
  static constexpr struct {
    const char *kind, *text, *note;
  } KINDS[] = {
    {"gcode", "It sends G-code, which can heat and move the printer.", ""},
    {"moonraker", "It uses Moonraker, which can start prints, delete files and switch the printer off.", ""},
    {"python", "It runs a program of its own, which HappyScreen has not scanned. It can do anything on this printer.", " (Python)"},
    {"native", "It runs a program of its own, which HappyScreen has not scanned. It can do anything on this printer.", " (native)"},
  };
  constexpr size_t MOST_SHOWN = 6;
  std::string text, before;
  for (const auto &kind : KINDS) {
    const auto use = uses.find(kind.kind);
    if (use == uses.end()) {
      continue;
    }
    if (before != kind.text) {  // Python and native say the same
      text += std::string(I18n::tr(kind.text)) + "\n";
      before = kind.text;
    }
    std::string names;
    size_t shown = 0;
    for (const auto &name : use->second) {
      if (shown++ == MOST_SHOWN) {
        names += ", ...";
        break;
      }
      names += (names.empty() ? "" : ", ") + name + kind.note;
    }
    if (!names.empty()) {
      text += fmt::format(fmt::runtime(I18n::tr("In its code: {}")), names) + "\n";
    }
    text += "\n";
  }
  if (text.empty()) {
    return I18n::tr("It only has tiles and pages of its own: nothing risky was found in its code.");
  }
  return text + I18n::tr("Only turn it on if you trust where it comes from.");
}

void PluginsPage::ask(const Plugins::Info &plugin) {
  build();  // the switch is off until the answer
  static const char *buttons[] = {"Cancel", "Turn on", ""};
  struct Asked {
    PluginsPage *page;
    std::string id;
    PluginUses uses;  // as shown: only that is allowed
  };
  auto *asked = new Asked{this, plugin.id, plugin.uses};
  SimpleDialogOptions options;
  options.buttons = buttons;
  options.user_data = asked;
  options.result_cb = [](lv_obj_t *, uint32_t button, void *p) {
    const auto *answer = static_cast<Asked *>(p);
    if (button == 1) {
      answer->page->plugins.allow(answer->id, answer->uses);
    } else {
      answer->page->plugins.enable(answer->id, false);
    }
  };
  const std::string title = fmt::format(fmt::runtime(I18n::tr("Turn on {}?")), plugin.name.substr(0, 40));
  auto *box = create_configurable_dialog(lv_layer_top(), title.c_str(), question_text(plugin.uses).c_str(), options);
  lv_obj_set_style_text_align(simple_dialog_text(box), LV_TEXT_ALIGN_LEFT, 0);
  question = lv_obj_get_parent(box);
  lv_obj_add_event_cb(question, [](lv_event_t *e) {
    const std::unique_ptr<Asked> done(static_cast<Asked *>(lv_event_get_user_data(e)));
    done->page->question = nullptr;
  }, LV_EVENT_DELETE, asked);
}

void PluginsPage::show(bool on) {
  shown = on;
  if (on) {
    build();
    lv_timer_resume(timer);
  } else {
    lv_timer_pause(timer);
  }
}

void PluginsPage::build() {
  const int32_t scrolled = lv_obj_get_scroll_y(page);
  lv_obj_clean(page);
  first();
  for (const auto &plugin : plugins.list()) {
    std::string detail = plugin.description;
    if (!plugin.problem.empty()) {
      detail = plugin.problem;
    } else if (plugin.asks) {
      detail += (detail.empty() ? "" : "\n") + std::string(I18n::tr("Asks before it runs: turn it on to see what it uses"));
    } else if (plugin.runs) {
      detail += fmt::format("{}{:.1f}% CPU, {:.1f} MB", detail.empty() ? "" : "\n", plugin.processor,
                            static_cast<double>(plugin.memory_kb) / 1024);
    }
    const std::string name = plugin.name + (plugin.version.empty() ? "" : " " + plugin.version);
    auto *row = create_setting_row(page, name.c_str(), detail.empty() ? nullptr : detail.c_str());
    if (!plugin.problem.empty()) {
      lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_child(row, 0), 1), col(DANGER), 0);
    }
    auto *id = new std::string(plugin.id);  // for as long as the row is there
    lv_obj_add_event_cb(row, [](lv_event_t *e) { delete static_cast<std::string *>(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, id);
    lv_obj_set_user_data(row, id);
    if (plugin.has_page) {
      auto *open = create_text_btn(row, "Open", [](lv_event_t *e) {
        auto *self = static_cast<PluginsPage *>(lv_event_get_user_data(e));
        self->plugins.open(*static_cast<std::string *>(lv_obj_get_user_data(lv_obj_get_parent(lv_event_get_current_target_obj(e)))));
      }, this);
      lv_obj_set_size(open, scale_w(66), scale_r(34));
    }
    auto *on = lv_switch_create(row);
    lv_obj_set_size(on, scale_r(44), scale_r(24));
    if (plugin.enabled && !plugin.asks) {
      lv_obj_add_state(on, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(on, [](lv_event_t *e) {
      auto *self = static_cast<PluginsPage *>(lv_event_get_user_data(e));
      const auto *control = lv_event_get_current_target_obj(e);
      struct Change {
        PluginsPage *page;
        std::string id;
        bool on;
      };
      // after the switch's own event: the list is made again
      lv_async_call([](void *p) {
        const std::unique_ptr<Change> change(static_cast<Change *>(p));
        PluginsPage &shown_on = *change->page;
        for (const auto &one : shown_on.plugins.list()) {
          if (one.id != change->id) {
            continue;
          }
          if (change->on) {
            if (shown_on.question == nullptr) {
              shown_on.ask(one);
            }
            return;
          }
        }
        shown_on.plugins.enable(change->id, change->on);
      }, new Change{self, *static_cast<std::string *>(lv_obj_get_user_data(lv_obj_get_parent(control))),
                    lv_obj_has_state(control, LV_STATE_CHECKED)});
    }, LV_EVENT_VALUE_CHANGED, this);
  }
  refresh_scroll(page);
  lv_obj_scroll_to_y(page, scrolled, LV_ANIM_OFF);
}
#endif
