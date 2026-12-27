#include "theme.h"
#include "draw.h"
#include "tabs.h"
#include "android_app.h"
#include "background.h"

#include <unistd.h>
#include <vector>
#include <fmt/format.h>
#include "config.h"
#include "first_config.h"
#include "logger.h"
#include "icons.h"

#include <algorithm>
#include <iterator>
#include <cstdlib>

#ifndef COSMOS
LV_FONT_DECLARE(lang_accents_12);
LV_FONT_DECLARE(lang_accents_14);
LV_FONT_DECLARE(lang_accents_16);
LV_FONT_DECLARE(lang_accents_18);
LV_FONT_DECLARE(lang_accents_20);
LV_FONT_DECLARE(lang_accents_22);
LV_FONT_DECLARE(lang_accents_24);
LV_FONT_DECLARE(lang_accents_26);
LV_FONT_DECLARE(lang_accents_28);
#endif

LV_FONT_DECLARE(montserrat_extended_12);
LV_FONT_DECLARE(montserrat_extended_14);
LV_FONT_DECLARE(montserrat_extended_16);
LV_FONT_DECLARE(montserrat_extended_18);
LV_FONT_DECLARE(montserrat_extended_20);
LV_FONT_DECLARE(montserrat_extended_22);
LV_FONT_DECLARE(montserrat_extended_24);
LV_FONT_DECLARE(montserrat_extended_26);
LV_FONT_DECLARE(montserrat_extended_28);

LV_FONT_DECLARE(digits_40);

