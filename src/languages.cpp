#include "languages.h"

#include <iterator>

// The Makefile lists the files in languages.inc: a number, the name, and what
// the language calls itself. The assembler reads them from the folder it runs in.
#define LANGUAGE(number, name, language)                   \
  asm(".pushsection .rodata\n"                             \
      ".balign 4\n"                                        \
      "language_file_" #number ":\n"                       \
      ".incbin \"languages/" name "\"\n"                   \
      "language_file_" #number "_end:\n"                   \
      ".byte 0\n"                                          \
      ".balign 4\n"                                        \
      ".globl language_file_" #number "\n"                 \
      ".globl language_file_" #number "_end\n"             \
      ".popsection\n");                                    \
  extern "C" const char language_file_##number[];          \
  extern "C" const char language_file_##number##_end[];
#include "languages.inc"
#undef LANGUAGE

namespace Languages {

static const File FILES[] = {
#define LANGUAGE(number, name, language) {name, language, language_file_##number, language_file_##number##_end},
#include "languages.inc"
#undef LANGUAGE
};

const File *begin() {
  return std::begin(FILES);
}

const File *end() {
  return std::end(FILES);
}

}  // namespace Languages
