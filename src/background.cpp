#include "background.h"
#include "draw.h"

#include "theme.h"
#include "utils.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace Background {

enum { AUTO, NONE, BUBBLES, SNOW, STARS, RAIN, HEARTS, PUMPKINS, FIREWORKS, HAPPY, EGGS };

// Fewer than LVGL's 32 areas to redraw: one more and it draws the whole screen.
const Style STYLES[11] = {
  {"auto", "Auto", 0, 0},
  {"none", "Off", 0, 0},
  {"bubbles", "Bubbles", 8, 120},
  {"snow", "Snow", 16, 100},
  {"stars", "Stars", 20, 250},
  {"rain", "Rain", 12, 70},
  {"hearts", "Hearts", 8, 120},
  {"pumpkins", "Pumpkins", 6, 120},
  {"fireworks", "Fireworks", 4, 80},
  {"happy", "Happy", 7, 120},
  {"eggs", "Eggs", 7, 120},
};

struct Particle {
  float x, y;     // its middle, as shares of the screen
  int size;       // half its width, or a raindrop's length, on the 480x272 baseline
  float seconds;  // to cross the screen, or for a star to go dim and bright again
  float phase;    // a star's brightness goes round with it; how far a rocket is
  int popped;     // steps since a finger burst it; what a rocket has in it
};
static std::vector<Particle> particles;
static int chosen = NONE;
static int current = NONE;  // chosen, or what the day makes of AUTO
static int year = 0;
static int month = 0;
static int day = 0;
static bool printing = false;
static bool pause_in_print = true;
static bool asleep = false;
static int saver = -1;  // the screensaver's style while it is up
static lv_timer_t *timer = nullptr;

// drifting up, and burst by a finger
static bool rises() {
  return current == BUBBLES || current == HEARTS || current == PUMPKINS || current == HAPPY || current == EGGS;
}

static float between(float low, float high) {
  return low + (high - low) * lv_rand(0, 1000) / 1000.0f;
}

// right of the sidebar
static float any_x() { return between(saver < 0 ? 0.12f : 0, 1); }

// Each rocket well away from the last few.
static float next_x() {
  static float at = 0.4f;
  at = std::fmod(at + 0.618f, 1.0f);
  return 0.2f + 0.72f * at;
}

static Particle create(int index) {
  Particle p = {any_x(), (index + between(0, 1)) / STYLES[current].count, 0, 0, between(0, 6.28f), 0};
  const float depth = between(0, 1);  // the near ones are larger and faster
  switch (current) {
    case BUBBLES:
    case HEARTS:
    case PUMPKINS:
    case HAPPY:
    case EGGS:
      p.size = 7 + static_cast<int>(depth * 11);
      p.seconds = 58 - depth * 30;
      break;
    case SNOW:
      p.size = 1 + static_cast<int>(depth * 2.5f);
      p.seconds = 34 - depth * 16;
      break;
    case FIREWORKS:
      // where it goes off, and how wide
      p.x = next_x();
      p.y = between(0.18f, 0.55f);
      p.size = 34 + static_cast<int>(depth * 20);
      p.seconds = between(3.2f, 4.6f);
      p.phase = 0;
      p.popped = lv_rand(0, 9999);
      break;
    case STARS:
      p.size = depth > 0.7f ? 2 : 1;
      p.seconds = between(4, 9);
      break;
    default:
      p.size = 7 + static_cast<int>(depth * 7);
      p.seconds = 7 - depth * 2.5f;
      break;
  }
  return p;
}

static lv_area_t area_of(const Particle &p) {
  const int half_h = Theme::scale_r(p.size);
  const int half_w = current == RAIN ? 1 : half_h;
  const float sway = rises() ? 0.015f : current == SNOW ? 0.02f : 0;
  const float x = p.x + sway * std::sin(p.y * 12 + p.phase);
  const int cx = static_cast<int>(x * lv_display_get_horizontal_resolution(nullptr));
  // from just outside one edge to just outside the other
  const int cy = static_cast<int>(p.y * (lv_display_get_vertical_resolution(nullptr) + 2 * half_h)) - half_h;
  return {static_cast<int32_t>(cx - half_w), static_cast<int32_t>(cy - half_h),
          static_cast<int32_t>(cx + half_w), static_cast<int32_t>(cy + half_h)};
}

