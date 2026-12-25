#include "auto_light.h"

#include <cassert>
#include <cstdio>

using Do = AutoLight::Do;
static constexpr uint32_t MIN = 60000;

// A light, and somebody at the screen, a second at a time.
struct Room {
  AutoLight light;
  uint32_t now = 0xFFFFFFFF - 5 * MIN;  // the clock runs over on the way
  uint32_t touched = now;
  uint32_t after = 10 * MIN;
  bool printing = false, on = true, out = false;

  void step() {
    now += 1000;
    switch (light.tick({now, now - touched, after, printing, on, out})) {
      case Do::Off: on = false; out = true; break;
      case Do::Back: assert(out); on = true; out = false; break;
      case Do::On: on = true; break;
      case Do::Nothing: break;
    }
  }
  void wait(uint32_t minutes) { for (uint32_t i = 0; i < minutes * 60; i++) { step(); } }
  void touch() { touched = now; step(); }
};

int main() {
  Room r;
  r.printing = true;
  r.wait(300);
  assert(r.on);  // however long it takes, and nobody near it
  r.printing = false;
  r.wait(9);
  assert(r.on);
  r.wait(2);
  assert(!r.on && r.out);
  r.wait(500);
  assert(!r.on);
  r.touch();
  assert(r.on);
  r.wait(9); r.touch(); r.wait(9);
  assert(r.on);  // still somebody there
  r.wait(2);
  assert(!r.on);
  r.printing = true;
  r.step();
  assert(r.on);  // the next print, started from somewhere else
  // switched off by hand during it: not forced on, nor by a touch afterwards
  r.on = false;
  r.wait(5); r.touch();
  assert(!r.on);
  r.printing = false;
  r.wait(30); r.touch();
  assert(!r.on);
  r.printing = true;
  r.step();
  assert(r.on);
  // turned on from Fluidd a long time after the print: it gets its ten minutes
  r.printing = false;
  r.wait(11);
  assert(!r.on);
  r.on = true; r.out = false;
  r.wait(9);
  assert(r.on);
  r.wait(2);
  assert(!r.on);
  r.after = 0;  // no longer wanted
  r.step();
  assert(r.on);
  r.wait(100);
  assert(r.on);

  Room late;  // the screen starts during a print with the light off
  late.printing = true;
  late.on = false;
  late.wait(5);
  assert(!late.on);
  std::puts("Automatic light tests passed");
}
