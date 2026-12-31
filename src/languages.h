#ifndef __LANGUAGES_H__
#define __LANGUAGES_H__

#include <cstddef>
#include <string>

// The files of languages/, inside the program: a new version brings its
// translations, with nothing else to install or to keep up with it.
namespace Languages {

struct File {
  const char *name;      // "de.json", "ja-14.bin"
  const char *language;  // what it calls itself, "" for a font
  const char *data;
  const char *end;

  size_t size() const { return end - data; }
};

#ifdef __ANDROID__
// the app has them as files of its own
inline const File *begin() { return nullptr; }
inline const File *end() { return nullptr; }
#else
const File *begin();
const File *end();
#endif

// nullptr when there is none
inline const File *find(const std::string &name) {
  for (const File *file = begin(); file != end(); ++file) {
    if (name == file->name) {
      return file;
    }
  }
  return nullptr;
}

}  // namespace Languages

#endif // __LANGUAGES_H__