namespace Theme {

namespace {

// a heater that is on: warm, whatever accent the user picked
constexpr uint32_t HEAT_RGB = 0xB4683C;

int knob_pad() { return scale_r(4); }  // the knob is the track's height plus this each side

// LVGL's default theme darkens a pressed button with a colour filter and never
// touches a plain object, so a tappable card has to borrow the same filter to
// react the same way. Same callback, same opacity: one press look everywhere.
lv_color_t darken_filter_cb(const lv_color_filter_dsc_t *f, lv_color_t c, lv_opa_t opa) {
  LV_UNUSED(f);
  return lv_color_darken(c, opa);
}

}  // namespace

// happyscreen.cfg is the one place the palette is spelled out. A colour that is
// missing or unreadable is the one of the happyscreen.cfg in the program.
std::string cfg_hex(const char *key) {
  const auto s = Config::get_instance()->get<std::string>(std::string("/theme/") + key);
  char *end = NULL;
  std::strtoul(s.c_str(), &end, 16);
  if (end != s.c_str() && *end == '\0') {
    return s;
  }
  if (!s.empty()) {
    LOG_ERROR("[theme] {}: '{}' is not a hex colour like 0x2196F3", key, s);
  }
#ifdef GUPPY_BOOTSTRAP
  return "";  // has a palette of its own, set_palette()
#else
  return FirstConfig::default_value(key);
#endif
}

lv_color_t cfg_col(const char *key) { return lv_color_hex(std::strtoul(cfg_hex(key).c_str(), NULL, 16)); }

namespace {
lv_color_t cache[COLOUR_COUNT];
bool ready = false;
}  // namespace

void set_palette(const lv_color_t (&palette)[COLOUR_COUNT]) {
  std::copy(std::begin(palette), std::end(palette), cache);
  ready = true;
}

lv_color_t col(Colour c) {
  if (!ready) {
    // Every role is a [theme] key in happyscreen.cfg: <name>_colour.
    cache[BG]         = cfg_col("bg_colour");
    cache[SURFACE]    = cfg_col("surface_colour");
    cache[RAISED]     = cfg_col("raised_colour");
    cache[BORDER]     = cfg_col("border_colour");
    cache[BORDER_DIM] = cfg_col("border_dim_colour");
    cache[TEXT]       = cfg_col("text_colour");
    cache[TEXT_DIM]   = cfg_col("text_dim_colour");
    cache[ICON]       = cfg_col("icon_colour");
    cache[DISABLED]   = cfg_col("disabled_colour");
    cache[ON_PRIMARY] = cfg_col("on_primary_colour");
    cache[DANGER]     = cfg_col("danger_colour");
    cache[WARNING]    = cfg_col("warning_colour");
    cache[SUCCESS]    = cfg_col("success_colour");
    cache[INFO]       = cfg_col("info_colour");
    // [theme] is the dark look; this is the light one
    const auto mode = Config::get_instance()->get<std::string>("/theme/mode", "dark");
    if (mode == "light") {
      static const uint32_t LIGHT[COLOUR_COUNT] = {
        0xE9EDF1, 0xFFFFFF, 0xD5DCE3, 0xCBD3DB, 0xB4BEC8,  // page, surface, raised, borders
        0x1E2429, 0x5B6670, 0x2C343B, 0xA0AAB3, 0x1E2429,  // text, dim, icon, disabled, on primary
        0xC62828, 0xC98A0B, 0x3F9A2C, 0x1565C0,            // danger, warning, success, info
      };
      std::transform(std::begin(LIGHT), std::end(LIGHT), cache, [](uint32_t rgb) { return lv_color_hex(rgb); });
    }
    ready = true;
  }
  return cache[c];
}

lv_color_t theme_primary() { return lv_theme_get_color_primary(lv_screen_active()); }
lv_color_t theme_secondary() { return lv_theme_get_color_secondary(lv_screen_active()); }
bool is_light() { return lv_color_brightness(col(BG)) > 128; }
lv_color_t heat_colour() { return lv_color_hex(HEAT_RGB); }

namespace {
lv_color_t lit(lv_color_t c) { return lv_color_lighten(c, 28); }
lv_color_t shaded(lv_color_t c) { return lv_color_darken(c, is_light() ? 16 : 56); }
// the fill that TEXT and ICON read on
lv_color_t toned(lv_color_t c) {
  const int level = lv_color_brightness(c);
  if (is_light()) {
    return level < 170 ? lv_color_mix(c, lv_color_white(), 140) : c;
  }
  return level > 170 ? lv_color_mix(c, lv_color_black(), 170) : c;
}
}  // namespace

bool gradients() {
  static const bool on = Config::get_instance()->get<bool>("/ui/gradients", true);
  return on;
}

void paint(lv_style_t *style, lv_color_t c) {
  c = toned(c);
  lv_style_set_bg_color(style, gradients() ? lit(c) : c);
  lv_style_set_bg_grad_color(style, shaded(c));
  lv_style_set_bg_grad_dir(style, gradients() ? LV_GRAD_DIR_VER : LV_GRAD_DIR_NONE);
}

void paint(lv_obj_t *obj, lv_color_t c, lv_style_selector_t selector) {
  // nothing is written on the filled part of a bar
  paint_exact(obj, lv_obj_style_get_selector_part(selector) == LV_PART_INDICATOR ? c : toned(c), selector);
}

void paint_exact(lv_obj_t *obj, lv_color_t c, lv_style_selector_t selector) {
  lv_obj_set_style_bg_color(obj, gradients() ? lit(c) : c, selector);
  lv_obj_set_style_bg_grad_color(obj, shaded(c), selector);
  lv_obj_set_style_bg_grad_dir(obj, gradients() ? LV_GRAD_DIR_VER : LV_GRAD_DIR_NONE, selector);
}

const lv_font_t *figure_font() {
#ifndef __ANDROID__  // it has every size
  if (scale_r(24) >= 40) {
    return &digits_40;
  }
#endif
  return scale_font(24);
}

bool tall() { return lv_display_get_physical_vertical_resolution(NULL) > lv_display_get_physical_horizontal_resolution(NULL); }

// The design is 480x272. Upright it is that on its side, so that a panel has the
// same sizes whichever way it hangs; there is one scale then, as nothing is laid
// out to the design's own width and height.
int scale_w(int px) { return tall() ? scale_r(px) : px * lv_display_get_physical_horizontal_resolution(NULL) / 480; }
int scale_h(int px) { return tall() ? scale_r(px) : px * lv_display_get_physical_vertical_resolution(NULL) / 272; }
int scale_r(int px) {
  const int across = lv_display_get_physical_horizontal_resolution(NULL), down = lv_display_get_physical_vertical_resolution(NULL);
  return std::min(px * std::max(across, down) / 480, px * std::min(across, down) / 272);
}

struct SizedFont {
  int size;
  lv_font_t font;
  lv_font_t cyrillic;
  lv_font_t language{};  // between the two before and the accents, when loaded
};

#ifdef __ANDROID__
// A phone's screen has many more pixels than a printer's: sizes up to a large
// tablet's, drawn by the app, each with all the letters there are.
static std::vector<SizedFont> &text_fonts() {
  static std::vector<SizedFont> fonts = [] {
    std::vector<SizedFont> sizes;
    for (int px = 12; px <= 256; px += std::max(1, px / 20)) {
      sizes.push_back({px, *AndroidApp::text_font(px), {}});
    }
    return sizes;
  }();
  return fonts;
}

void load_language_font(const std::string &, const std::string &) {}
#else
// Every built-in size, smallest first. LVGL's fonts stop at ASCII: each falls
// back to its Cyrillic letters, and those to the accented Latin ones.
static std::vector<SizedFont> &text_fonts() {
#ifdef COSMOS
#define LANG_FONT(size) lv_font_montserrat_##size, montserrat_extended_##size  // English only: no accents
#else
  const auto with_accents = [](lv_font_t cyrillic, const lv_font_t &accents) {
    cyrillic.fallback = &accents;
    return cyrillic;
  };
#define LANG_FONT(size) lv_font_montserrat_##size, with_accents(montserrat_extended_##size, lang_accents_##size)
#endif
  static std::vector<SizedFont> fonts = [&] {
    std::vector<SizedFont> built = {
        {12, LANG_FONT(12)},
        {14, LANG_FONT(14)},
        {16, LANG_FONT(16)},
        {18, LANG_FONT(18)},
        {20, LANG_FONT(20)},
        {22, LANG_FONT(22)},
        {24, LANG_FONT(24)},
        {26, LANG_FONT(26)},
        {28, LANG_FONT(28)},
    };
    for (SizedFont &f : built) {
      f.font.fallback = &f.cyrillic;
    }
    return built;  // moved: the fonts stay where they are
  }();
  return fonts;
}

#ifndef COSMOS
void load_language_font(const std::string &dir, const std::string &code) {
  const std::string path = dir + "/" + code + "-";
  // each file stands behind its own size and the ones up to the next
  int loaded_size = 0;
  const lv_font_t *loaded = nullptr;
  for (SizedFont &f : text_fonts()) {
    const int size = f.size < 18 ? 14 : f.size < 22 ? 18 : f.size < 26 ? 22 : 26;
    if (size != loaded_size) {
      const std::string file = path + std::to_string(size) + ".bin";
      if (access(file.c_str(), R_OK) != 0) {
        return;
      }
      loaded = lv_binfont_create(("A:" + file).c_str());  // for as long as this runs
      loaded_size = size;
    }
    if (loaded == nullptr) {
      return;
    }
    f.language = *loaded;
    f.language.fallback = f.cyrillic.fallback;
    f.cyrillic.fallback = &f.language;
  }
}
#endif
#endif  // __ANDROID__

const lv_font_t *scale_font(int px) {
  const int target = scale_r(px);
  for (const auto &f : text_fonts()) {
    if (f.size >= target) {
      return &f.font;
    }
  }
  return &text_fonts().back().font;
}

// the next size down, nullptr below what can be read and for fonts of another kind
static const lv_font_t *smaller_font(const lv_font_t *font) {
  const lv_font_t *smaller = nullptr;
  for (const auto &f : text_fonts()) {
    if (&f.font == font) {
      return smaller;
    }
    if (f.size >= scale_r(8)) {
      smaller = &f.font;
    }
  }
  if (font == figure_font()) {
    return smaller;  // the figures are a size of their own, above all these
  }
  return nullptr;
}

namespace {
struct FitText {
  const lv_font_t *base = nullptr;     // what the label asked for
  const lv_font_t *applied = nullptr;  // what fit_text gave it instead
  int32_t room = 0;                 // the width that was for
  bool busy = false;
};

int32_t text_width(const char *text, const lv_font_t *font, int32_t letter_space, bool recolour) {
  lv_point_t size;
  lv_text_get_size(&size, text, font, letter_space, 0, LV_COORD_MAX,
                  recolour ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
  return size.x;
}

// Runs for every new text, width and font. It must change nothing when nothing
// did: every change asks LVGL for another layout pass, which sends these again.
void fit_text_event(lv_event_t *e) {
  auto *fit = static_cast<FitText *>(lv_event_get_user_data(e));
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_DELETE) {
    delete fit;
    return;
  }
  auto *label = lv_event_get_target_obj(e);
  if (code == LV_EVENT_REFRESH && lv_event_get_param(e) != nullptr) {
    fit->base = static_cast<const lv_font_t *>(lv_event_get_param(e));
    fit->applied = lv_obj_get_style_text_font(label, LV_PART_MAIN);
  }
  if (fit->busy || (code != LV_EVENT_REFRESH && code != LV_EVENT_SIZE_CHANGED && code != LV_EVENT_STYLE_CHANGED) ||
      lv_obj_is_hidden(label)) {
    return;
  }
  auto *parent = lv_obj_get_parent(label);
  // its own width or a share of its row, rather than that of the text
  const bool own_width = lv_obj_get_style_width(label, LV_PART_MAIN) != LV_SIZE_CONTENT ||
                         lv_obj_get_style_flex_grow(label, LV_PART_MAIN) != 0;
  int32_t room = LV_COORD_MAX;
  if (own_width) {
    room = lv_obj_get_content_width(label);
  } else if (parent->w_layout || lv_obj_get_style_width(parent, LV_PART_MAIN) != LV_SIZE_CONTENT) {  // or its grid's
    room = lv_obj_get_content_width(parent);
  }
  const lv_font_t *now = lv_obj_get_style_text_font(label, LV_PART_MAIN);
  if (room <= 0 || (code != LV_EVENT_REFRESH && room == fit->room && now == fit->applied)) {
    return;  // not laid out yet, or seen already
  }
  fit->busy = true;
  if (now != fit->applied) {
    fit->base = now;
  }
  fit->room = room;
  const bool was_cut = lv_label_get_long_mode(label) == LV_LABEL_LONG_MODE_DOTS;
  if (was_cut) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);  // puts the text behind the dots back
  }
  const char *text = lv_label_get_text(label);
  const int32_t space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);
  const bool recolour = lv_label_get_recolor(label);
  const lv_font_t *font = fit_font(text, fit->base, room, space, recolour);
  const bool cut = text_width(text, font, space, recolour) > room;
  fit->applied = font;
  if (font != now) {
    lv_obj_set_style_text_font(label, font, 0);
  }
  if (own_width) {
    // the line keeps its height, the smaller text in the middle of it
    const int32_t height = lv_font_get_line_height(fit->base);
    const int32_t pad = (height - lv_font_get_line_height(font)) / 2;
    if (lv_obj_get_style_height(label, LV_PART_MAIN) != height) {
      lv_obj_set_height(label, height);
    }
    if (lv_obj_get_style_pad_top(label, LV_PART_MAIN) != pad) {
      lv_obj_set_style_pad_top(label, pad, 0);
    }
  }
  if (own_width && cut) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
  } else if (!was_cut && lv_label_get_long_mode(label) != LV_LABEL_LONG_MODE_CLIP) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
  }
  fit->busy = false;
}
}  // namespace

