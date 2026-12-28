#ifndef __EASTER_EGGS_H__
#define __EASTER_EGGS_H__

#include <functional>
#include <string>
#include <vector>

// For whoever finds them. Called under lv_lock.
namespace EasterEggs {

struct Egg {
  const char *name;    // in the config
  const char *title;   // nullptr for one that is only an answer
  void (*open)();      // the same
  const char *said;    // to the console
  const char *answer;  // nullptr for another one every time
};

// Not while the printer is printing: work first. Finds it, too.
bool start(const std::string &name);
extern std::function<void()> toggle_happy;  // the setting's

// The config has the names of those that were found and says nothing of the
// others, and neither does the list in the console.
void find(const std::string &name);
std::vector<const Egg *> found();  // the first one first
extern std::function<void()> changed;  // there is one more

// What the console says to something that is no gcode, or nothing. Always more
// than a word, so that it is never a macro.
std::string answer(const std::string &typed);

}  // namespace EasterEggs

#endif  // __EASTER_EGGS_H__
