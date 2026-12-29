#ifdef HAPPY_PLUGINS
#include "plugin_stage.h"
#include "plugin_ui.h"
#include "preview.h"
#include "theme.h"

#include <algorithm>
#include <cmath>

using namespace Theme;

static constexpr uint32_t PERIOD = 33;           // ms, 30 frames per second
static constexpr uint32_t PERIOD_PRINTING = 66;  // the processor is Klipper's
static constexpr float MOST_SPEED = 5000;

static float number(const nlohmann::json &props, const char *key, float usual) {
  const auto it = props.find(key);
  return it != props.end() && it->is_number() ? std::clamp(it->get<float>(), -1e5F, 1e5F) : usual;
}

PluginStage::PluginStage(lv_obj_t *parent, const lv_point_t &room, const json &props, std::string dir, std::function<void(json)> e)
  : obj(create_row(parent))
  , folder(std::move(dir))
  , emit(std::move(e))
  , timer(lv_timer_create([](lv_timer_t *t) {
      auto *self = static_cast<PluginStage *>(lv_timer_get_user_data(t));
      const float dt = static_cast<float>(lv_tick_elaps(self->stepped)) / 1000.0F;
      self->stepped = lv_tick_get();
      self->step(std::min(dt, 0.1F));  // the screen was held up: nothing jumps
    }, PERIOD, this))
  , width(std::max(1.0F, number(props, "width", 320)))
  , height(std::max(1.0F, number(props, "height", 180)))
{
  lv_timer_pause(timer);
  const float share = std::clamp(number(props, "share", 1), 0.1F, 1.0F);  // of the page's height
  const float room_w = static_cast<float>(room.x), room_h = static_cast<float>(room.y) * share;
  scale = std::min(room_w / width, room_h / height);
  lv_obj_set_size(obj, static_cast<int32_t>(width * scale), static_cast<int32_t>(height * scale));
  lv_obj_set_style_bg_color(obj, col(SURFACE), 0);
  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(obj, radius_md(), 0);
  lv_obj_set_clickable(obj, true);
  lv_obj_set_gesture_bubble(obj, false);  // a swipe on it is the plugin's
  lv_obj_set_scroll_chain(obj, false);
  lv_obj_add_event_cb(obj, [](lv_event_t *event) {
    static_cast<PluginStage *>(lv_event_get_user_data(event))->draw(lv_event_get_layer(event));
  }, LV_EVENT_DRAW_MAIN_END, this);
  for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST, LV_EVENT_GESTURE}) {
    lv_obj_add_event_cb(obj, [](lv_event_t *event) {
      static_cast<PluginStage *>(lv_event_get_user_data(event))->touched(event);
    }, code, this);
  }
  const int most = std::clamp(static_cast<int>(number(props, "fingers", 1)), 1, 10);
  if (most > 1 && PluginFingers::all) {
    fingers = std::make_unique<PluginFingers>(obj, most, [this](int finger, const lv_point_t &at, bool down) { say_touch(finger, at, down); });
  }
  set(props);
}

PluginStage::~PluginStage() {
  lv_timer_delete(timer);
}

void PluginStage::set(const json &props) {
  const auto colour = props.find("colour");
  if (colour != props.end() && colour->is_string()) {
    lv_obj_set_style_bg_color(obj, PluginUi::colour_of(colour->get<std::string>(), col(SURFACE)), 0);
  }
  const auto hits = props.find("hits");
  if (hits != props.end()) {
    pairs.clear();
    touching.clear();
    for (const auto &pair : *hits) {
      if (pair.is_array() && pair.size() >= 2 && pair[0].is_string() && pair[1].is_string()) {
        pairs.push_back({pair[0], pair[1], pair.size() > 2 && pair[2] == "bounce"});
      }
    }
  }
  const auto events = props.find("events");
  if (events != props.end()) {
    for (const auto &event : *events) {
      wants_frame = wants_frame || event == "frame";
      wants_touch = wants_touch || event == "touch";
      wants_swipe = wants_swipe || event == "swipe";
      wants_edge = wants_edge || event == "edge";
    }
  }
  wake();
}

lv_area_t PluginStage::area(const Sprite &sprite) const {
  lv_area_t at;
  float x = sprite.x;
  if (sprite.shape == "text" && sprite.align != "") {
    x -= sprite.align == "center" ? sprite.w / 2 : sprite.align == "right" ? sprite.w : 0;
  }
  at.x1 = obj->coords.x1 + static_cast<int32_t>(std::lround(x * scale));
  at.y1 = obj->coords.y1 + static_cast<int32_t>(std::lround(sprite.y * scale));
  at.x2 = at.x1 + std::max<int32_t>(1, static_cast<int32_t>(std::lround(sprite.w * scale))) - 1;
  at.y2 = at.y1 + std::max<int32_t>(1, static_cast<int32_t>(std::lround(sprite.h * scale))) - 1;
  return at;
}