const lv_font_t *fit_font(const char *text, const lv_font_t *font, int32_t width, int32_t letter_space,
                          bool recolour) {
  while (text_width(text, font, letter_space, recolour) > width) {
    const lv_font_t *next = smaller_font(font);
    if (next == nullptr) {
      break;
    }
    font = next;
  }
  return font;
}

void draw_text(lv_layer_t *ctx, const lv_area_t &area, const std::string &text, const lv_font_t *font,
                      lv_color_t colour, lv_text_align_t align) {
  if (text.empty()) {
    return;
  }
  const Draw::Clip clip(ctx, area);
  if (!clip.visible()) {
    return;
  }
  lv_draw_label_dsc_t dsc;
  lv_draw_label_dsc_init(&dsc);
  dsc.font = fit_font(text.c_str(), font, lv_area_get_width(&area));
  dsc.color = colour;
  dsc.align = align;
  dsc.flag = LV_TEXT_FLAG_EXPAND;  // cut at the edge rather than wrapped
  lv_area_t line = area;
  line.y1 += (lv_font_get_line_height(font) - lv_font_get_line_height(dsc.font)) / 2;
  dsc.text = text.c_str();
  dsc.text_local = 1;  // it is drawn later, from a copy
  lv_draw_label(ctx, &dsc, &line);
}

void draw_marker(lv_layer_t *ctx, int32_t x, int32_t y, int size, const std::string &text,
                 const lv_font_t *font, lv_color_t colour, bool hollow) {
  lv_draw_rect_dsc_t dsc;
  lv_draw_rect_dsc_init(&dsc);
  dsc.radius = LV_RADIUS_CIRCLE;
  dsc.bg_color = hollow ? col(SURFACE) : colour;
  dsc.border_color = colour;
  dsc.border_width = scale_r(1);
  const lv_area_t disc = {x, y, (int32_t)(x + size - 1), (int32_t)(y + size - 1)};
  lv_draw_rect(ctx, &dsc, &disc);
  const int32_t top = y + (size - lv_font_get_line_height(font)) / 2;
  draw_text(ctx, {x, top, disc.x2, disc.y2}, text, font, hollow ? colour : text_on(colour), LV_TEXT_ALIGN_CENTER);
}

