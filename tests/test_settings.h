#pragma once

#include "config.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

// The config that ships, as a copy: what a test saves must not end up in it.
inline bool load_shipped_config() {
  static const std::string path = [] {
    const std::string copy = "/tmp/happyscreen-test-" + std::to_string(getpid()) + ".cfg";
    std::ofstream(copy) << std::ifstream("happyscreen.cfg").rdbuf();
    return copy;
  }();
  static const int cleanup = std::atexit([] { std::remove(path.c_str()); });
  return cleanup == 0 && Config::get_instance()->load(path);
}