// how much of its colour shows over the page's
static lv_opa_t strength(const Particle &p) {
  switch (current) {
    case BUBBLES:
      return LV_OPA_30;
    case PUMPKINS:
    case EGGS:
      return LV_OPA_70;
    case STARS:
      // in steps, so that a star is only drawn again when it has changed
      return static_cast<lv_opa_t>(40 + 24 * static_cast<int>(4 * (1 + std::sin(p.phase))));
    default:
      return LV_OPA_50;
  }
}

// Bubbles burst under a finger, wherever it lands: whatever is there still gets
// the tap.
static void burst_touched() {
  lv_indev_t *indev = lv_indev_get_next(nullptr);
  if (indev == nullptr || lv_display_get_inactive_time(nullptr) > static_cast<uint32_t>(STYLES[current].step_ms) + 30) {
    return;
  }
  lv_point_t point;
  lv_indev_get_point(indev, &point);
  for (Particle &p : particles) {
    const lv_area_t area = area_of(p);
    if (p.popped == 0 && lv_area_is_point_on(&area, &point, 0)) {
      p.popped = 1;
    }
  }
}

// what a burst bubble's ring covers
static lv_area_t burst_area(const Particle &p) {
  lv_area_t area = area_of(p);
  const int grown = lv_area_get_width(&area) * p.popped / 8;
  lv_area_increase(&area, grown, grown);
  return area;
}

// A rocket climbs for the first part of its time, and then goes off.
static constexpr float CLIMB = 0.3f;

// What is in it. From SMILE on they are pictures.
enum Shell { PEONY, WILLOW, RING, CRACKLE, PALM, SPIRAL, SPLIT, SMILE, HEART, STAR, BENCHY, YEAR };

static Shell shell_of(const Particle &p) {
  static constexpr Shell SHELLS[] = {PEONY, PEONY, PEONY, WILLOW, WILLOW, RING, RING, CRACKLE, CRACKLE, PALM,
                                     PALM, SPIRAL, SPIRAL, SPLIT, SPLIT, SMILE, HEART, STAR, BENCHY, YEAR};
  const Shell shell = SHELLS[p.popped / 10 % 20];
  return shell == YEAR && year == 0 ? HEART : shell;  // the clock is not right yet
}

// 0 to 1, the same for a spark every time it is drawn
static float chance(int rocket, int spark) {
  uint32_t mixed = static_cast<uint32_t>(rocket) * 73856093u ^ static_cast<uint32_t>(spark) * 19349663u;
  mixed = (mixed ^ (mixed >> 13)) * 0x5BD1E995u;
  return ((mixed ^ (mixed >> 15)) & 1023) / 1023.0f;
}

// How far the sparks are, of all the way: fast, then hanging in the air.
static float flown(float burst) {
  const float left = 1 - std::clamp(burst, 0.0f, 1.0f);
  return 1 - left * left * left;
}

// and how far they have come down
static float fallen(const Particle &p, float burst) {
  const Shell shell = shell_of(p);
  return burst * burst * (shell == WILLOW ? 0.75f : shell == PALM ? 0.5f : shell >= SMILE ? 0.1f : 0.3f);
}

static float burst_of(const Particle &p) { return (p.phase - CLIMB) / (1 - CLIMB); }

static constexpr float FLASH = 0.4f;  // its radius, of the sparks' way

static lv_point_t rocket_at(const Particle &p) {
  const float left = 1 - std::min(1.0f, p.phase / CLIMB);
  const float climbed = 1 - left * left;
  return {static_cast<int32_t>(p.x * lv_display_get_horizontal_resolution(nullptr)),
          static_cast<int32_t>((1 - (1 - p.y) * climbed) * lv_display_get_vertical_resolution(nullptr))};
}

static lv_area_t rocket_area(const Particle &p) {
  const lv_point_t at = rocket_at(p);
  int32_t reach = Theme::scale_r(5);
  int32_t below = Theme::scale_r(22);  // its tail
  if (p.phase >= CLIMB) {
    const float burst = burst_of(p);
    const int32_t way = Theme::scale_r(p.size);
    reach = Theme::scale_r(4) + static_cast<int32_t>(way * std::max(FLASH, flown(burst)));
    below = reach + static_cast<int32_t>(way * fallen(p, burst));
  }
  return {at.x - reach, at.y - reach, at.x + reach, at.y + below};
}