void fill_table_width(lv_obj_t *table) {
  lv_table_set_column_count(table, 1);
  const auto fill = [](lv_event_t *e) {
    lv_table_set_column_width(lv_event_get_target_obj(e), 0, lv_obj_get_content_width(lv_event_get_target_obj(e)));
  };
  lv_obj_add_event_cb(table, fill, LV_EVENT_SIZE_CHANGED, nullptr);
  lv_table_set_column_width(table, 0, lv_obj_get_content_width(table));
}

void set_drawn_rows(lv_obj_t *table, uint16_t count) {
  const uint16_t before = lv_table_get_row_count(table);
  lv_table_set_row_count(table, count);
  for (uint16_t row = before; row < count; row++) {
    lv_table_set_cell_value(table, row, 0, "");
  }
}

static std::vector<lv_obj_t *> open_pages;  // the topmost last

static void forget_page(lv_obj_t *page) {
  open_pages.erase(std::remove(open_pages.begin(), open_pages.end(), page), open_pages.end());
}

static void page_deleted(lv_event_t *e) {
  forget_page(lv_event_get_target_obj(e));
}

void open_page(lv_obj_t *page) {
  forget_page(page);
  if (!open_pages.empty()) {
    lv_obj_set_hidden(open_pages.back(), true);
  }
  open_pages.push_back(page);
  lv_obj_remove_event_cb(page, &page_deleted);
  lv_obj_add_event_cb(page, &page_deleted, LV_EVENT_DELETE, nullptr);
  lv_obj_set_hidden(page, false);
  lv_obj_move_to_index(page, -1);
}

void close_page(lv_obj_t *page) {
  forget_page(page);
  lv_obj_set_hidden(page, true);
  lv_obj_move_to_index(page, 0);
  if (!open_pages.empty()) {
    lv_obj_set_hidden(open_pages.back(), false);
  }
}

void fit_text(lv_obj_t *label) {
  lv_obj_add_event_cb(label, fit_text_event, LV_EVENT_ALL, new FitText);
  lv_obj_send_event(label, LV_EVENT_REFRESH, nullptr);
}

void set_fit_font(lv_obj_t *label, const lv_font_t *font) {
  lv_obj_send_event(label, LV_EVENT_REFRESH, const_cast<lv_font_t *>(font));
}

int gap() {
  static const int g = scale_r(6);
  return g;
}

// The radii LVGL's default theme derives from the dpi, worked out once at the
// 480x272 baseline (dpi 90): a button is rounder than the box around it.
int border_w() { return 1; }  // a hairline stays a hairline at any size

int radius_sm() { return scale_r(7); }  // buttons, keys, tiles, swatches
int radius_md() { return scale_r(7); }  // cards, entries, key trays
int radius_lg() { return radius_md(); }  // panels, popout boxes

// a popout sits one gap in from every screen edge and pads its content by a
// gap and a half, so the whole thing follows gap()
int popout_w() { return lv_display_get_physical_horizontal_resolution(NULL) - 2 * gap(); }
int popout_max_h() { return lv_display_get_physical_vertical_resolution(NULL) - 2 * gap(); }
int popout_pad() { return gap() + gap() / 2; }
// box padding, the two borders, and 2px so integer rounding cannot wrap a row
int popout_row_w() { return popout_w() - 2 * popout_pad() - 2 * border_w() - 2; }

