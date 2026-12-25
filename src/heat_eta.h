#ifndef __HEAT_ETA_H__
#define __HEAT_ETA_H__

#include <cmath>
#include <cstdint>
#include <cstdlib>

// How long a heater still needs, going by how fast it has risen lately. Told of
// each new whole degree: at that moment the reading is exact, so a few degrees
// are enough to measure by.
class HeatEta {
 public:
  void update(int value, int new_target, uint32_t now) {
    if (new_target != target || value >= new_target - NEAR) {
      *this = HeatEta();
      target = new_target;
      from = value;
      since = now;
      return;
    }
    const uint32_t passed = now - since;
    const int rise = value - from;
    if (passed >= 5000 && (std::abs(rise) >= 4 || passed >= 60000)) {
      const float latest = rise * 1000.0f / passed;
      // a heater takes a while to get going, so its first degrees say little
      rate = !going || latest <= 0 ? 0 : rate > 0 ? (rate + latest) / 2 : latest;
      going = true;
      from = value;
      since = now;
    }
    if (rate <= 0) {
      left = 0;
      return;
    }
    const float needed = (new_target - NEAR - value) / rate / 60;
    // only up again when it is clearly more, or it would go back and forth
    if (left == 0 || needed <= left - 1 || needed > left + 0.5f) {
      left = needed > 99 ? 0 : static_cast<int>(std::ceil(needed));
    }
  }
  // rounded up; 0 while it is not heating or not known yet
  int minutes() const { return left; }

 private:
  static constexpr int NEAR = 2;  // the last degrees take as long as they like
  int target = 0;
  int from = 0;
  uint32_t since = 0;
  float rate = 0;  // degrees a second
  int left = 0;
  bool going = false;
};

#endif  // __HEAT_ETA_H__