static void step_rocket(Particle &p) {
  lv_area_t area = rocket_area(p);
  p.phase += STYLES[current].step_ms / 1000.0f / p.seconds;
  if (p.phase >= 1) {
    lv_obj_invalidate_area(lv_screen_active(), &area);  // its last sparks
    p = create(0);
    return;
  }
  const lv_area_t now = rocket_area(p);
  lv_area_join(&area, &area, &now);
  lv_obj_invalidate_area(lv_screen_active(), &area);
}

// A finger sets one off where it is, in place of the one that is furthest.
static void launch_touched() {
  static uint32_t last = 0;
  lv_indev_t *indev = lv_indev_get_next(nullptr);
  if (indev == nullptr || lv_tick_elaps(last) < 350 ||
      lv_display_get_inactive_time(nullptr) > static_cast<uint32_t>(STYLES[current].step_ms) + 30) {
    return;
  }
  last = lv_tick_get();
  lv_point_t point;
  lv_indev_get_point(indev, &point);
  Particle &p = *std::max_element(particles.begin(), particles.end(),
                                  [](const Particle &a, const Particle &b) { return a.phase < b.phase; });
  const lv_area_t before = rocket_area(p);
  lv_obj_invalidate_area(lv_screen_active(), &before);
  p = create(0);
  p.x = static_cast<float>(point.x) / lv_display_get_horizontal_resolution(nullptr);
  p.y = static_cast<float>(point.y) / lv_display_get_vertical_resolution(nullptr);
  p.phase = CLIMB;
}

static void step(lv_timer_t *) {
  if (current == FIREWORKS) {
    launch_touched();
    std::for_each(particles.begin(), particles.end(), step_rocket);
    return;
  }
  if (rises()) {
    burst_touched();
  }
  const float seconds = STYLES[current].step_ms / 1000.0f;
  for (Particle &p : particles) {
    if (p.popped > 0) {
      lv_area_t burst = burst_area(p);
      if (++p.popped > 4) {
        p.popped = 0;
        p.y = 1;
        p.x = any_x();
      } else {
        burst = burst_area(p);  // the larger one
      }
      lv_obj_invalidate_area(lv_screen_active(), &burst);
      continue;
    }
    lv_area_t area = area_of(p);
    if (current == STARS) {
      const lv_opa_t before = strength(p);
      p.phase = std::fmod(p.phase + 6.28f * seconds / p.seconds, 6.28f);
      if (strength(p) != before) {
        lv_obj_invalidate_area(lv_screen_active(), &area);
      }
      continue;
    }
    p.y += (rises() ? -seconds : seconds) / p.seconds;
    if (p.y < 0 || p.y > 1) {
      p.y = p.y < 0 ? 1 : 0;
      p.x = any_x();
    } else {
      const lv_area_t now = area_of(p);
      lv_area_join(&area, &area, &now);
    }
    lv_obj_invalidate_area(lv_screen_active(), &area);
  }
}

static void update() {
  const bool move = current != NONE && (saver >= 0 || !(printing && pause_in_print)) && !asleep;
  if (move && timer == nullptr) {
    timer = lv_timer_create(&step, STYLES[current].step_ms, nullptr);
  } else if (!move && timer != nullptr) {
    lv_timer_delete(timer);
    timer = nullptr;
  }
}

// what is drawn, from what was chosen and the day
static void show() {
  int now = saver >= 0 ? saver : chosen;
  if (now == AUTO) {
    // a few days of their own, snow in the winter and rain in the spring
    now = month == 2 && day == 14 ? HEARTS
          : month == 10 && day == 31 ? PUMPKINS
          : month != 0 && KUtils::is_easter(year, month, day) ? EGGS
          : (month == 12 && day == 31) || (month == 1 && day == 1) ? FIREWORKS
          : month >= 11 || month == 1 || month == 2 ? SNOW
          : month >= 3 && month <= 5 ? RAIN : NONE;
  }
  if (now == current) {
    update();
    return;
  }
  current = now;
  particles.clear();
  particles.shrink_to_fit();
  for (int i = 0; i < STYLES[current].count; i++) {
    particles.push_back(create(i));
    if (current == FIREWORKS) {
      particles.back().phase = static_cast<float>(i) / STYLES[current].count;  // not all at once
    }
  }
  if (saver < 0) {
    // the cards let a little of it through
    lv_style_t *card = &Theme::styles().row_card;
    lv_style_set_bg_opa(card, current == NONE ? LV_OPA_COVER : current == FIREWORKS ? LV_OPA_50 : LV_OPA_80);
    lv_obj_report_style_change(card);
  }
  lv_obj_invalidate(lv_screen_active());
  if (timer != nullptr && current != NONE) {
    lv_timer_set_period(timer, STYLES[current].step_ms);
  }
  update();
}