Styles &styles() {
  static Styles s;
  static bool ready = false;
  if (ready) {
    return s;
  }

  // Nothing here says what a press looks like -- LVGL's own theme is this
  // one's parent, so its pressed darkening and disabled greying already reach
  // every button, key and image button, and that is the feedback the UI has
  // always had.
  lv_style_init(&s.btn);
  lv_style_set_pad_all(&s.btn, 0);
  lv_style_set_shadow_width(&s.btn, 0);
  lv_style_set_radius(&s.btn, radius_sm());
  paint(&s.btn, col(RAISED));
  lv_style_set_text_color(&s.btn, col(TEXT));  // LVGL's button style sets its own
  lv_style_set_bg_opa(&s.btn, LV_OPA_COVER);
  // The fill says where the button is; it has no outline.
  lv_style_set_border_width(&s.btn, 0);
  lv_style_set_border_color(&s.btn, col(BORDER_DIM));

  lv_style_init(&s.card);
  lv_style_set_radius(&s.card, radius_md());
  paint(&s.card, col(SURFACE));
  lv_style_set_bg_opa(&s.card, LV_OPA_COVER);
  lv_style_set_border_width(&s.card, border_w());
  lv_style_set_border_color(&s.card, col(BORDER));
  lv_style_set_pad_all(&s.card, scale_r(4));

  // shared, not per-tile local writes: LVGL allocates local properties per
  // object, and there are sixty-odd tiles
  // sides stay tight so a seven-tile row fits one-word labels; top and bottom
  // follow the gap, so a roomier theme lifts the label off the edge (the icon
  // gives the room up, see ButtonContainer::fit_icon)
  lv_style_init(&s.tile);
  // The icon is fitted to the room the cell leaves, so the vertical pad only
  // keeps it off the tile's edge.
  lv_style_set_pad_hor(&s.tile, scale_r(4));
  lv_style_set_pad_ver(&s.tile, scale_r(4));
  lv_style_set_pad_row(&s.tile, scale_r(2));
  lv_style_set_radius(&s.tile, radius_md());
  lv_style_set_bg_opa(&s.tile, LV_OPA_COVER);
  paint(&s.tile, col(RAISED));

  lv_style_init(&s.tile_disabled);
  lv_style_set_bg_opa(&s.tile_disabled, LV_OPA_40);

  lv_style_init(&s.heat);
  paint(&s.heat, heat_colour());

  // A tapped card darkens, like every button: the accent is reserved for what
  // is active, and an active card says so with its border.
  static lv_color_filter_dsc_t darken;
  lv_color_filter_dsc_init(&darken, darken_filter_cb);
  lv_style_init(&s.card_pressed);
  lv_style_set_color_filter_dsc(&s.card_pressed, &darken);
  lv_style_set_color_filter_opa(&s.card_pressed, 35);

  // A list row (a fan slider, a temperature readout): a card without the
  // hairline; the page showing between two rows separates them.
  lv_style_init(&s.row_card);
  lv_style_set_radius(&s.row_card, radius_md());
  paint(&s.row_card, col(SURFACE));
  lv_style_set_bg_opa(&s.row_card, LV_OPA_COVER);
  lv_style_set_border_width(&s.row_card, 0);
  lv_style_set_pad_all(&s.row_card, gap());
  lv_style_set_pad_row(&s.row_card, 0);

  // A panel is a group of controls on one card. Flat, so the gradients on the
  // controls inside it are what stands out.
  lv_style_init(&s.panel);
  lv_style_set_radius(&s.panel, radius_lg());
  lv_style_set_bg_color(&s.panel, col(SURFACE));
  lv_style_set_bg_opa(&s.panel, LV_OPA_COVER);
  lv_style_set_border_width(&s.panel, 0);
  lv_style_set_border_color(&s.panel, col(BORDER));
  lv_style_set_pad_all(&s.panel, gap());

  lv_style_init(&s.popout);
  lv_style_set_pad_all(&s.popout, 0);
  lv_style_set_bg_color(&s.popout, lv_color_black());
  lv_style_set_bg_opa(&s.popout, LV_OPA_50);
  lv_style_set_border_width(&s.popout, 0);

  lv_style_init(&s.popout_box);
  lv_style_set_radius(&s.popout_box, radius_lg());
  lv_style_set_bg_color(&s.popout_box, col(SURFACE));
  lv_style_set_bg_opa(&s.popout_box, LV_OPA_COVER);
  lv_style_set_border_width(&s.popout_box, border_w());
  lv_style_set_border_color(&s.popout_box, col(BORDER));
  lv_style_set_pad_all(&s.popout_box, popout_pad());
  lv_style_set_text_color(&s.popout_box, col(TEXT));  // popouts sit on lv_layer_top, not a page
  lv_style_set_pad_row(&s.popout_box, gap());
  lv_style_set_pad_column(&s.popout_box, gap());
  lv_style_set_max_height(&s.popout_box, popout_max_h());

  // no padding of its own, children one gap apart: without an explicit gap the
  // LVGL default theme's DPI-derived pad_row/pad_column would leak in
  lv_style_init(&s.row);
  lv_style_set_pad_all(&s.row, 0);
  lv_style_set_pad_row(&s.row, gap());
  lv_style_set_pad_column(&s.row, gap());
  lv_style_set_bg_opa(&s.row, LV_OPA_TRANSP);
  lv_style_set_border_width(&s.row, 0);

  // A full-screen overlay has to paint its own background: a plain container
  // is transparent scaffolding now, so without this the panel underneath shows
  // through. No radius or border -- it is the page, not a card.
  lv_style_init(&s.screen);
  lv_style_set_bg_color(&s.screen, col(BG));
  lv_style_set_bg_opa(&s.screen, LV_OPA_COVER);
  lv_style_set_radius(&s.screen, 0);
  lv_style_set_border_width(&s.screen, 0);
  lv_style_set_pad_all(&s.screen, gap());
  lv_style_set_pad_row(&s.screen, gap());
  lv_style_set_pad_column(&s.screen, gap());
  // text colour inherits, so setting it on the page reaches every label under
  // it; without this labels keep the LVGL theme's own grey
  lv_style_set_text_color(&s.screen, col(TEXT));

  lv_style_init(&s.swatch);
  lv_style_set_radius(&s.swatch, radius_sm());
  lv_style_set_shadow_width(&s.swatch, 0);
  lv_style_set_pad_all(&s.swatch, 0);
  lv_style_set_border_width(&s.swatch, border_w());
  lv_style_set_border_color(&s.swatch, col(BORDER_DIM));
  lv_style_set_bg_grad_dir(&s.swatch, LV_GRAD_DIR_NONE);  // a swatch shows its colour as it is

  lv_style_init(&s.list_scrollbar);
  lv_style_set_width(&s.list_scrollbar, scale_w(6));
  lv_style_set_radius(&s.list_scrollbar, LV_RADIUS_CIRCLE);
  lv_style_set_bg_opa(&s.list_scrollbar, LV_OPA_COVER);
  lv_style_set_bg_color(&s.list_scrollbar, col(TEXT_DIM));

  lv_style_init(&s.dim_disabled);
  lv_style_set_bg_opa(&s.dim_disabled, LV_OPA_30);

  lv_style_init(&s.dim_label);
  lv_style_set_text_font(&s.dim_label, scale_font(12));
  lv_style_set_text_color(&s.dim_label, col(TEXT_DIM));

  lv_style_init(&s.icon);
  lv_style_set_image_recolor_opa(&s.icon, LV_OPA_COVER);
  lv_style_set_image_recolor(&s.icon, col(ICON));

  lv_style_init(&s.icon_danger);
  lv_style_set_image_recolor_opa(&s.icon_danger, LV_OPA_COVER);
  lv_style_set_image_recolor(&s.icon_danger, col(DANGER));

  lv_style_init(&s.icon_cooldown);
  lv_style_set_image_recolor_opa(&s.icon_cooldown, LV_OPA_COVER);
  // A pale ice blue keeps cooldown distinct from the stronger pressed accent.
  lv_style_set_image_recolor(&s.icon_cooldown, lv_color_hex(is_light() ? 0x1B6E99 : 0xB3E5FC));

  lv_style_init(&s.icon_pressed);
  lv_style_set_image_recolor_opa(&s.icon_pressed, LV_OPA_COVER);
  lv_style_set_image_recolor(&s.icon_pressed, theme_primary());

  lv_style_init(&s.icon_disabled);
  lv_style_set_image_recolor_opa(&s.icon_disabled, LV_OPA_COVER);
  lv_style_set_image_recolor(&s.icon_disabled, col(DISABLED));

  // Text-only actions use the same accent feedback as selected keys. Setting
  // the pressed face explicitly also overrides LVGL's default darkening, so a
  // press is visibly blue rather than merely a darker grey.
  lv_style_init(&s.text_btn);
  lv_style_set_text_color(&s.text_btn, col(TEXT));

  lv_style_init(&s.text_btn_pressed);
  paint(&s.text_btn_pressed, theme_primary());
  lv_style_set_bg_opa(&s.text_btn_pressed, LV_OPA_COVER);
  lv_style_set_text_color(&s.text_btn_pressed, col(ON_PRIMARY));

  lv_style_init(&s.text_btn_disabled);
  lv_style_set_text_color(&s.text_btn_disabled, col(DISABLED));

  // A keyboard or keypad is all keys: no box of its own and no padding, so the
  // keys get the whole widget.
  lv_style_init(&s.key_body);
  lv_style_set_bg_opa(&s.key_body, LV_OPA_TRANSP);
  lv_style_set_border_width(&s.key_body, 0);
  lv_style_set_pad_all(&s.key_body, 0);
  lv_style_set_pad_gap(&s.key_body, scale_r(4));

  // A set of choices gets exactly one box: the tray is it, sunk to the page's
  // colour. It also holds the keys off the edge of the group, so it is what
  // decides how big a key is.
  lv_style_init(&s.key_tray);
  lv_style_set_bg_opa(&s.key_tray, LV_OPA_COVER);
  lv_style_set_bg_color(&s.key_tray, col(BG));
  lv_style_set_radius(&s.key_tray, radius_md());
  lv_style_set_border_width(&s.key_tray, 0);
  lv_style_set_pad_all(&s.key_tray, scale_r(4));
  lv_style_set_pad_gap(&s.key_tray, scale_r(4));

  lv_style_init(&s.key);
  lv_style_set_radius(&s.key, radius_sm());
  paint(&s.key, col(RAISED));
  lv_style_set_bg_opa(&s.key, LV_OPA_COVER);
  lv_style_set_border_width(&s.key, 0);
  lv_style_set_text_color(&s.key, col(TEXT));

  // Keyboards and button matrices use the same immediate feedback as text
  // buttons: the key under a finger becomes the accent rather than dark grey.
  lv_style_init(&s.key_pressed);
  paint(&s.key_pressed, theme_primary());
  lv_style_set_bg_opa(&s.key_pressed, LV_OPA_COVER);
  lv_style_set_text_color(&s.key_pressed, col(ON_PRIMARY));

  // A disabled key (the wifi keyboard's OK until the password is long enough)
  // takes the themed disabled colour, not LVGL's grey filter over the glyph.
  lv_style_init(&s.key_disabled);
  lv_style_set_text_color(&s.key_disabled, col(DISABLED));
  lv_style_set_color_filter_opa(&s.key_disabled, LV_OPA_TRANSP);

  // A keyboard's checked keys are its control keys (backspace, OK, mode, shift):
  // the same key as the rest, not LVGL's checked grey.
  lv_style_init(&s.key_ctrl);
  paint(&s.key_ctrl, col(RAISED));
  lv_style_set_bg_opa(&s.key_ctrl, LV_OPA_COVER);
  lv_style_set_text_color(&s.key_ctrl, col(TEXT));

  // the chosen key, and only it, wears the accent
  lv_style_init(&s.key_checked);
  paint(&s.key_checked, theme_primary());
  lv_style_set_text_color(&s.key_checked, col(ON_PRIMARY));

  // an entry is a card-shaped box with the same hairline round it as always
  lv_style_init(&s.input);
  lv_style_set_radius(&s.input, radius_md());
  lv_style_set_border_width(&s.input, border_w());
  lv_style_set_border_color(&s.input, col(BORDER));
  lv_style_set_bg_color(&s.input, col(SURFACE));
  lv_style_set_bg_opa(&s.input, LV_OPA_COVER);
  lv_style_set_text_color(&s.input, col(TEXT));

  lv_style_init(&s.option);
  lv_style_set_bg_color(&s.option, col(SURFACE));
  lv_style_set_bg_opa(&s.option, LV_OPA_COVER);
  lv_style_set_border_width(&s.option, 0);
  lv_style_set_text_color(&s.option, col(TEXT));

  lv_style_init(&s.input_placeholder);
  lv_style_set_text_color(&s.input_placeholder, col(TEXT_DIM));

  // a list is a stack of rows with the page showing between them
  lv_style_init(&s.table);
  lv_style_set_radius(&s.table, 0);
  lv_style_set_bg_opa(&s.table, LV_OPA_TRANSP);
  lv_style_set_border_width(&s.table, 0);
  lv_style_set_pad_all(&s.table, 0);

  lv_style_init(&s.track);
  lv_style_set_bg_color(&s.track, col(RAISED));
  lv_style_set_bg_opa(&s.track, LV_OPA_COVER);
  lv_style_set_border_width(&s.track, 0);

  // a slider's groove is a wash of the accent rather than a grey channel,
  // which is how every slider in the UI has always been drawn
  lv_style_init(&s.groove);
  lv_style_set_bg_color(&s.groove, theme_primary());
  lv_style_set_bg_opa(&s.groove, LV_OPA_20);
  lv_style_set_border_width(&s.groove, 0);

  lv_style_init(&s.fill);
  lv_style_set_bg_color(&s.fill, theme_primary());
  lv_style_set_bg_opa(&s.fill, LV_OPA_COVER);

  lv_style_init(&s.arc_track);
  lv_style_set_arc_color(&s.arc_track, col(RAISED));
  lv_style_set_bg_opa(&s.arc_track, LV_OPA_TRANSP);
  lv_style_set_border_width(&s.arc_track, 0);
  lv_style_init(&s.arc_fill);
  lv_style_set_arc_color(&s.arc_fill, theme_primary());

  lv_style_init(&s.knob);
  lv_style_set_bg_color(&s.knob, theme_primary());
  lv_style_set_bg_opa(&s.knob, LV_OPA_COVER);
  lv_style_set_border_width(&s.knob, 0);
  lv_style_set_pad_all(&s.knob, knob_pad());

  lv_style_init(&s.switch_knob);
  lv_style_set_bg_color(&s.switch_knob, col(ICON));
  lv_style_set_bg_opa(&s.switch_knob, LV_OPA_COVER);

  // A slider's knob is drawn centred on the track's end, so half of it hangs
  // past the widget's box, where the parent clips it at full and at zero.
  // Insetting the track by the tallest slider's overhang keeps every knob
  // inside its box. A negative transform rather than padding: lv_bar applies
  // the transform to both the groove and the fill, but padding to the fill
  // only, and the two must end at the same place.
  lv_style_init(&s.slider);
  lv_style_set_transform_width(&s.slider, -knob_overhang(slider_h()));

  lv_style_init(&s.table_cell);
  lv_style_set_pad_ver(&s.table_cell, gap());
  lv_style_set_pad_hor(&s.table_cell, gap());
  lv_style_set_bg_color(&s.table_cell, col(SURFACE));
  lv_style_set_bg_opa(&s.table_cell, LV_OPA_COVER);
  lv_style_set_border_color(&s.table_cell, col(BG));
  lv_style_set_border_side(&s.table_cell, LV_BORDER_SIDE_BOTTOM);
  lv_style_set_border_width(&s.table_cell, scale_r(3));
  lv_style_set_text_color(&s.table_cell, col(TEXT));

  ready = true;
  return s;
}

