#ifndef __ERROR_HELP_H__
#define __ERROR_HELP_H__

#include <string>

// What a well-known Klipper error means and what to do, in English for
// I18n::tr(); nullptr for one that is not known.
const char *error_help(const std::string &raw);

#endif  // __ERROR_HELP_H__
