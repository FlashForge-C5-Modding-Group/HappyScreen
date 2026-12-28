#include "party.h"
#include "draw.h"

#include "benchy_shape.h"
#include "lvgl/lvgl.h"
#include "theme.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using namespace Theme;

namespace Party {

enum Show { NOTHING, CONFETTI, BENCHY, SPAGHETTI, EYES, BELL };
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

static int screen_w() { return lv_display_get_horizontal_resolution(nullptr); }
static int screen_h() { return lv_display_get_vertical_resolution(nullptr); }
static float between(float low, float high) { return low + (high - low) * lv_rand(0, 1000) / 1000.0f; }

static lv_area_t around(float x, float y, float reach_x, float reach_y) {
  return {static_cast<int32_t>(x - reach_x), static_cast<int32_t>(y - reach_y),
          static_cast<int32_t>(x + reach_x), static_cast<int32_t>(y + reach_y)};
}

static void redraw(const lv_area_t &area) { lv_obj_invalidate_area(stage, &area); }

static bool finger(lv_point_t *point) {
  lv_indev_t *indev = lv_indev_get_next(nullptr);
  if (indev == nullptr || lv_display_get_inactive_time(nullptr) > 2 * STEP_MS) {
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

static void draw_confetti(lv_layer_t *ctx) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  for (const Piece &piece : pieces) {
    const lv_area_t area = around(piece.x, piece.y, scale_r(4) * std::fabs(std::cos(piece.turned)),
                                  scale_r(5) * (0.5f + 0.5f * std::fabs(std::sin(piece.turned * 0.7f))));
    if (lv_area_is_on(&area, &ctx->_clip_area)) {
      dsc.bg_color = piece.colour;
      lv_draw_rect(ctx, &dsc, &area);
    }
  }
}

// ---- a picture that is painted once, at the size it has here
static std::vector<lv_color32_t> paint;
static lv_image_dsc_t painted;

// Paints it: each pixel has 16 dots, and is as opaque as many are set. px is
// how many there are to a unit of the drawing, whose upper left is left, top.
class Brush {
 public:
  Brush(int width, int height, float px, int left = 0, int top = 0)
      : w(static_cast<int>(width * px)), h(static_cast<int>(height * px)), left(left), top(top), px(px), dots(w * h) {
    paint.assign(w * h, lv_color32_t{});
    painted = {};
    painted.header.magic = LV_IMAGE_HEADER_MAGIC;
    painted.header.cf = LV_COLOR_FORMAT_ARGB8888;
    painted.header.stride = w * sizeof(paint[0]);
    painted.header.w = w;
    painted.header.h = h;
    painted.data_size = paint.size() * sizeof(paint[0]);
    painted.data = reinterpret_cast<const uint8_t *>(paint.data());
  }

  void fill(const std::vector<BenchyShape::Point> &points) {
    std::vector<float> cross;
    for (int row = 0; row < 4 * h; row++) {
      const float y = (row + 0.5f) / 4;
      cross.clear();
      for (size_t i = 0; i < points.size(); i++) {
        const auto &a = points[i], &b = points[(i + 1) % points.size()];
        const float ay = (a.y - top) * px, by = (b.y - top) * px;
        if ((ay <= y) != (by <= y)) {
          const float ax = (a.x - left) * px, bx = (b.x - left) * px;
          cross.push_back(ax + (y - ay) / (by - ay) * (bx - ax));
        }
      }
      std::sort(cross.begin(), cross.end());
      for (size_t i = 0; i + 1 < cross.size(); i += 2) {
        set(row, cross[i], cross[i + 1]);
      }
    }
  }

  // round at both ends
  void line(BenchyShape::Point from, BenchyShape::Point to, float width) {
    const float ax = (from.x - left) * px, ay = (from.y - top) * px;
    const float dx = (to.x - from.x) * px, dy = (to.y - from.y) * px;
    const float r = width * px / 2, length = std::max(0.0001f, dx * dx + dy * dy);
    const int first = std::max(0, static_cast<int>(4 * (std::min(ay, ay + dy) - r)));
    const int last = std::min(4 * h - 1, static_cast<int>(4 * (std::max(ay, ay + dy) + r)));
    const int start = std::max(0, static_cast<int>(4 * (std::min(ax, ax + dx) - r)));
    const int end = std::min(4 * w - 1, static_cast<int>(4 * (std::max(ax, ax + dx) + r)));
    for (int row = first; row <= last; row++) {
      for (int col = start; col <= end; col++) {
        const float x = (col + 0.5f) / 4 - ax, y = (row + 0.5f) / 4 - ay;
        const float along = std::clamp((x * dx + y * dy) / length, 0.0f, 1.0f);
        if (std::hypot(x - along * dx, y - along * dy) <= r) {
          dot(row, col);
        }
      }
    }
  }

  void apply(uint32_t colour) {
    for (size_t i = 0; i < dots.size(); i++) {
      if (dots[i] == 0) {
        continue;
      }
      const int over = __builtin_popcount(dots[i]) * 255 / 16;
      lv_color32_t &p = paint[i];
      const int alpha = over + p.alpha * (255 - over) / 255;
      const auto mix = [&](int above, int below) {
        return static_cast<uint8_t>((above * over + below * (alpha - over)) / alpha);
      };
      p.red = mix(colour >> 16 & 0xFF, p.red);
      p.green = mix(colour >> 8 & 0xFF, p.green);
      p.blue = mix(colour & 0xFF, p.blue);
      p.alpha = static_cast<uint8_t>(alpha);
      dots[i] = 0;
    }
  }

 private:
  void dot(int row, int col) { dots[row / 4 * w + col / 4] |= 1 << (row % 4 * 4 + col % 4); }
  void set(int row, float from, float to) {
    const int last = std::min(4 * w - 1, static_cast<int>(std::floor(4 * to - 0.5f)));
    for (int col = std::max(0, static_cast<int>(std::ceil(4 * from - 0.5f))); col <= last; col++) {
      dot(row, col);
    }
  }

  int w, h, left, top;
  float px;
  std::vector<uint16_t> dots;
};

// ---- the boat
static constexpr int CROSSING = 8 * SECOND;
static constexpr int LEFT = 362, TOP = 84, WIDTH = 890, HEIGHT = 710;  // of the drawing, and in it:
static constexpr int WATER = 725, FUNNEL_X = 725, FUNNEL_Y = 84, PORTHOLE_X = 1163, PORTHOLE_Y = 498;

static float boat_px() { return scale_r(125) / static_cast<float>(WIDTH); }

static void paint_boat() {
  Brush brush(WIDTH, HEIGHT, boat_px(), LEFT, TOP);
  for (const auto &area : BenchyShape::areas()) {
    brush.fill(area.points);
    brush.apply(area.colour);
  }
  for (const auto &line : BenchyShape::lines()) {
    for (size_t i = 1; i < line.size(); i++) {
      brush.line(line[i - 1], line[i], 13);
    }
  }
  brush.apply(0x8A3E12);
  // the porthole at its bow
  for (const auto &[width, colour] : {std::pair<float, uint32_t>{76, 0x8A3E12}, {58, 0xFFB074}, {38, 0x3A2418}}) {
    brush.line({PORTHOLE_X, PORTHOLE_Y}, {PORTHOLE_X, PORTHOLE_Y}, width);
    brush.apply(colour);
  }
}

// its upper left corner
static lv_point_t boat_at() {
  const float px = boat_px(), before = WIDTH * px * 1.4f;  // the smoke is behind it
  return {static_cast<int32_t>(-WIDTH * px + (screen_w() + before) * steps / CROSSING),
          static_cast<int32_t>(screen_h() - (WATER + 40 - TOP) * px + 20 * px * std::sin(steps * 0.12f))};
}
static lv_area_t boat_area() {
  const lv_point_t at = boat_at();
  const float px = boat_px();
  return {static_cast<int32_t>(at.x - 200 * px), static_cast<int32_t>(at.y - 260 * px),
          static_cast<int32_t>(at.x + (WIDTH + 100) * px), static_cast<int32_t>(screen_h())};
}

static bool step_benchy() {
  redraw(boat_area());
  steps++;
  redraw(boat_area());
  return steps < CROSSING;
}

static void draw_benchy(lv_layer_t *ctx) {
  const lv_point_t at = boat_at();
  const float px = boat_px();
  // smoke, larger and fainter the older it is
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  dsc.bg_color = lv_color_hex(0xB8C0C8);
  for (int i = 0; i < 4; i++) {
    const float age = std::fmod(steps / 36.0f + i / 4.0f, 1.0f);
    const float r = (22 + 50 * age) * px;
    dsc.bg_opa = static_cast<lv_opa_t>(150 * (1 - age));
    const lv_area_t puff = around(at.x + (FUNNEL_X - LEFT - 380 * age) * px,
                                  at.y + (FUNNEL_Y - TOP - 20 - 150 * age) * px, r, r);
    lv_draw_rect(ctx, &dsc, &puff);
  }
  lv_draw_image_dsc_t picture;
  lv_draw_image_dsc_init(&picture);
  picture.src = &painted;
  const lv_area_t area = {at.x, at.y, static_cast<int32_t>(at.x + painted.header.w - 1),
                          static_cast<int32_t>(at.y + painted.header.h - 1)};
  lv_draw_image(ctx, &picture, &area);
  // the sea, over the keel
  dsc.bg_opa = LV_OPA_COVER;
  dsc.bg_color = lv_color_hex(0x2F8FD0);
  for (int i = 0; i < 9; i++) {
    const lv_area_t wave = around(at.x + (i * 125 - 60) * px, screen_h() + (15 + 14 * std::sin(steps * 0.2f + i)) * px,
                                  85 * px, 85 * px);
    lv_draw_rect(ctx, &dsc, &wave);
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
    lv_point_t to = {static_cast<int32_t>(from.x + length * std::cos(headings[i])),
                     static_cast<int32_t>(from.y + length * std::sin(headings[i]))};
    if (to.x < 0 || to.x > screen_w() || to.y < 0 || to.y > screen_h()) {
      headings[i] += 3.14f;
      to = from;
    }
    noodle.push_back(to);
    redraw(segment_area(from, to));
  }
  return !noodles.empty() && steps < 20 * SECOND;
}

static void draw_spaghetti(lv_layer_t *ctx) {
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
        if (lv_area_is_on(&area, &ctx->_clip_area)) {
          Draw::line(ctx, line, noodle[i - 1], noodle[i]);
        }
      }
    }
  }
}