int fit_img(lv_obj_t *img, int w, int h, int max_zoom) {
  const lv_image_t *i = reinterpret_cast<const lv_image_t *>(img);  // w/h of the decoded source
  // a zoomed image's REAL-size box is a few px wider than the scaled bitmap on
  // each axis (anti-alias margin), so fit the bitmap to that much less or the
  // box overshoots the space it was fitted to
  int zoom = max_zoom;
  if (i->w > 0 && w > 0) {
    zoom = std::min(zoom, LV_SCALE_NONE * (w - FIT_MARGIN) / i->w);
  }
  if (i->h > 0 && h > 0) {
    zoom = std::min(zoom, LV_SCALE_NONE * (h - FIT_MARGIN) / i->h);
  }
  zoom = std::max(zoom, LV_SCALE_NONE / 8);
  // a no-op when nothing changes: lv_image_set_scale and the box refresh each
  // cost a layout pass, and size-changed handlers call this on every layout
  // The object is as large as the picture is drawn, not as the file is.
  const int32_t width = i->w * zoom / LV_SCALE_NONE, height = i->h * zoom / LV_SCALE_NONE;
  if (zoom == lv_image_get_scale(img) && lv_obj_get_style_width(img, LV_PART_MAIN) == width &&
      lv_obj_get_style_height(img, LV_PART_MAIN) == height) {
    return zoom;
  }
  lv_image_set_scale(img, zoom);
  lv_obj_set_size(img, width, height);
  return zoom;
}

