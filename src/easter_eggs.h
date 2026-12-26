#ifndef __EASTER_EGGS_H__
#define __EASTER_EGGS_H__

#include <string>

// For whoever finds them. Called under lv_lock.
namespace EasterEggs {

// Their pages come up unless the printer is printing: work first.
bool play_snake();
bool play_stack();
bool party(void (*show)());  // one of Party's

// What the console says to something that is no gcode, or nothing. Always more
// than a word, so that it is never a macro.
std::string answer(const std::string &typed);

}  // namespace EasterEggs

#endif  // __EASTER_EGGS_H__
