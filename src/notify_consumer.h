#ifndef __NOTIFY_CONSUMER_H__
#define __NOTIFY_CONSUMER_H__

#include "hv/json.hpp"
#include <initializer_list>
#include <mutex>
#include <string_view>

using json = nlohmann::json;

inline const json no_json;

// The value at the end of a path of keys, or null. This only looks: json's own
// operator[] adds whatever it does not find, and value() throws to find that out.
inline const json &json_at(const json &from, std::initializer_list<std::string_view> path) {
  const json *at = &from;
  for (const auto key : path) {
    if (!at->is_object()) {
      return no_json;
    }
    const auto found = at->find(key);
    if (found == at->end()) {
      return no_json;
    }
    at = &*found;
  }
  return *at;
}

// what a status update says has changed
inline const json &changed_status(const json &update) {
  const json &params = json_at(update, {"params"});
  return params.is_array() && !params.empty() ? params.front() : no_json;
}

class NotifyConsumer {
 public:
  NotifyConsumer(std::mutex &lv_lock);
  ~NotifyConsumer();
  virtual void consume(nlohmann::json &data) = 0;
  // Status updates for the rest are held while the display sleeps and
  // delivered merged on wake; anything keeping a history has to see each one
  virtual bool consume_while_asleep() const { return false; }
  // virtual void consume(std::string &str) = 0;
 protected:
  std::mutex &lv_lock;
};

#endif // __NOTIFY_CONSUMER_H__
