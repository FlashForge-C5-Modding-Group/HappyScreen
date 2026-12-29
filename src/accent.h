#ifndef __ACCENT_H__
#define __ACCENT_H__

#include <algorithm>
#include <cmath>
#include <cstdint>

// The accent colours, 0xRRGGBB. White text is written on them on the dark look,
// and they are text and lines themselves on a card of either look: all of these,
// and whatever readable() returns, stand out from both.
namespace Accent {

// the first is the one it comes with
constexpr const char *PRESETS[] = {"0x3B93C4", "0x6A7FDB", "0x9A6BCB", "0xD0557F",
                                   "0xD9772B", "0xA98518", "0x4C9F50", "0x2A9D8F"};
// and those of the second colour. It comes as the red, and as the orange from
// OpenCreator: too bright for white text, which paint() sees to.
constexpr const char *SECOND_PRESETS[] = {"0xF44336", "0x3B93C4", "0x6A7FDB", "0x9A6BCB",
                                          "0xFF9800", "0xA98518", "0x4C9F50", "0x2A9D8F"};

constexpr uint32_t DARK_CARD = 0x2A2F36, WHITE = 0xFFFFFF;

// as WCAG has it: relative luminance, and from 1 to 21
inline double luminance(uint32_t rgb) {
  const auto linear = [rgb](int shift) {
    const double c = (rgb >> shift & 0xFF) / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * linear(16) + 0.7152 * linear(8) + 0.0722 * linear(0);
}

inline double contrast(uint32_t a, uint32_t b) {
  const auto [dark, light] = std::minmax({luminance(a), luminance(b)});
  return (light + 0.05) / (dark + 0.05);
}

// the same hue, only as much lighter or darker as it takes
inline uint32_t readable(uint32_t rgb) {
  const uint32_t towards = contrast(rgb, WHITE) < 3 ? 0 : WHITE;
  uint32_t shown = rgb;
  for (int i = 1; contrast(shown, WHITE) < 3 || contrast(shown, DARK_CARD) < 3; i++) {
    shown = 0;
    for (const int shift : {16, 8, 0}) {
      shown |= ((rgb >> shift & 0xFF) * (64 - i) + (towards >> shift & 0xFF) * i) / 64 << shift;
    }
  }
  return shown;
}

}  // namespace Accent

#endif  // __ACCENT_H__
