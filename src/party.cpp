#include "party.h"

#include "lvgl/lvgl.h"
#include "theme.h"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace Theme;

namespace Party {

enum Show { NOTHING, CONFETTI, BENCHY, SPAGHETTI, EYES };
struct Piece {
  float x, y, dx, dy;
  float turned;
  lv_color_t colour;
};
using Noodle = std::vector<lv_point_t>;

static constexpr int STEP_MS = 33;
static constexpr int SECOND = 1000 / STEP_MS;
static Show show = NOTHING;
static lv_obj_t *stage = nullptr;
static lv_timer_t *timer = nullptr;
static int steps = 0;
static std::vector<Piece> pieces;
static std::vector<Noodle> noodles;
static std::vector<float> headings;  // of each noodle
static lv_point_t look = {0, 0};     // where the eyes do

static int screen_w() { return lv_disp_get_hor_res(nullptr); }
static int screen_h() { return lv_disp_get_ver_res(nullptr); }
static float between(float low, float high) { return low + (high - low) * lv_rand(0, 1000) / 1000.0f; }

static lv_area_t around(float x, float y, float reach_x, float reach_y) {
  return {static_cast<lv_coord_t>(x - reach_x), static_cast<lv_coord_t>(y - reach_y),
          static_cast<lv_coord_t>(x + reach_x), static_cast<lv_coord_t>(y + reach_y)};
}

static void redraw(const lv_area_t &area) { lv_obj_invalidate_area(stage, &area); }

static bool finger(lv_point_t *point) {
  lv_indev_t *indev = lv_indev_get_next(nullptr);
  if (indev == nullptr || lv_disp_get_inactive_time(nullptr) > 2 * STEP_MS) {
    return false;
  }
  lv_indev_get_point(indev, point);
  return true;
}

// ---- confetti: from both lower corners, and down again
static lv_area_t area_of(const Piece &piece) {
  return around(piece.x, piece.y, scale_r(6), scale_r(6));
}

static bool step_confetti() {
  bool any = false;
  for (Piece &piece : pieces) {
    if (piece.y > screen_h() + scale_r(8)) {
      continue;
    }
    any = true;
    redraw(area_of(piece));
    piece.dy += scale_r(100) / 100.0f * 0.35f;
    piece.dx *= 0.985f;
    piece.dy = std::min(piece.dy, scale_r(100) / 100.0f * 3.5f);  // paper falls slowly
    piece.x += piece.dx;
    piece.y += piece.dy;
    piece.turned += 0.35f;
    redraw(area_of(piece));
  }
  return any;
}

static void draw_confetti(lv_draw_ctx_t *ctx) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  for (const Piece &piece : pieces) {
    const lv_area_t area = around(piece.x, piece.y, scale_r(4) * std::fabs(std::cos(piece.turned)),
                                  scale_r(5) * (0.5f + 0.5f * std::fabs(std::sin(piece.turned * 0.7f))));
    if (_lv_area_is_on(&area, ctx->clip_area)) {
      dsc.bg_color = piece.colour;
      lv_draw_rect(ctx, &dsc, &area);
    }
  }
}

// ---- the boat: drawn on a grid of 100 across, its water line at 0
static constexpr int CROSSING = 8 * SECOND;

static float boat_px() { return scale_r(130) / 100.0f; }
static lv_point_t boat_at() {
  const float width = 100 * boat_px();
  return {static_cast<lv_coord_t>(-width + (screen_w() + width) * steps / CROSSING),
          static_cast<lv_coord_t>(screen_h() - 14 * boat_px() + 3 * boat_px() * std::sin(steps * 0.12f))};
}
static lv_area_t boat_area() {
  const lv_point_t at = boat_at();
  const float px = boat_px();
  return {static_cast<lv_coord_t>(at.x - 45 * px), static_cast<lv_coord_t>(at.y - 95 * px),
          static_cast<lv_coord_t>(at.x + 105 * px), static_cast<lv_coord_t>(screen_h())};
}

