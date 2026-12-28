#ifndef __PLUGIN_PROCESS_H__
#define __PLUGIN_PROCESS_H__

#include "hv/json.hpp"

#include <string>
#include <sys/types.h>
#include <vector>

// What plugins and their apps have in common: a process with little to say in the
// printer, and a socket with lines of json between it and the screen.
namespace PluginProcess {

constexpr int TALK_FD = 3;     // where a process finds that socket
constexpr int PICTURE_FD = 4;  // and an app the memory it draws in

struct Start {
  std::string program;
  std::vector<std::string> arguments;    // the first is its name
  std::vector<std::string> environment;  // "NAME=value", on top of the screen's own
  std::string folder;                    // it starts there
  int picture = -1;
  long memory_kb = 0;
};

// Lines of json, both ways, and nothing waits.
struct Talk {
  int fd = -1;
  std::string in, out;
  bool too_much = false;                    // it said, without an end of the line
  bool write();                             // what is in out; false when some of it stays
  std::vector<nlohmann::json> read(bool *gone);  // gone: it has closed its end, or says too much
  void close();
};

pid_t start(const Start &what, Talk *talk);  // -1: see errno
// After Talk::read() said gone: ends it when it has not. "" when nothing was wrong
std::string how_it_ended(pid_t pid, const Talk &talk);
double processor_time(pid_t pid);     // s
long memory_kb(pid_t pid);            // that it does not share

}  // namespace PluginProcess

#endif  // __PLUGIN_PROCESS_H__