static int style_named(const std::string &name) {
  const auto found = std::find_if(std::begin(STYLES), std::end(STYLES), [&](const Style &s) { return name == s.name; });
  return found == std::end(STYLES) ? NONE : static_cast<int>(found - STYLES);
}

void set_style(const std::string &name) {
  chosen = style_named(name);
  show();
}

void set_screensaver(const char *name) {
  saver = name == nullptr ? -1 : style_named(name);
  show();
}

void set_date(int now_year, int now_month, int now_day) {
  year = now_year;
  month = now_month;
  day = now_day;
  show();
}

const char *shown() {
  return STYLES[current].name;
}

bool enabled() {
  return chosen != NONE;
}

int style() {
  return chosen;
}

void set_printing(bool value) {
  printing = value;
  update();
}

void set_pause_in_print(bool value) {
  pause_in_print = value;
  update();
}

void set_asleep(bool value) {
  asleep = value;
  update();
}

bool moving() {
  return timer != nullptr;
}

// two eyes and a smile
static void draw_face(lv_layer_t *ctx, const lv_area_t &face, lv_color_t colour) {
  const int radius = lv_area_get_width(&face) / 2;
  const lv_point_t middle = {static_cast<int32_t>(face.x1 + radius), static_cast<int32_t>(face.y1 + radius)};
  lv_draw_rect_dsc_t eye;
  lv_draw_rect_dsc_init(&eye);
  eye.radius = LV_RADIUS_CIRCLE;
  eye.bg_color = colour;
  const int size = std::max(1, radius / 8);
  for (const int side : {-1, 1}) {
    const int x = middle.x + side * radius * 2 / 5;
    const int y = middle.y - radius / 4;
    const lv_area_t area = {static_cast<int32_t>(x - size), static_cast<int32_t>(y - size),
                            static_cast<int32_t>(x + size), static_cast<int32_t>(y + size)};
    lv_draw_rect(ctx, &eye, &area);
  }
  lv_draw_arc_dsc_t smile;
  lv_draw_arc_dsc_init(&smile);
  smile.color = colour;
  smile.width = std::max(2, radius / 7);
  Draw::arc(ctx, smile, middle, radius * 3 / 5, 25, 155);
}

static lv_area_t around(int x, int y, int reach_x, int reach_y) {
  return {static_cast<int32_t>(x - reach_x), static_cast<int32_t>(y - reach_y),
          static_cast<int32_t>(x + reach_x), static_cast<int32_t>(y + reach_y)};
}

static lv_point_t point_at(float x, float y) {
  return {static_cast<int32_t>(std::lround(x)), static_cast<int32_t>(std::lround(y))};
}

// two circles over a point
static void draw_heart(lv_layer_t *ctx, const lv_area_t &area, lv_draw_rect_dsc_t *dsc) {
  const float r = lv_area_get_width(&area) / 2.0f;
  const float x = area.x1 + r, y = area.y1 + r;
  for (const int side : {-1, 1}) {
    const lv_area_t lobe = around(std::lround(x + side * 0.48f * r), std::lround(y - 0.3f * r), std::lround(0.53f * r),
                                  std::lround(0.53f * r));
    lv_draw_rect(ctx, dsc, &lobe);
  }
  const lv_point_t point[] = {point_at(x - 0.88f * r, y + 0.08f * r), point_at(x, y - 0.35f * r),
                              point_at(x + 0.88f * r, y + 0.08f * r), point_at(x, y + r)};
  Draw::quad(ctx, *dsc, point);
}