static bool step_benchy() {
  redraw(boat_area());
  steps++;
  redraw(boat_area());
  return steps < CROSSING;
}

static void draw_benchy(lv_draw_ctx_t *ctx) {
  const lv_point_t at = boat_at();
  const float px = boat_px();
  const float tilt = 0.05f * std::cos(steps * 0.12f);
  const auto point = [&](float x, float y) {
    const float dx = x - 50;
    return lv_point_t{static_cast<lv_coord_t>(at.x + (50 + dx - y * tilt) * px),
                      static_cast<lv_coord_t>(at.y + (y + dx * tilt) * px)};
  };
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  const auto shape = [&](std::initializer_list<lv_point_t> points, uint32_t colour) {
    dsc.bg_color = lv_color_hex(colour);
    lv_draw_polygon(ctx, &dsc, points.begin(), points.size());
  };
  // smoke, larger and fainter the older it is
  lv_draw_rect_dsc_t smoke;
  lv_draw_rect_dsc_init(&smoke);
  smoke.radius = LV_RADIUS_CIRCLE;
  smoke.bg_color = lv_color_hex(0xB8C0C8);
  for (int i = 0; i < 4; i++) {
    const float age = std::fmod(steps / 36.0f + i / 4.0f, 1.0f);
    const lv_point_t puff = point(33 - 45 * age, -62 - 22 * age);
    smoke.bg_opa = static_cast<lv_opa_t>(150 * (1 - age));
    const lv_area_t area = around(puff.x, puff.y, (3 + 6 * age) * px, (3 + 6 * age) * px);
    lv_draw_rect(ctx, &smoke, &area);
  }
  shape({point(28, -58), point(38, -58), point(38, -44), point(28, -44)}, 0xD9661C);
  shape({point(20, -46), point(68, -46), point(66, -40), point(22, -40)}, 0xF58A3C);
  shape({point(24, -40), point(62, -40), point(64, -14), point(24, -14)}, 0xE8762B);
  shape({point(41, -34), point(57, -34), point(58, -20), point(41, -20)}, 0x23303A);
  shape({point(28, -34), point(36, -34), point(36, -20), point(28, -20)}, 0x23303A);
  shape({point(2, -18), point(100, -30), point(84, 10), point(12, 10)}, 0xF58A3C);
  shape({point(3, -16), point(100, -28), point(98, -23), point(4, -11)}, 0xFFB074);
  // the sea, over the keel
  lv_draw_rect_dsc_t sea;
  lv_draw_rect_dsc_init(&sea);
  sea.radius = LV_RADIUS_CIRCLE;
  sea.bg_color = lv_color_hex(0x2F8FD0);
  for (int i = 0; i < 9; i++) {
    const lv_area_t wave = around(at.x + (i * 18 - 22) * px, screen_h() + (2 + 2 * std::sin(steps * 0.2f + i)) * px, 12 * px,
                                  12 * px);
    lv_draw_rect(ctx, &sea, &wave);
  }
}

// ---- spaghetti
static constexpr size_t NOODLE = 60;