int fit_action_icon(lv_obj_t *img, int w, int h) {
  const int size = action_icon_size();
  return fit_img(img, std::min(w, size), std::min(h, size));
}

void fit_first_icon(lv_event_t *e) {
  lv_obj_t *box = lv_event_get_target_obj(e);
  const int h = lv_obj_get_content_height(box);
  fit_img(lv_obj_get_child(box, 0), h, h);
}

int touch_h() { return scale_r(44); }

int action_icon_size() { return scale_r(34); }

int action_tile_h() { return scale_r(76); }

int slider_h() { return scale_r(16); }
int knob_overhang(int track_h) { return track_h / 2 + knob_pad(); }

std::string recolor(Colour c) { return recolor(col(c)); }
std::string recolor(lv_color_t c) { return fmt::format("#{:06x} ", lv_color_to_u32(c) & 0xffffff); }

lv_obj_t *create_row(lv_obj_t *parent) {
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_add_style(row, &styles().row, 0);
  lv_obj_set_scrollable(row, false);
  return row;
}

// A list that fits still slides under a finger and springs back, which reads
// as a broken tap. Keep the scroll flag in step with the content instead: set
// on overflow, cleared when everything fits.
void style_icon(lv_obj_t *img) {
  const void *src = lv_image_get_src(img);
  const bool danger = src == Icons::EMERGENCY || src == Icons::FACTORY_RESET_IMG ||
                      src == Icons::SHUTDOWN_IMG || src == Icons::SWITCH_STOCK_IMG ||
                      src == Icons::UPDATE_IMG;
  lv_obj_add_style(img, danger ? &styles().icon_danger
                               : src == Icons::COOLDOWN_IMG ? &styles().icon_cooldown
                                                            : &styles().icon, 0);
  lv_obj_add_style(img, &styles().icon_pressed, LV_STATE_PRESSED);
  lv_obj_add_style(img, &styles().icon_disabled, LV_STATE_DISABLED);
}