// a ribbed body with a stem, and a face cut out of it
static void draw_pumpkin(lv_layer_t *ctx, const lv_area_t &area, lv_draw_rect_dsc_t *dsc, lv_color_t page) {
  const int r = lv_area_get_width(&area) / 2;
  const int x = area.x1 + r, y = area.y1 + r;
  const lv_color_t body = dsc->bg_color;
  dsc->bg_color = lv_color_mix(lv_color_hex(0x4C9F50), page, strength({}));
  const lv_area_t stem = around(x, y - r * 3 / 4, std::max(1, r / 8), r / 4);
  dsc->radius = 0;
  lv_draw_rect(ctx, dsc, &stem);
  dsc->radius = LV_RADIUS_CIRCLE;
  dsc->bg_color = body;
  for (const int side : {-1, 1}) {
    const lv_area_t rib = around(x + side * r / 2, y + r / 6, r / 2, r * 3 / 4);
    lv_draw_rect(ctx, dsc, &rib);
  }
  dsc->bg_color = lv_color_mix(lv_color_white(), body, LV_OPA_20);
  const lv_area_t middle = around(x, y + r / 6, r / 2, r * 4 / 5);
  lv_draw_rect(ctx, dsc, &middle);
  dsc->bg_color = page;
  for (const int side : {-1, 1}) {
    const float eye = x + side * 0.4f * r;
    const lv_point_t point[] = {point_at(eye - 0.2f * r, y + 0.1f * r), point_at(eye, y - 0.25f * r),
                                point_at(eye + 0.2f * r, y + 0.1f * r)};
    Draw::triangle(ctx, *dsc, point[0], point[1], point[2]);
  }
  lv_draw_arc_dsc_t grin;
  lv_draw_arc_dsc_init(&grin);
  grin.color = page;
  grin.width = std::max(2, r / 5);
  const lv_point_t centre = {static_cast<int32_t>(x), static_cast<int32_t>(y + r / 8)};
  Draw::arc(ctx, grin, centre, r * 3 / 5, 25, 155);
}

// round below and narrower above, with a painted band
static void draw_egg(lv_layer_t *ctx, const lv_area_t &area, const Particle &p, lv_draw_rect_dsc_t *dsc, lv_color_t page) {
  static constexpr uint32_t COLOURS[] = {0xF48FB1, 0x81D4FA, 0xFFF176, 0xA5D6A7, 0xCE93D8};
  const float r = lv_area_get_width(&area) / 2.0f;
  const float x = area.x1 + r, y = area.y1 + r;
  dsc->bg_color = lv_color_mix(lv_color_hex(COLOURS[p.size % 5]), page, strength(p));
  const lv_area_t below = around(std::lround(x), std::lround(y + 0.25f * r), std::lround(0.75f * r), std::lround(0.75f * r));
  const lv_area_t above = around(std::lround(x), std::lround(y - 0.45f * r), std::lround(0.55f * r), std::lround(0.55f * r));
  lv_draw_rect(ctx, dsc, &below);
  lv_draw_rect(ctx, dsc, &above);
  const lv_point_t sides[] = {point_at(x - 0.54f * r, y - 0.5f * r), point_at(x + 0.54f * r, y - 0.5f * r),
                              point_at(x + 0.75f * r, y + 0.25f * r), point_at(x - 0.75f * r, y + 0.25f * r)};
  Draw::quad(ctx, *dsc, sides);
  dsc->bg_color = lv_color_mix(lv_color_white(), dsc->bg_color, LV_OPA_60);
  dsc->radius = 0;
  const lv_area_t band = around(std::lround(x), std::lround(y + 0.1f * r), std::lround(0.7f * r), std::max(1, static_cast<int>(0.12f * r)));
  lv_draw_rect(ctx, dsc, &band);
  dsc->radius = LV_RADIUS_CIRCLE;
}

// Where a spark goes: its way as a share of the shell's, and what colour.
struct Spark {
  float x, y;
  int colour;             // 0 the shell's, 1 the other
  float x2 = 0, y2 = 0;  // and from where it splits
};

static constexpr float ROUND = 6.2832f;
static constexpr float SPLITS = 0.35f;  // of the burst

// as many as fit evenly along lines from corner to corner
template <size_t N>
static void along(std::vector<Spark> &to, const float (&corner)[N][2], float apart, int colour) {
  for (size_t i = 0; i + 1 < N; i++) {
    const float dx = corner[i + 1][0] - corner[i][0], dy = corner[i + 1][1] - corner[i][1];
    const int steps = std::max(1, static_cast<int>(std::lround(std::hypot(dx, dy) / apart)));
    for (int k = i == 0 ? 0 : 1; k <= steps; k++) {
      to.push_back({corner[i][0] + dx * k / steps, corner[i][1] + dy * k / steps, colour});
    }
  }
}