static lv_area_t segment_area(const lv_point_t &a, const lv_point_t &b) {
  lv_area_t area = {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
  lv_area_increase(&area, scale_r(5), scale_r(5));
  return area;
}

static void redraw(const Noodle &noodle) {
  for (size_t i = 1; i < noodle.size(); i++) {
    redraw(segment_area(noodle[i - 1], noodle[i]));
  }
}

static bool step_spaghetti() {
  steps++;
  lv_point_t at;
  if (finger(&at)) {
    const int reach = scale_r(26);
    for (size_t i = noodles.size(); i-- > 0;) {
      const Noodle &noodle = noodles[i];
      if (std::any_of(noodle.begin(), noodle.end(), [&](const lv_point_t &p) {
            return std::abs(p.x - at.x) < reach && std::abs(p.y - at.y) < reach;
          })) {
        redraw(noodle);
        noodles.erase(noodles.begin() + i);
        headings.erase(headings.begin() + i);
      }
    }
  }
  const float length = scale_r(9);
  for (size_t i = 0; i < noodles.size(); i++) {
    Noodle &noodle = noodles[i];
    if (noodle.size() >= NOODLE) {
      continue;
    }
    const lv_point_t from = noodle.back();
    headings[i] += between(-0.7f, 0.7f) + 0.12f * (i % 2 == 0 ? 1 : -1);  // loops, as it does
    lv_point_t to = {static_cast<lv_coord_t>(from.x + length * std::cos(headings[i])),
                     static_cast<lv_coord_t>(from.y + length * std::sin(headings[i]))};
    if (to.x < 0 || to.x > screen_w() || to.y < 0 || to.y > screen_h()) {
      headings[i] += 3.14f;
      to = from;
    }
    noodle.push_back(to);
    redraw(segment_area(from, to));
  }
  return !noodles.empty() && steps < 20 * SECOND;
}

static void draw_spaghetti(lv_draw_ctx_t *ctx) {
  static constexpr uint32_t PASTA[] = {0xF6D98B, 0xEFC969, 0xFBE6AE};
  lv_draw_line_dsc_t line;
  lv_draw_line_dsc_init(&line);
  line.round_start = line.round_end = 1;
  for (size_t n = 0; n < noodles.size(); n++) {
    const Noodle &noodle = noodles[n];
    // its edge first, so that one over another shows
    for (const bool edge : {true, false}) {
      line.width = edge ? scale_r(6) : scale_r(4);
      line.color = lv_color_hex(edge ? 0xB98A35 : PASTA[n % 3]);
      for (size_t i = 1; i < noodle.size(); i++) {
        const lv_area_t area = segment_area(noodle[i - 1], noodle[i]);
        if (_lv_area_is_on(&area, ctx->clip_area)) {
          lv_draw_line(ctx, &line, &noodle[i - 1], &noodle[i]);
        }
      }
    }
  }
}

// ---- googly eyes: each pupil hangs on a spring
static int eye_r() { return scale_r(38); }
static lv_point_t eye_at(int side) {
  return {static_cast<lv_coord_t>(screen_w() / 2 + (side == 0 ? -1 : 1) * scale_r(44)),
          static_cast<lv_coord_t>(screen_h() / 2 - scale_r(20))};
}

static bool step_eyes() {
  steps++;
  if (finger(&look)) {
    steps = 0;
  }
  for (int side = 0; side < 2; side++) {
    Piece &pupil = pieces[side];
    const lv_point_t eye = eye_at(side);
    float want_x = look.x - eye.x, want_y = look.y - eye.y;
    const float far = std::max(1.0f, std::hypot(want_x, want_y));
    const float room = eye_r() * 0.5f;
    want_x *= std::min(1.0f, room / far);
    want_y *= std::min(1.0f, room / far);
    pupil.dx = (pupil.dx + (want_x - pupil.x) * 0.22f) * 0.82f;
    pupil.dy = (pupil.dy + (want_y - pupil.y) * 0.22f) * 0.82f;
    pupil.x += pupil.dx;
    pupil.y += pupil.dy;
    const float out = std::hypot(pupil.x, pupil.y);
    if (out > room) {  // it knocks against the edge
      pupil.x *= room / out;
      pupil.y *= room / out;
    }
    redraw(around(eye.x, eye.y, eye_r() + 1, eye_r() + 1));
  }
  return steps < 8 * SECOND;
}

static void draw_eyes(lv_draw_ctx_t *ctx) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  const bool blink = steps % (3 * SECOND) > 3 * SECOND - 5;
  for (int side = 0; side < 2; side++) {
    const lv_point_t eye = eye_at(side);
    const lv_area_t white = around(eye.x, eye.y, eye_r(), blink ? eye_r() / 8.0f : eye_r());
    dsc.bg_color = lv_color_white();
    dsc.border_color = lv_color_hex(0x20262C);
    dsc.border_width = scale_r(2);
    lv_draw_rect(ctx, &dsc, &white);
    if (blink) {
      continue;
    }
    const float x = eye.x + pieces[side].x, y = eye.y + pieces[side].y;
    dsc.border_width = 0;
    dsc.bg_color = lv_color_hex(0x101418);
    const lv_area_t pupil = around(x, y, eye_r() * 0.45f, eye_r() * 0.45f);
    lv_draw_rect(ctx, &dsc, &pupil);
    dsc.bg_color = lv_color_white();
    const lv_area_t shine = around(x - eye_r() * 0.15f, y - eye_r() * 0.17f, eye_r() * 0.11f, eye_r() * 0.11f);
    lv_draw_rect(ctx, &dsc, &shine);
  }
}

