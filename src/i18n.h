#ifndef __I18N_H__
#define __I18N_H__

#include <cstddef>
#include <string>
#include <vector>

// The active language's strings, read from languages/<code>.json next to the
// binary. Keys are the English text; only the active language stays in memory.
// It is loaded before anything is built; another language restarts the screen.
// Like LVGL, this is only safe to use while holding lv_lock.
namespace I18n {

#ifdef COSMOS
// COSMOS builds are English only: the text in the code
inline const char *tr(const char *text) { return text; }
#else
struct Language {
  std::string code;
  std::string name;
};

// text in the active language, or text itself if it has no translation. Copy
// the result if it has to outlive a load().
const char *tr(const char *text);

// A button map that follows the language, for LVGL widgets that keep the
// pointer. Stays valid for the life of the program.
const char **map(const char *const *english);

// English first, then by name. English is listed even with no files installed.
std::vector<Language> available(const std::string &dir);

const std::string &current();
size_t loaded_strings();

// Reads the file before touching the active language, so a bad file changes nothing.
bool load(const std::string &dir, const std::string &code);

// languages/ next to the running binary
std::string default_dir();

// Fluidd's and Mainsail's code for a language as one of ours, "" for none:
// "pt-BR" and "cz" are "pt" and "cs"; "default" is the browser's own.
std::string from_web(const std::string &locale);

#endif

}  // namespace I18n

#endif  // __I18N_H__