// the year it is about to be, or has just become
static void write_year(std::vector<Spark> &to) {
  static constexpr uint16_t DIGITS[] = {0b111101101101111, 0b010110010010111, 0b111001111100111, 0b111001111001111,
                                        0b101101111001001, 0b111100111001111, 0b111100111101111, 0b111001001001001,
                                        0b111101111101111, 0b111101111001111};
  int left = month == 12 ? year + 1 : year;
  for (int place = 3; place >= 0; place--, left /= 10) {
    for (int dot = 0; dot < 15; dot++) {
      if (DIGITS[left % 10] >> (14 - dot) & 1) {
        to.push_back({(place * 4 + dot % 3 - 7) / 7.0f, (dot / 3 - 2) / 6.0f, place % 2});
      }
    }
  }
}

static void fill(std::vector<Spark> &to, const Particle &p, Shell shell) {
  const float turn = chance(p.popped, 99) * 3.14f;
  const auto ball = [&to](int count, float wide, int colours) {
    for (int i = 0; i < count; i++) {
      const float angle = i * 2.39996f, out = wide * (0.3f + 0.7f * std::sqrt((i + 0.5f) / count));
      to.push_back({std::cos(angle) * out, std::sin(angle) * out, i % 2 == 0 ? colours & 1 : colours >> 1});
    }
  };
  const auto circle = [&to](int count, float x, float y, int colour) {
    for (int i = 0; i < count; i++) {
      to.push_back({x * std::cos(i * ROUND / count), y * std::sin(i * ROUND / count), colour});
    }
  };
  switch (shell) {
    case PEONY:
    case CRACKLE:
      ball(24, 1, 2);
      break;
    case WILLOW:
      for (int i = 0; i < 16; i++) {
        const float angle = (i + chance(p.popped, i)) * ROUND / 16, out = 0.5f + 0.5f * chance(p.popped, i + 50);
        to.push_back({std::cos(angle) * out, std::sin(angle) * out, 0});
      }
      break;
    case RING:  // tilted, around a small ball
      circle(18, 1, 0.4f, 0);
      for (Spark &spark : to) {
        const float x = spark.x, y = spark.y;
        spark.x = x * std::cos(turn) - y * std::sin(turn);
        spark.y = x * std::sin(turn) + y * std::cos(turn);
      }
      ball(8, 0.4f, 3);
      break;
    case PALM:
      for (int i = 0; i < 8; i++) {
        const float angle = turn + (i + 0.4f * chance(p.popped, i)) * ROUND / 8;
        to.push_back({std::cos(angle), std::sin(angle), 0});
      }
      break;
    case SPIRAL:
      for (int i = 0; i < 24; i++) {
        const float out = (i / 3 + 1) / 8.0f, angle = turn + i % 3 * ROUND / 3 + out * 2.6f;
        to.push_back({std::cos(angle) * out, std::sin(angle) * out, i % 3 == 0});
      }
      break;
    case SPLIT:
      for (int i = 0; i < 36; i++) {
        const float angle = turn + i / 6 * ROUND / 6, small = turn + i % 6 * ROUND / 6;
        to.push_back({0.65f * std::cos(angle), 0.65f * std::sin(angle), i / 6 % 2, 0.35f * std::cos(small), 0.35f * std::sin(small)});
      }
      break;
    case SMILE:
      circle(16, 1, 1, 0);
      to.push_back({-0.35f, -0.3f, 0});
      to.push_back({0.35f, -0.3f, 0});
      for (int i = 0; i < 5; i++) {
        const float angle = (25 + i * 32.5f) * ROUND / 360;
        to.push_back({0.6f * std::cos(angle), 0.6f * std::sin(angle), 0});
      }
      break;
    case HEART:
      for (int i = 0; i < 24; i++) {
        const float a = i * ROUND / 24;
        to.push_back({std::pow(std::sin(a), 3.0f),
                      -(13 * std::cos(a) - 5 * std::cos(2 * a) - 2 * std::cos(3 * a) - std::cos(4 * a)) / 16, 0});
      }
      break;
    case STAR: {
      float corner[11][2];
      for (int i = 0; i < 11; i++) {
        const float out = i % 2 == 0 ? 1 : 0.42f, a = (i / 10.0f - 0.25f) * ROUND;
        corner[i][0] = out * std::cos(a);
        corner[i][1] = out * std::sin(a);
      }
      along(to, corner, 0.24f, 0);
      break;
    }
    case BENCHY: {
      static constexpr float HULL[][2] = {{-0.9f, 0.1f}, {-0.75f, 0.7f}, {0.6f, 0.7f}, {1, -0.1f}, {0.3f, 0.1f}, {-0.9f, 0.1f}};
      static constexpr float CABIN[][2] = {{-0.5f, 0.1f}, {-0.5f, -0.5f}, {0.15f, -0.5f}, {0.25f, 0.1f}};
      static constexpr float CHIMNEY[][2] = {{-0.25f, -0.5f}, {-0.25f, -0.9f}};
      along(to, HULL, 0.24f, 0);
      along(to, CABIN, 0.22f, 1);
      along(to, CHIMNEY, 0.2f, 1);
      break;
    }
    case YEAR:
      write_year(to);
      break;
  }
}

