#ifndef __SELF_UPDATE_H__
#define __SELF_UPDATE_H__

#include <functional>
#include <string>
#include <sys/stat.h>

// Notices that this program's file was replaced by an update and starts the
// new one in its place. Moonraker's update manager swaps the file but has no
// service to restart, so the old version would run on until the next boot.
class SelfUpdate {
 public:
  // remembers the running file; construct before an update can happen
  SelfUpdate();

  // Call every few seconds. True once another, executable file has sat at our
  // path unchanged for two calls: one still being copied is left alone.
  bool replaced();
  // Becomes the new version: same pid, arguments and environment. Exits if it
  // cannot be started, for whatever launched us to try again.
  [[noreturn]] void restart();
  static inline std::function<void()> before_restart;

 private:
  std::string path;
  struct stat running = {};
  struct stat pending = {};
};

#endif // __SELF_UPDATE_H__
