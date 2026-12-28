#ifndef __PLUGIN_PROGRAM_H__
#define __PLUGIN_PROGRAM_H__

#include <string>

// happyplugins, the program that runs a plugin's Lua: src/happyplugins. It is at the
// end of this program's file, so that there is one file to install and to update and
// the two always fit. Linux does not load that part.
namespace PluginProgram {

// Puts it in the folder, where it is not already. Its path, or "" and what is wrong.
std::string unpack(const std::string &folder, std::string *wrong);

}  // namespace PluginProgram

#endif  // __PLUGIN_PROGRAM_H__