static void draw_rocket(lv_layer_t *ctx, const Particle &p, lv_draw_rect_dsc_t *dsc, lv_color_t page) {
  static constexpr uint32_t COLOURS[] = {0xFFC107, 0xFF4081, 0x69F0AE, 0x40C4FF, 0xB388FF, 0xFF6E40};
  static constexpr uint32_t GOLD = 0xFFB74D;
  const Shell shell = shell_of(p);
  const lv_color_t colour = lv_color_hex(shell == WILLOW ? GOLD : shell == SMILE || shell == STAR ? COLOURS[0]
                                         : shell == HEART ? COLOURS[1] : COLOURS[p.popped % 6]);
  const lv_color_t other = lv_color_hex(COLOURS[(p.popped % 6 + 1 + p.popped / 200 % 5) % 6]);
  // white hot, which would not show on a light page
  const lv_color_t hot = lv_color_brightness(page) < 128 ? lv_color_mix(lv_color_white(), colour, LV_OPA_70) : colour;
  const lv_point_t at = rocket_at(p);
  lv_draw_line_dsc_t tail;
  lv_draw_line_dsc_init(&tail);
  tail.width = std::max<int32_t>(1, Theme::scale_r(3) / 2);
  if (p.phase < CLIMB) {
    // sparks fall out behind it
    tail.color = lv_color_mix(lv_color_hex(GOLD), page, LV_OPA_50);
    Draw::line(ctx, tail, at, {at.x, at.y + Theme::scale_r(12)});
    dsc->bg_color = tail.color;
    const int step = static_cast<int>(p.phase * 100);
    for (int i = 0; i < 3; i++) {
      const int x = at.x + static_cast<int>((chance(p.popped + step, i) - 0.5f) * Theme::scale_r(6));
      const lv_area_t dropped = around(x, at.y + Theme::scale_r(10 + 4 * i), 1, 1);
      lv_draw_rect(ctx, dsc, &dropped);
    }
    dsc->bg_color = hot;
    const lv_area_t head = around(at.x, at.y, Theme::scale_r(1), Theme::scale_r(3));
    lv_draw_rect(ctx, dsc, &head);
    return;
  }

  const float burst = burst_of(p);
  const float way = Theme::scale_r(p.size);
  if (burst < 0.08f) {
    dsc->bg_color = lv_color_mix(hot, page, LV_OPA_40);
    const lv_area_t wide = around(at.x, at.y, way * FLASH, way * FLASH);
    lv_draw_rect(ctx, dsc, &wide);
    dsc->bg_color = hot;
    const lv_area_t core = around(at.x, at.y, way * FLASH / 2, way * FLASH / 2);
    lv_draw_rect(ctx, dsc, &core);
  }
  static std::vector<Spark> sparks;  // kept, for its memory
  sparks.clear();
  fill(sparks, p, shell);
  const auto where = [&](const Spark &spark, float when) {
    when = std::max(0.0f, when);
    float x = spark.x, y = spark.y, out = flown(when);
    if (shell == SPIRAL) {  // it turns
      const float turn = 1.8f * out;
      x = spark.x * std::cos(turn) - spark.y * std::sin(turn);
      y = spark.x * std::sin(turn) + spark.y * std::cos(turn);
    } else if (shell == SPLIT) {
      const float small = when < SPLITS ? 0 : flown((when - SPLITS) / (1 - SPLITS));
      out = flown(when / SPLITS);
      return point_at(at.x + way * (out * x + small * spark.x2), at.y + way * (out * y + small * spark.y2 + fallen(p, when)));
    }
    return point_at(at.x + way * out * x, at.y + way * (out * y + fallen(p, when)));
  };
  const bool picture = shell >= SMILE;
  const bool glitter = shell == CRACKLE && burst > 0.4f;
  const lv_opa_t shows = static_cast<lv_opa_t>(255 * std::min(1.0f, (picture ? 3 : 2.2f) * (1 - burst)));
  int size = burst < 0.6f || picture ? std::max<int32_t>(1, Theme::scale_r(3) / 2) : 1;
  if (shell == PALM) {
    tail.width = Theme::scale_r(3);
    size = Theme::scale_r(2);
  }
  const float behind = shell == WILLOW || shell == PALM ? 0.16f : 0.1f;
  const int flicker = static_cast<int>(burst * 40);
  // the six that have not split yet are on top of each other
  const size_t every = shell == SPLIT && burst < SPLITS ? 6 : 1;
  for (size_t i = 0; i < sparks.size(); i += every) {
    const Spark &spark = sparks[i];
    if (glitter && chance(p.popped + flicker, i) < 0.5f) {
      continue;
    }
    // half of a ball changes its colour on the way
    const lv_color_t own = spark.colour == 1 && (shell != PEONY || burst > 0.3f) ? other : colour;
    const lv_color_t lit = burst < 0.15f || glitter ? hot : own;
    const lv_point_t to = where(spark, burst);
    if (!picture && !glitter) {
      // a trail in two parts, the older one dimmer
      const lv_point_t middle = where(spark, burst - behind);
      tail.color = lv_color_mix(own, page, shows / 4);
      Draw::line(ctx, tail, where(spark, burst - 2 * behind), middle);
      tail.color = lv_color_mix(own, page, shows / 5 * 3);
      Draw::line(ctx, tail, middle, to);
    }
    dsc->bg_color = lv_color_mix(lit, page, shows);
    const lv_area_t dot = around(to.x, to.y, size, size);
    lv_draw_rect(ctx, dsc, &dot);
  }
}

