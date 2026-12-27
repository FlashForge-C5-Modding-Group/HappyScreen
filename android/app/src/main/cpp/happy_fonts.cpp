// The app's text at any size. Theme::scale_font asks for a size in proportion
// to the screen, but LVGL's built-in Montserrat stops at 28px: about two thirds
// of what a phone needs and a third of a tablet's, so the text shrank inside
// boxes sized for it. Here FreeType draws Montserrat Medium (the face those
// built-in fonts are made from) at exactly the size asked for, with LVGL's
// symbols (LV_SYMBOL_*) from the same FontAwesome file the built-in fonts take
// them from. Both are embedded by happy_fonts_data.S.
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "lvgl/lvgl.h"
#include "logger.h"
#include "android_app.h"

extern "C" {
extern const unsigned char happy_font_text[], happy_font_text_end[];
extern const unsigned char happy_font_symbols[], happy_font_symbols_end[];
}

namespace {

struct Glyph {
  bool present = false;
  lv_font_glyph_dsc_t dsc{};
  std::vector<uint8_t> bitmap;  // 8bpp coverage, box_w x box_h
  lv_draw_buf_t picture{};      // the same, as LVGL takes it
};

// one font file, whatever size is asked of it
struct File {
  FT_Face face = nullptr;
  int px = 0;  // it is set to
};

struct Face {
  File *file = nullptr;
  int px = 0;
  lv_font_t font{};
  std::unordered_map<uint32_t, Glyph> glyphs;  // rendered once, on first use
};

FT_Library library = nullptr;
std::map<std::string, File> files;
// by (file, pixel size); fonts live as long as the app, as LVGL's do
std::map<std::pair<File *, int>, std::unique_ptr<Face>> faces;

FT_Face sized(File &file, int px) {
  if (file.px != px && FT_Set_Pixel_Sizes(file.face, 0, static_cast<FT_UInt>(px)) == 0) {
    file.px = px;
  }
  return file.face;
}

const Glyph &glyph(Face &f, uint32_t letter) {
  auto it = f.glyphs.find(letter);
  if (it != f.glyphs.end()) return it->second;
  Glyph &g = f.glyphs[letter];
  const FT_Face face = sized(*f.file, f.px);
  const FT_UInt index = FT_Get_Char_Index(face, letter);
  // light hinting keeps the shapes; full hinting distorts them at these sizes
  if (index == 0 || FT_Load_Glyph(face, index, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) {
    return g;  // not in this face: LVGL tries the fallback
  }
  const FT_GlyphSlot slot = face->glyph;
  const FT_Bitmap &bm = slot->bitmap;
  g.present = true;
  g.dsc.adv_w = static_cast<uint16_t>((slot->advance.x + 32) >> 6);
  g.dsc.box_w = static_cast<uint16_t>(bm.width);
  g.dsc.box_h = static_cast<uint16_t>(bm.rows);
  g.dsc.ofs_x = static_cast<int16_t>(slot->bitmap_left);
  // LVGL measures the box's bottom from the baseline
  g.dsc.ofs_y = static_cast<int16_t>(slot->bitmap_top - static_cast<int>(bm.rows));
  g.dsc.format = LV_FONT_GLYPH_FORMAT_A8;
  g.dsc.stride = g.dsc.box_w;
  g.dsc.gid.index = letter;
  g.bitmap.resize(static_cast<size_t>(bm.width) * bm.rows);
  for (unsigned int y = 0; y < bm.rows; y++) {
    std::memcpy(&g.bitmap[static_cast<size_t>(y) * bm.width], bm.buffer + y * bm.pitch, bm.width);
  }
  if (!g.bitmap.empty()) {
    lv_draw_buf_init(&g.picture, bm.width, bm.rows, LV_COLOR_FORMAT_A8, bm.width, g.bitmap.data(), g.bitmap.size());
  }
  return g;
}

// LVGL hands the font back as const; the glyph cache behind it is ours to fill
Face &face_of(const lv_font_t *font) {
  return *const_cast<Face *>(static_cast<const Face *>(font->dsc));
}

bool get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter, uint32_t) {
  const Glyph &g = glyph(face_of(font), letter);
  if (!g.present) return false;
  *dsc = g.dsc;
  return true;
}

const void *get_glyph_bitmap(lv_font_glyph_dsc_t *dsc, lv_draw_buf_t *) {
  const Glyph &g = glyph(face_of(dsc->resolved_font), dsc->gid.index);
  return g.present && !g.bitmap.empty() ? &g.picture : nullptr;
}

// nullptr when there is no such file
File *open(const std::string &name, const unsigned char *data, const unsigned char *end) {
  const auto known = files.find(name);
  if (known != files.end()) {
    return known->second.face != nullptr ? &known->second : nullptr;
  }
  File &file = files[name];
  if (library == nullptr && FT_Init_FreeType(&library) != 0) {
    return nullptr;
  }
  const FT_Error error = data != nullptr ? FT_New_Memory_Face(library, data, static_cast<FT_Long>(end - data), 0, &file.face)
                                         : FT_New_Face(library, name.c_str(), 0, &file.face);
  if (error != 0) {
    file.face = nullptr;
    LOG_DEBUG("no font {}", name);
    return nullptr;
  }
  return &file;
}

const lv_font_t *load(File *file, int px, const lv_font_t *fallback) {
  if (file == nullptr) {
    return fallback;
  }
  const auto key = std::make_pair(file, px);
  const auto it = faces.find(key);
  if (it != faces.end()) {
    return &it->second->font;
  }
  auto f = std::make_unique<Face>();
  f->file = file;
  f->px = px;
  const FT_Face face = sized(*file, px);
  const FT_Size_Metrics &m = face->size->metrics;
  const int ascender = static_cast<int>((m.ascender + 63) >> 6);
  const int descender = static_cast<int>(-(m.descender >> 6));  // below the baseline, positive
  f->font.get_glyph_dsc = get_glyph_dsc;
  f->font.get_glyph_bitmap = get_glyph_bitmap;
  f->font.line_height = static_cast<int32_t>(ascender + descender);
  f->font.base_line = static_cast<int32_t>(descender);
  f->font.subpx = LV_FONT_SUBPX_NONE;
  f->font.underline_position = static_cast<int8_t>(FT_MulFix(face->underline_position, m.y_scale) >> 6);
  f->font.underline_thickness = static_cast<int8_t>(
      std::max<FT_Pos>(1, FT_MulFix(face->underline_thickness, m.y_scale) >> 6));
  f->font.fallback = fallback;
  f->font.dsc = f.get();
  const lv_font_t *font = &f->font;
  faces.emplace(key, std::move(f));
  return font;
}

}  // namespace

const lv_font_t *AndroidApp::text_font(int px) {
  // what neither has, Japanese above all, comes from the phone's own fonts
  const lv_font_t *phone = load(open("/system/fonts/NotoSansCJK-Regular.ttc", nullptr, nullptr), px, &lv_font_montserrat_28);
  const lv_font_t *symbols = load(open("symbols", happy_font_symbols, happy_font_symbols_end), px, phone);
  return load(open("text", happy_font_text, happy_font_text_end), px, symbols);
}