void manage_scroll(lv_obj_t *scrollee) {
  lv_obj_set_scrollbar_mode(scrollee, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_scroll_dir(scrollee, LV_DIR_VER);
  auto follow = [](lv_event_t *e) { refresh_scroll(lv_event_get_target_obj(e)); };
  lv_obj_add_event_cb(scrollee, follow, LV_EVENT_SIZE_CHANGED, NULL);
  refresh_scroll(scrollee);
}

void refresh_scroll(lv_obj_t *scrollee) {
  lv_obj_update_layout(scrollee);  // rows just added are not in their places yet
  const bool overflows = lv_obj_get_scroll_top(scrollee) > 0 || lv_obj_get_scroll_bottom(scrollee) > 0;
  if (overflows) {
    lv_obj_set_scrollable(scrollee, true);
  }
  else {
    lv_obj_set_scrollable(scrollee, false);
  }
}

lv_obj_t *create_screen(lv_obj_t *parent) {
  lv_obj_t *scr = lv_obj_create(parent != NULL ? parent : lv_screen_active());
  lv_obj_add_style(scr, &styles().screen, 0);
  Background::add_page(scr);
  lv_obj_set_size(scr, LV_PCT(100), LV_PCT(100));
  lv_obj_set_scrollable(scr, false);
  return scr;
}

void style_tab_strip(lv_obj_t *tab_btns) {
  // plain names on the bar, the open one on an accent tile like the sidebar's
  lv_obj_set_style_radius(tab_btns, radius_md(), LV_PART_ITEMS);
  lv_obj_set_style_pad_all(tab_btns, scale_r(3), 0);
  lv_obj_set_style_pad_column(tab_btns, scale_r(3), 0);
  lv_obj_set_style_bg_opa(tab_btns, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(tab_btns, col(SURFACE), 0);
  lv_obj_set_style_border_width(tab_btns, 0, 0);
  lv_obj_set_style_bg_opa(tab_btns, LV_OPA_TRANSP, LV_PART_ITEMS);
  for (const lv_state_t state : {LV_STATE_CHECKED, LV_STATE_PRESSED}) {
    lv_obj_set_style_bg_opa(tab_btns, LV_OPA_COVER, LV_PART_ITEMS | state);
    paint(tab_btns, theme_primary(), LV_PART_ITEMS | state);
    lv_obj_set_style_text_color(tab_btns, col(ON_PRIMARY), LV_PART_ITEMS | state);
    lv_obj_set_style_border_width(tab_btns, 0, LV_PART_ITEMS | state);
  }
}

void style_embedded_tabview(lv_obj_t *tabview) {
  lv_obj_set_style_bg_opa(tabview, LV_OPA_TRANSP, 0);  // the page's own colour shows
  style_tab_strip(Tabs::buttons(tabview));
}

void style_subpage(lv_obj_t *page, lv_obj_t *body) {
  lv_obj_set_style_pad_all(page, 0, 0);
  lv_obj_set_style_pad_row(page, 0, 0);
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_width(body, LV_PCT(100));
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_all(body, gap(), 0);
}

void clear_of_navigation(lv_obj_t *page, int navigation) {
  if (tall()) {
    lv_obj_set_height(page, lv_display_get_vertical_resolution(NULL) - navigation);
  } else {
    lv_obj_set_width(page, lv_display_get_horizontal_resolution(NULL) - navigation);
  }
  lv_obj_align(page, LV_ALIGN_TOP_RIGHT, 0, 0);
}

void leave_grid(lv_obj_t *obj) {
  obj->w_layout = 0;
  obj->h_layout = 0;
}

lv_color_t text_on(lv_color_t colour) {
  return lv_color_brightness(colour) > 140 ? lv_color_black() : lv_color_white();
}

void style_progress(lv_obj_t *bar) {
  lv_obj_set_style_bg_color(bar, col(RAISED), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  paint(bar, col(SUCCESS), LV_PART_INDICATOR);
}

void set_loading_spinner(lv_obj_t *parent, lv_obj_t *&spinner, bool loading) {
  if (loading) {
    if (spinner == nullptr) {
      spinner = lv_spinner_create(parent);
      lv_obj_set_floating(spinner, true);
      lv_obj_set_size(spinner, scale_r(60), scale_r(60));
      lv_obj_set_style_arc_width(spinner, scale_r(6), LV_PART_MAIN);
      lv_obj_set_style_arc_width(spinner, scale_r(6), LV_PART_INDICATOR);
      lv_obj_align(spinner, LV_ALIGN_CENTER, 0, 0);
    }
  } else if (spinner != nullptr) {
    auto *loading_spinner = spinner;
    spinner = nullptr;
    lv_obj_delete(loading_spinner);
  }
}

// The base button look comes from the theme callback. This adds its label,
// click handling, and the shared blue pressed state for text actions.
lv_obj_t *create_text_btn(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user_data) {
  lv_obj_t *btn = lv_button_create(parent);
  lv_obj_t *lbl = lv_label_create(btn);
  lv_label_set_text(lbl, text);
  lv_obj_center(lbl);
  fit_text(lbl);
  lv_obj_add_event_cb(btn, [](lv_event_t *e) {
    if (lv_obj_get_child_count(lv_event_get_target_obj(e)) > 0) {
      lv_obj_send_event(lv_obj_get_child(lv_event_get_target_obj(e), 0), LV_EVENT_REFRESH, nullptr);
    }
  }, LV_EVENT_SIZE_CHANGED, nullptr);
  if (cb != NULL) {
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, user_data);
  }
  lv_obj_add_style(btn, &styles().text_btn, 0);
  lv_obj_add_style(btn, &styles().text_btn_pressed, LV_STATE_PRESSED);
  lv_obj_add_style(btn, &styles().text_btn_disabled, LV_STATE_DISABLED);
  return btn;
}

void set_btn_label(lv_obj_t *btn, const char *text) {
  if (btn != NULL && lv_obj_get_child_count(btn) > 0) {
    lv_label_set_text(lv_obj_get_child(btn, 0), text);
  }
}

void set_action_btn(lv_obj_t *btn, bool enabled, lv_color_t enabled_colour) {
  lv_obj_t *label = lv_obj_get_child_count(btn) > 0 ? lv_obj_get_child(btn, 0) : NULL;
  if (enabled) {
    lv_obj_remove_state(btn, LV_STATE_DISABLED);
    paint(btn, enabled_colour);
    if (label) {
      lv_obj_set_style_text_color(label, col(TEXT), 0);
    }
  } else {
    // grey text on the plain button grey: reads as off, unlike TEXT which
    // would make it identical to a live flat button
    lv_obj_add_state(btn, LV_STATE_DISABLED);
    paint(btn, col(RAISED));
    if (label) {
      lv_obj_set_style_text_color(label, col(DISABLED), 0);
    }
  }
}

}  // namespace Theme
