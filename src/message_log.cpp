#include "message_log.h"
#include "lvgl/lvgl.h"

#include <array>

namespace {

constexpr size_t MAX_TEXT = 300;

std::array<MessageLog::Entry, MessageLog::CAPACITY> entries;
size_t next = 0;
size_t used = 0;

}  // namespace

namespace MessageLog {

void add(const std::string &text, bool error) {
  size_t length = text.size();
  if (length > MAX_TEXT) {
    length = MAX_TEXT;
    while ((text[length] & 0xC0) == 0x80) {
      --length;  // not through the middle of a letter
    }
  }
  if (used > 0) {
    Entry &last = entries[(next + CAPACITY - 1) % CAPACITY];
    if (last.error == error && last.text.size() == length && text.compare(0, length, last.text) == 0) {
      last.tick = lv_tick_get();
      ++last.count;
      return;
    }
  }
  entries[next] = {text.substr(0, length), lv_tick_get(), 1, error};
  next = (next + 1) % CAPACITY;
  if (used < CAPACITY) {
    ++used;
  }
}

void clear() {
  entries = {};
  next = used = 0;
}

size_t size() { return used; }

const Entry &recent(size_t index) { return entries[(next + CAPACITY - 1 - index) % CAPACITY]; }

}  // namespace MessageLog
