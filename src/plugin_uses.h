#ifndef __PLUGIN_USES_H__
#define __PLUGIN_USES_H__

#include <map>
#include <set>
#include <string>

// What a plugin's Lua code can do beyond its own tiles and pages, to ask before
// it does: "gcode", "moonraker", "python" and "native" (apps), each with the
// commands, methods or files that are named in the code. Code can hide it from
// this, so Plugins also stops what was not allowed when it is about to happen.
using PluginUses = std::map<std::string, std::set<std::string>>;

PluginUses plugin_uses(const std::string &folder, const std::string &main);

// "python" or "native": what an app's file is started as
const char *app_kind(const std::string &file);

#endif  // __PLUGIN_USES_H__