void PluginStage::invalidate(const Sprite &sprite) {
  if (running && !sprite.hidden && sprite.picture == nullptr) {
    lv_area_t at = area(sprite);
    lv_area_increase(&at, 1, 1);
    lv_obj_invalidate_area(obj, &at);
  }
}

void PluginStage::place_picture(Sprite &sprite) {
  if (sprite.picture != nullptr) {
    lv_obj_set_pos(sprite.picture, static_cast<int32_t>(std::lround(sprite.x * scale)),
                   static_cast<int32_t>(std::lround(sprite.y * scale)));
    lv_obj_set_style_opa(sprite.picture, static_cast<lv_opa_t>(sprite.opacity * 255), 0);
    lv_obj_set_hidden(sprite.picture, sprite.hidden);
  }
}

void PluginStage::read(Sprite &sprite, const json &props) {
  for (auto it = props.begin(); it != props.end(); ++it) {
    const std::string &key = it.key();
    const auto text = [&] { return PluginUi::text_of(it.value()); };
    if (key == "colour") {
      sprite.colour = PluginUi::colour_of(text(), sprite.colour);
    } else if (key == "text") {
      sprite.text = text();
    } else if (key == "group") {
      sprite.group = text();
    } else if (key == "edge") {
      sprite.edge = text();
    } else if (key == "follow") {
      sprite.follow = text();
    } else if (key == "align") {
      sprite.align = text();
    } else if (key == "file") {
      sprite.file = text();
    } else if (key == "hidden") {
      sprite.hidden = it.value() == true;
    }
  }
  sprite.x = number(props, "x", sprite.x);
  sprite.y = number(props, "y", sprite.y);
  sprite.w = std::max(0.1F, number(props, "w", sprite.w));
  sprite.h = std::max(0.1F, number(props, "h", sprite.h));
  if (props.contains("r")) {  // a circle's
    sprite.w = sprite.h = std::max(0.1F, 2 * number(props, "r", 5));
  }
  sprite.vx = std::clamp(number(props, "vx", sprite.vx), -MOST_SPEED, MOST_SPEED);
  sprite.vy = std::clamp(number(props, "vy", sprite.vy), -MOST_SPEED, MOST_SPEED);
  sprite.radius = number(props, "radius", sprite.radius);
  sprite.opacity = std::clamp(number(props, "opacity", sprite.opacity), 0.0F, 1.0F);
  sprite.size = static_cast<int>(number(props, "size", static_cast<float>(sprite.size)));
  if (sprite.shape == "text") {
    lv_point_t size;
    lv_text_get_size(&size, sprite.text.c_str(), scale_font(sprite.size), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    sprite.w = static_cast<float>(size.x + 2) / scale;
    sprite.h = static_cast<float>(size.y) / scale;
  }
}

std::string PluginStage::add(int id, const std::string &shape, const json &props) {
  if (sprites.size() >= MOST) {
    return "too many things on a stage";
  }
  Sprite sprite;
  sprite.shape = shape;
  sprite.colour = shape == "text" ? col(TEXT) : theme_primary();
  read(sprite, props);
  if (shape == "image") {
    const std::string file = PluginUi::file_in(folder, sprite.file);
    if (file.empty()) {
      return "there is no picture " + sprite.file;
    }
    sprite.picture = lv_image_create(obj);
    lv_obj_set_clickable(sprite.picture, false);
    Preview::show(sprite.picture, file, static_cast<int>(sprite.w * scale) + FIT_MARGIN,
                  static_cast<int>(sprite.h * scale) + FIT_MARGIN);
    place_picture(sprite);
  }
  const auto &added = sprites[id] = std::move(sprite);
  invalidate(added);
  wake();
  return "";
}

bool PluginStage::set(int id, const json &props) {
  const auto it = sprites.find(id);
  if (it == sprites.end()) {
    return false;
  }
  invalidate(it->second);
  it->second.slides.clear();
  read(it->second, props);
  if (it->second.hidden) {
    for (auto pair = touching.begin(); pair != touching.end();) {
      pair = pair->first == id || pair->second == id ? touching.erase(pair) : std::next(pair);
    }
  }
  place_picture(it->second);
  invalidate(it->second);
  wake();
  return true;
}

float &PluginStage::value(Sprite &sprite, char which) {
  return which == 'x' ? sprite.x : which == 'y' ? sprite.y : which == 'w' ? sprite.w : which == 'h' ? sprite.h : sprite.opacity;
}

bool PluginStage::animate(int id, const json &to, int ms) {
  const auto it = sprites.find(id);
  if (it == sprites.end()) {
    return false;
  }
  Sprite &sprite = it->second;
  sprite.slides.clear();
  sprite.slid = 0;
  sprite.slide_time = static_cast<float>(std::clamp(ms, 1, 60000)) / 1000.0F;
  for (const char *key : {"x", "y", "w", "h", "opacity"}) {
    if (to.contains(key)) {
      const float from = value(sprite, key[0]);
      sprite.slides[key[0]] = {from, number(to, key, from)};
    }
  }
  wake();
  return true;
}

bool PluginStage::remove(int id) {
  const auto it = sprites.find(id);
  if (it == sprites.end()) {
    return false;
  }
  invalidate(it->second);
  if (it->second.picture != nullptr) {
    lv_obj_delete(it->second.picture);
  }
  sprites.erase(it);
  for (auto pair = touching.begin(); pair != touching.end();) {
    pair = pair->first == id || pair->second == id ? touching.erase(pair) : std::next(pair);
  }
  return true;
}

void PluginStage::run(bool on) {
  if (on == running) {
    return;
  }
  running = on;
  frame_time = 0;
  if (fingers) {
    fingers->run(on);
  }
  if (on) {
    lv_obj_invalidate(obj);
  }
  wake();
}

void PluginStage::set_printing(bool on) {
  printing = on;
  lv_timer_set_period(timer, on ? PERIOD_PRINTING : PERIOD);
}

// Nothing to do, no timer: a still picture costs nothing.
void PluginStage::wake() {
  const bool busy = running && (wants_frame || std::any_of(sprites.begin(), sprites.end(), [](const auto &s) {
    return s.second.vx != 0 || s.second.vy != 0 || !s.second.slides.empty();
  }));
  if (busy == !lv_timer_get_paused(timer)) {
    return;
  }
  if (busy) {
    stepped = lv_tick_get();
    lv_timer_resume(timer);
  } else {
    lv_timer_pause(timer);
  }
}

// Events say where what they are about is by now.
void PluginStage::send(json event, std::initializer_list<int> moved) {
  json at = json::array();
  for (const int id : moved) {
    const auto it = sprites.find(id);
    if (it != sprites.end()) {
      at.push_back({id, it->second.x, it->second.y});
    }
  }
  event["at"] = std::move(at);
  emit(std::move(event));
}

bool PluginStage::move(int id, Sprite &sprite, float dt) {
  if (!sprite.slides.empty()) {
    sprite.slid += dt;
    const float t = std::min(1.0F, sprite.slid / sprite.slide_time);
    const float eased = t * t * (3 - 2 * t);
    for (const auto &slide : sprite.slides) {
      value(sprite, slide.first) = slide.second.from + (slide.second.to - slide.second.from) * eased;
    }
    if (t >= 1) {
      sprite.slides.clear();
    }
    return true;
  }
  if (sprite.vx == 0 && sprite.vy == 0) {
    return false;
  }
  sprite.x += sprite.vx * dt;
  sprite.y += sprite.vy * dt;
  const char *side = nullptr;
  const auto axis = [&](float &at, float &speed, float size, float room, const char *low, const char *high) {
    const bool under = at < 0 && speed < 0;
    const bool over = at + size > room && speed > 0;
    if (sprite.edge == "wrap") {
      at = at + size < 0 ? room : at > room ? -size : at;
    } else if (sprite.edge == "leave") {
      if ((at + size < 0 && speed < 0) || (at > room && speed > 0)) {
        side = speed < 0 ? low : high;
        speed = 0;
      }
    } else if (under || over) {
      side = under ? low : high;
      at = under ? 0 : std::max(0.0F, room - size);
      speed = sprite.edge == "bounce" ? -speed : 0;  // else it stops there
    }
  };
  axis(sprite.x, sprite.vx, sprite.w, width, "left", "right");
  axis(sprite.y, sprite.vy, sprite.h, height, "top", "bottom");
  if (side != nullptr && wants_edge) {
    send({{"e", "edge"}, {"a", id}, {"side", side}}, {id});
  }
  return true;
}

void PluginStage::find_hits() {
  for (const auto &pair : pairs) {
    for (auto &a : sprites) {
      if (a.second.group != pair.a || a.second.hidden) {
        continue;
      }
      for (auto &b : sprites) {
        if (b.second.group != pair.b || b.second.hidden || a.first == b.first) {
          continue;
        }
        Sprite &one = a.second;
        const Sprite &other = b.second;
        const float left = one.x + one.w - other.x, right = other.x + other.w - one.x;
        const float top = one.y + one.h - other.y, bottom = other.y + other.h - one.y;
        const std::pair<int, int> key{a.first, b.first};
        if (left <= 0 || right <= 0 || top <= 0 || bottom <= 0) {
          touching.erase(key);
          continue;
        }
        const bool already = !touching.insert(key).second;
        if (pair.bounce) {
          const float across = std::min(left, right), along = std::min(top, bottom);
          invalidate(one);
          if (across < along) {
            one.x += left < right ? -left : right;
            one.vx = left < right ? -std::fabs(one.vx) : std::fabs(one.vx);
          } else {
            one.y += top < bottom ? -top : bottom;
            one.vy = top < bottom ? -std::fabs(one.vy) : std::fabs(one.vy);
          }
          place_picture(one);
          invalidate(one);
        }
        if (!already) {
          send({{"e", "hit"}, {"a", a.first}, {"b", b.first}}, {a.first, b.first});
        }
      }
    }
  }
}

void PluginStage::step(float dt) {
  if (!running) {
    return;
  }
  bool moved = false;
  for (auto &sprite : sprites) {
    if (sprite.second.vx == 0 && sprite.second.vy == 0 && sprite.second.slides.empty()) {
      continue;
    }
    invalidate(sprite.second);
    moved = move(sprite.first, sprite.second, dt) || moved;
    place_picture(sprite.second);
    invalidate(sprite.second);
  }
  if (moved && !pairs.empty()) {
    find_hits();
  }
  if (wants_frame && !printing) {
    json at = json::array();
    for (const auto &sprite : sprites) {
      if (sprite.second.vx != 0 || sprite.second.vy != 0) {
        at.push_back({sprite.first, sprite.second.x, sprite.second.y});
      }
    }
    emit({{"e", "frame"}, {"value", dt}, {"at", std::move(at)}});
  }
  wake();
}

void PluginStage::touched(lv_event_t *e) {
  const auto code = lv_event_get_code(e);
  if (code == LV_EVENT_GESTURE) {
    if (wants_swipe) {
      const auto way = lv_indev_get_gesture_dir(lv_indev_active());
      emit({{"e", "swipe"}, {"value", way == LV_DIR_LEFT ? "left" : way == LV_DIR_RIGHT ? "right" : way == LV_DIR_TOP ? "up" : "down"}});
    }
    return;
  }
  lv_point_t finger;
  lv_indev_get_point(lv_indev_active(), &finger);
  const float x = static_cast<float>(finger.x - obj->coords.x1) / scale;
  const float y = static_cast<float>(finger.y - obj->coords.y1) / scale;
  const bool down = code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING;
  if (down) {
    for (auto &entry : sprites) {
      Sprite &sprite = entry.second;
      if (sprite.follow.empty()) {
        continue;
      }
      invalidate(sprite);
      if (sprite.follow.find('x') != std::string::npos) {
        sprite.x = std::clamp(x - sprite.w / 2, 0.0F, std::max(0.0F, width - sprite.w));
      }
      if (sprite.follow.find('y') != std::string::npos) {
        sprite.y = std::clamp(y - sprite.h / 2, 0.0F, std::max(0.0F, height - sprite.h));
      }
      place_picture(sprite);
      invalidate(sprite);
    }
  }
  if (!fingers) {
    say_touch(0, finger, down);
  }
}

void PluginStage::say_touch(int finger, const lv_point_t &at, bool down) {
  if (wants_touch) {
    emit({{"e", "touch"}, {"finger", finger}, {"x", static_cast<float>(at.x - obj->coords.x1) / scale},
          {"y", static_cast<float>(at.y - obj->coords.y1) / scale}, {"down", down}});
  }
}

void PluginStage::draw(lv_layer_t *layer) {
  for (const auto &entry : sprites) {
    const Sprite &sprite = entry.second;
    if (sprite.hidden || sprite.picture != nullptr || sprite.opacity <= 0) {
      continue;
    }
    lv_area_t at = area(sprite), seen;
    if (!lv_area_intersect(&seen, &at, &layer->_clip_area)) {
      continue;
    }
    if (sprite.shape == "text") {
      draw_text(layer, at, sprite.text, scale_font(sprite.size), sprite.colour);
      continue;
    }
    lv_draw_rect_dsc_t look;
    lv_draw_rect_dsc_init(&look);
    look.bg_color = sprite.colour;
    look.bg_opa = static_cast<lv_opa_t>(sprite.opacity * 255);
    look.radius = sprite.shape == "circle" ? LV_RADIUS_CIRCLE : static_cast<int32_t>(sprite.radius * scale);
    lv_draw_rect(layer, &look, &at);
  }
}
#endif
