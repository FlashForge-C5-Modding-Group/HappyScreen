#include "message_log.h"
#include "lvgl/lvgl.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace {

constexpr size_t MAX_TEXT = 300;

std::array<MessageLog::Entry, MessageLog::CAPACITY> entries;
size_t next = 0;
size_t used = 0;
bool new_entry = false;
std::vector<std::string> standing;  // Klipper's warnings
// The ones that were read, also after they went: a restart brings them back
std::set<std::string> read_warnings;

void tell() {
  if (MessageLog::changed) {
    MessageLog::changed();
  }
}

}  // namespace

namespace MessageLog {

std::function<void()> changed;

void add(const std::string &text, bool error) {
  new_entry = true;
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
      tell();
      return;
    }
  }
  entries[next] = {text.substr(0, length), lv_tick_get(), 1, error};
  next = (next + 1) % CAPACITY;
  if (used < CAPACITY) {
    ++used;
  }
  tell();
}

void clear() {
  entries = {};
  next = used = 0;
  new_entry = false;
  tell();
}

size_t size() { return used; }

const Entry &recent(size_t index) { return entries[(next + CAPACITY - 1 - index) % CAPACITY]; }

void set_warnings(std::vector<std::string> now) {
  if (now != standing) {
    standing = std::move(now);
    tell();
  }
}

const std::vector<std::string> &warnings() { return standing; }

bool unread() {
  return new_entry || std::any_of(standing.begin(), standing.end(), [](const std::string &text) {
    return read_warnings.count(text) == 0;
  });
}

void mark_read() {
  new_entry = false;
  read_warnings.insert(standing.begin(), standing.end());
  tell();
}

}  // namespace MessageLog