static void draw(lv_event_t *e) {
  if (current == NONE) {
    return;
  }
  lv_layer_t *ctx = lv_event_get_layer(e);
  const lv_color_t page = Theme::col(Theme::BG);
  // snow and stars are white, which would not show on a light page
  const bool white = (current == SNOW || current == STARS) && lv_color_brightness(page) < 128;
  const lv_color_t colour = current == HAPPY ? Theme::col(Theme::WARNING) :
                            current == HEARTS ? lv_color_hex(0xE5366F) :
                            current == PUMPKINS ? lv_color_hex(0xF07F1B) : white ? Theme::col(Theme::TEXT) : Theme::theme_primary();
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  for (const Particle &p : particles) {
    if (current == FIREWORKS) {
      const lv_area_t area = rocket_area(p);
      if (lv_area_is_on(&area, &ctx->_clip_area)) {
        draw_rocket(ctx, p, &dsc, page);
      }
      continue;
    }
    if (p.popped > 0) {
      const lv_area_t burst = burst_area(p);
      lv_draw_rect_dsc_t ring;
      lv_draw_rect_dsc_init(&ring);
      ring.radius = LV_RADIUS_CIRCLE;
      ring.bg_opa = LV_OPA_TRANSP;
      ring.border_width = std::max(1, 5 - p.popped);
      ring.border_color = lv_color_mix(colour, page, 200 / p.popped);
      lv_draw_rect(ctx, &ring, &burst);
      continue;
    }
    const lv_area_t area = area_of(p);
    if (lv_area_is_on(&area, &ctx->_clip_area)) {
      dsc.bg_color = lv_color_mix(colour, page, strength(p));
      if (current == HEARTS) {
        draw_heart(ctx, area, &dsc);
      } else if (current == PUMPKINS) {
        draw_pumpkin(ctx, area, &dsc, page);
      } else if (current == EGGS) {
        draw_egg(ctx, area, p, &dsc, page);
      } else {
        lv_draw_rect(ctx, &dsc, &area);
        if (current == HAPPY) {
          draw_face(ctx, area, page);
        }
      }
    }
  }
}

void add_page(lv_obj_t *page) {
  lv_obj_add_event_cb(page, &draw, LV_EVENT_DRAW_MAIN_END, nullptr);
}

}  // namespace Background
