#ifndef __PRINT_RESULT_H__
#define __PRINT_RESULT_H__

#include "theme.h"

#include <string>

// How a job of Moonraker's history ended. The text takes the date.
struct PrintResult {
  const char *symbol;
  Theme::Colour colour;
  const char *text;
};

inline PrintResult print_result(const std::string &status) {
  if (status == "completed") {
    return {LV_SYMBOL_OK, Theme::SUCCESS, "Printed {}"};
  }
  if (status == "cancelled") {
    return {LV_SYMBOL_CLOSE, Theme::TEXT_DIM, "Cancelled {}"};
  }
  return {LV_SYMBOL_WARNING, Theme::DANGER, "Failed {}"};
}

#endif  // __PRINT_RESULT_H__