// ---- googly eyes: each pupil hangs on a spring
static int eye_r() { return scale_r(38); }
static lv_point_t eye_at(int side) {
  return {static_cast<int32_t>(screen_w() / 2 + (side == 0 ? -1 : 1) * scale_r(44)),
          static_cast<int32_t>(screen_h() / 2 - scale_r(20))};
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

static void draw_eyes(lv_layer_t *ctx) {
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

// ---- the bell: hangs from the middle of the upper edge
static constexpr int BELL_W = 120, BELL_H = 152;  // of the drawing, with its rope
static constexpr int RINGING = 5 * SECOND, SWING = 40;  // steps
static constexpr float SWINGS_TO = 0.5f;            // to either side

static float bell_px() { return scale_r(130) / static_cast<float>(BELL_H); }
static float bell_angle(float step) {
  const float strength = std::clamp(std::min(step, RINGING - step) / 25.0f, 0.0f, 1.0f);
  return SWINGS_TO * strength * std::sin(step * 6.2832f / SWING);
}
// it comes down at first, and goes up again
static float bell_top() {
  const float in = std::clamp(std::min(steps, RINGING - steps) / 10.0f, 0.0f, 1.0f);
  return -(1 - in) * (BELL_H + 16) * bell_px();
}

static void paint_bell() {
  constexpr float MID = BELL_W / 2.0f, CROWN = 40, RIM = 138;
  constexpr int FINE = 10;  // the points are whole numbers
  Brush brush(BELL_W * FINE, BELL_H * FINE, bell_px() / FINE);
  const auto at = [](float x, float y) {
    return BenchyShape::Point{static_cast<int16_t>(x * FINE), static_cast<int16_t>(y * FINE)};
  };
  brush.line(at(MID, 0), at(MID, CROWN), 4 * FINE);
  brush.apply(0x8C96A0);
  // what is between two parts of its half width, -1 to 1
  const auto strip = [&](float from, float to, uint32_t colour) {
    std::vector<BenchyShape::Point> points;
    const auto half = [](float t) {
      const float dome = 1 - std::min(t / 0.38f, 1.0f);
      return 29 * std::sqrt(1 - dome * dome) + 21 * std::pow(std::max(0.0f, (t - 0.4f) / 0.6f), 2.2f);
    };
    for (int i = 0; i <= 40; i++) {
      points.push_back(at(MID + to * half(i / 40.0f), CROWN + (RIM - CROWN) * i / 40.0f));
    }
    for (int i = 40; i >= 0; i--) {
      points.push_back(at(MID + from * half(i / 40.0f), CROWN + (RIM - CROWN) * i / 40.0f));
    }
    brush.fill(points);
    brush.apply(colour);
  };
  strip(-1, 1, 0xF4B223);
  strip(0.5f, 1, 0xD18F12);
  strip(-0.72f, -0.42f, 0xFFE08A);
  brush.line(at(MID - 50, RIM), at(MID + 50, RIM), 11 * FINE);
  brush.apply(0xE09E18);
  brush.line(at(MID, CROWN - 2), at(MID, CROWN - 2), 14 * FINE);
  brush.apply(0xD18F12);
}

static lv_area_t bell_area() {
  const float reach = (BELL_H * std::sin(SWINGS_TO) + BELL_W / 2.0f + 8) * bell_px();
  return {static_cast<int32_t>(screen_w() / 2 - reach), 0, static_cast<int32_t>(screen_w() / 2 + reach),
          static_cast<int32_t>((BELL_H + 16) * bell_px())};
}

static bool step_bell() {
  redraw(bell_area());
  return ++steps < RINGING;
}

static void draw_bell(lv_layer_t *ctx) {
  const float px = bell_px(), mid = screen_w() / 2.0f, top = bell_top();
  // the clapper is behind it, and late
  const float hangs = 1.15f * bell_angle(std::max(0, steps - 4));
  lv_draw_rect_dsc_t ball;
  lv_draw_rect_dsc_init(&ball);
  ball.radius = LV_RADIUS_CIRCLE;
  ball.bg_color = lv_color_hex(0x9A6A10);
  const float down = (BELL_H - 7) * px;
  const lv_area_t at = around(mid + down * std::sin(hangs), top + down * std::cos(hangs), 10 * px, 10 * px);
  lv_draw_rect(ctx, &ball, &at);

  lv_draw_image_dsc_t picture;
  lv_draw_image_dsc_init(&picture);
  picture.src = &painted;
  picture.rotation = static_cast<int32_t>(std::lround(-bell_angle(steps) * 572.958f));  // in 0.1 degrees
  picture.pivot = {painted.header.w / 2, 0};
  const int32_t x = static_cast<int32_t>(mid) - painted.header.w / 2, y = static_cast<int32_t>(top);
  const lv_area_t area = {x, y, x + painted.header.w - 1, y + painted.header.h - 1};
  lv_draw_image(ctx, &picture, &area);

  // on the side it has just left, which is empty
  const int since = (steps + SWING / 4) % (SWING / 2);
  if (steps >= SWING / 4 && steps < RINGING - SWING / 4 && since < 13) {
    const bool right = bell_angle(steps - since) > 0;
    const lv_font_t *font = scale_font(20);
    const int32_t height = lv_font_get_line_height(font);
    const int32_t text_x = static_cast<int32_t>(mid) + (right ? -1 : 1) * scale_r(68);
    const int32_t text_y = static_cast<int32_t>(0.6f * BELL_H * px) - since * scale_r(1);
    draw_text(ctx, {text_x - scale_r(40), text_y, text_x + scale_r(40), text_y + height}, right ? "Ding!" : "Dong!",
              font, lv_color_hex(0xFFD45E), LV_TEXT_ALIGN_CENTER);
  }
}

// ----
static void draw(lv_event_t *e) {
  lv_layer_t *ctx = lv_event_get_layer(e);
  switch (show) {
    case CONFETTI: draw_confetti(ctx); break;
    case BENCHY: draw_benchy(ctx); break;
    case SPAGHETTI: draw_spaghetti(ctx); break;
    case EYES: draw_eyes(ctx); break;
    case BELL: draw_bell(ctx); break;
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
  lv_obj_set_clickable(stage, false);
  lv_obj_set_scrollable(stage, false);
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

void benchy() {
  start(BENCHY);
  paint_boat();
}

void spaghetti() {
  start(SPAGHETTI);
  for (int i = 0; i < 14; i++) {
    noodles.push_back({{static_cast<int32_t>(screen_w() * between(0.1f, 0.9f)),
                        static_cast<int32_t>(screen_h() * between(0.1f, 0.9f))}});
    headings.push_back(between(0, 6.28f));
  }
}

void eyes() {
  start(EYES);
  look = {static_cast<int32_t>(screen_w() / 2), static_cast<int32_t>(screen_h())};
  pieces.resize(2);
}

void bell() {
  start(BELL);
  paint_bell();
}

bool showing() { return show != NOTHING; }

void step() {
  const bool more = show == CONFETTI ? step_confetti() : show == BENCHY ? step_benchy()
                    : show == SPAGHETTI ? step_spaghetti() : show == BELL ? step_bell() : show == EYES && step_eyes();
  if (!more) {
    stop();
  }
}

void stop() {
  show = NOTHING;
  if (timer != nullptr) {
    lv_timer_delete(timer);
    timer = nullptr;
  }
  if (stage != nullptr) {
    lv_obj_delete_async(stage);  // it may be this one's own touch
    stage = nullptr;
  }
  pieces.clear();
  noodles.clear();
  headings.clear();
  if (!paint.empty()) {
    lv_image_cache_drop(&painted);
    paint = {};
  }
}

}  // namespace Party
