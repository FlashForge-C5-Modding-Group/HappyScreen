/* Build it once for each kind of printer, static, and put the files next to main.lua:
 *
 *   mips-...-gcc    -O2 -static -I../../../adapters -o plasma-mips  plasma.c
 *   aarch64-...-gcc -O2 -static -I../../../adapters -o plasma-arm64 plasma.c
 *   gcc             -O2 -I../../../adapters -o plasma-x64 plasma.c   (the simulator)
 */
#include "happyapp.h"

#include <time.h>

static int wave[256];
static uint32_t colours[256];

/* a triangle with round corners is as good as a sine here, and needs no library */
static void prepare(void) {
  for (int i = 0; i < 256; i++) {
    const int t = i < 128 ? i : 255 - i;                 /* 0 to 127 and back */
    wave[i] = t * t * (381 - 2 * t) / (127 * 127);       /* 0 to 127, smoothly */
  }
  for (int i = 0; i < 256; i++) {
    const uint32_t r = 30 + (uint32_t)wave[i] * 225 / 127, g = 40 + (uint32_t)wave[(i + 85) & 255] * 140 / 127;
    colours[i] = r << 16 | g << 8 | (60 + (uint32_t)wave[(i + 170) & 255] * 195 / 127);
  }
}

int main(void) {
  happy_app app;
  happy_event event;
  int time_now = 0, x = 0, y = 0, pictures = 0;
  time_t second = time(NULL);
  if (happy_connect(&app) != 0) {
    fprintf(stderr, "HappyScreen has to start this\n");
    return 1;
  }
  prepare();
  while (happy_next(&app, &event, -1) == 1) {
    if (event.kind == HAPPY_TOUCH) {  /* its middle goes there */
      x = event.x - app.width / 2;
      y = event.y - app.height / 2;
    } else if (event.kind == HAPPY_DRAW) {
      uint32_t *to = app.pixels;
      time_now++;
      for (int row = 0; row < app.height; row++) {
        const int down = row - y;
        const int along = wave[(down * 3 + time_now * 2) & 255];
        for (int column = 0; column < app.width; column++) {
          const int across = column - x;
          *to++ = colours[(wave[(across * 2 + time_now * 3) & 255] + along + wave[(across + down * 2 - time_now) & 255] + time_now) & 255];
        }
      }
      happy_show(&app);
      pictures++;
      if (time(NULL) != second) {
        char text[16];
        second = time(NULL);
        snprintf(text, sizeof(text), "%d", pictures);
        happy_send(&app, text);
        pictures = 0;
      }
    }
  }
  return 0;
}
