#include "accent.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>

static bool reads(uint32_t rgb) {
  return Accent::contrast(rgb, Accent::WHITE) >= 3 && Accent::contrast(rgb, Accent::DARK_CARD) >= 3;
}

int main() {
  assert(std::abs(Accent::contrast(0x000000, 0xFFFFFF) - 21) < 0.01);

  // the presets are fine as they are
  for (const char *hex : Accent::PRESETS) {
    const uint32_t rgb = std::strtoul(hex, nullptr, 16);
    assert(reads(rgb));
    assert(Accent::readable(rgb) == rgb);
  }
  for (const char *hex : Accent::SECOND_PRESETS) {
    assert(Accent::contrast(std::strtoul(hex, nullptr, 16), Accent::DARK_CARD) >= 3);
  }

  // whatever the colour wheel gives ends up readable
  for (uint32_t r = 0; r <= 0xFF; r += 0x11) {
    for (uint32_t g = 0; g <= 0xFF; g += 0x11) {
      for (uint32_t b = 0; b <= 0xFF; b += 0x11) {
        assert(reads(Accent::readable(r << 16 | g << 8 | b)));
      }
    }
  }

  // and stays the colour it was: yellow gets darker, navy lighter
  const uint32_t yellow = Accent::readable(0xFFFF00), navy = Accent::readable(0x000080);
  assert((yellow & 0xFF) == 0 && yellow >> 16 == (yellow >> 8 & 0xFF) && yellow >> 16 > 0x60);
  assert((navy & 0xFF) > 0xA0 && (navy >> 16) < (navy & 0xFF));
  printf("accent tests passed\n");
}
