#ifndef __MESSAGE_LOG_H__
#define __MESSAGE_LOG_H__

#include <cstddef>
#include <cstdint>
#include <string>

// The last errors and warnings, for reading a missed one later. Call with the
// LVGL lock held.
namespace MessageLog {

constexpr size_t CAPACITY = 20;

struct Entry {
  std::string text;
  uint32_t tick = 0;   // lv_tick_get() when it last came: the printer's clock may jump
  uint16_t count = 0;  // how often it came in a row
  bool error = false;
};

void add(const std::string &text, bool error);
void clear();
size_t size();
const Entry &recent(size_t index);  // 0 is the newest

}  // namespace MessageLog

#endif  // __MESSAGE_LOG_H__