// ----
static void draw(lv_event_t *e) {
  lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
  switch (show) {
    case CONFETTI: draw_confetti(ctx); break;
    case BENCHY: draw_benchy(ctx); break;
    case SPAGHETTI: draw_spaghetti(ctx); break;
    case EYES: draw_eyes(ctx); break;
    case NOTHING: break;
  }
}

static void start(Show what) {
  stop();
  show = what;
  steps = 0;
  stage = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(stage);
  lv_obj_set_size(stage, LV_PCT(100), LV_PCT(100));
  // the stop button has to work through all of it
  lv_obj_clear_flag(stage, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
  lv_obj_add_event_cb(stage, draw, LV_EVENT_DRAW_MAIN, nullptr);
  lv_obj_update_layout(stage);
  timer = lv_timer_create([](lv_timer_t *) { step(); }, STEP_MS, nullptr);
}

void confetti() {
  static constexpr uint32_t COLOURS[] = {0xF44336, 0xFF9800, 0xFFEB3B, 0x4CAF50, 0x29B6F6, 0xAB47BC, 0xE91E63};
  start(CONFETTI);
  const float unit = scale_r(100) / 100.0f;
  for (int i = 0; i < 70; i++) {
    const bool left = i % 2 == 0;
    // high enough to rain on all of it
    const float up = std::sqrt(2 * 0.35f * unit * screen_h()) * between(0.7f, 1.0f);
    pieces.push_back({left ? 0.0f : screen_w(), static_cast<float>(screen_h()),
                      (left ? 1 : -1) * screen_w() / 55.0f * between(0.1f, 1.0f), -up, between(0, 6.28f),
                      lv_color_hex(COLOURS[i % 7])});
  }
}

void benchy() { start(BENCHY); }

void spaghetti() {
  start(SPAGHETTI);
  for (int i = 0; i < 14; i++) {
    noodles.push_back({{static_cast<lv_coord_t>(screen_w() * between(0.1f, 0.9f)),
                        static_cast<lv_coord_t>(screen_h() * between(0.1f, 0.9f))}});
    headings.push_back(between(0, 6.28f));
  }
}

void eyes() {
  start(EYES);
  look = {static_cast<lv_coord_t>(screen_w() / 2), static_cast<lv_coord_t>(screen_h())};
  pieces.resize(2);
}

bool showing() { return show != NOTHING; }

void step() {
  const bool more = show == CONFETTI ? step_confetti() : show == BENCHY ? step_benchy()
                    : show == SPAGHETTI ? step_spaghetti() : show == EYES && step_eyes();
  if (!more) {
    stop();
  }
}

void stop() {
  show = NOTHING;
  if (timer != nullptr) {
    lv_timer_del(timer);
    timer = nullptr;
  }
  if (stage != nullptr) {
    lv_obj_del_async(stage);  // it may be this one's own touch
    stage = nullptr;
  }
  pieces.clear();
  noodles.clear();
  headings.clear();
}

}  // namespace Party
