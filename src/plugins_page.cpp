#ifdef HAPPY_PLUGINS
#include "plugins_page.h"
#include "setting_panel.h"  // create_setting_row
#include "theme.h"

#include <fmt/format.h>

#include <memory>
#include <string>

using namespace Theme;

PluginsPage::PluginsPage(Plugins &p, lv_obj_t *parent)
  : plugins(p)
  , page(parent)
  , timer(lv_timer_create([](lv_timer_t *t) { static_cast<PluginsPage *>(lv_timer_get_user_data(t))->build(); }, 5000, this))
{
  lv_timer_pause(timer);
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  manage_scroll(page);
  plugins.changed = [this] {
    if (shown) {
      build();
    }
  };
}

PluginsPage::~PluginsPage() {
  plugins.changed = nullptr;
  lv_timer_delete(timer);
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
  for (const auto &plugin : plugins.list()) {
    std::string detail = plugin.description;
    if (!plugin.problem.empty()) {
      detail = plugin.problem;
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
    if (plugin.enabled) {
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
        change->page->plugins.enable(change->id, change->on);
      }, new Change{self, *static_cast<std::string *>(lv_obj_get_user_data(lv_obj_get_parent(control))),
                    lv_obj_has_state(control, LV_STATE_CHECKED)});
    }, LV_EVENT_VALUE_CHANGED, this);
  }
  refresh_scroll(page);
  lv_obj_scroll_to_y(page, scrolled, LV_ANIM_OFF);
}
#endif
