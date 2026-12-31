#include "i18n.h"
#include "android_app.h"
#include "languages.h"
#include "hv/json.hpp"

#include <cctype>
#include <algorithm>
#include <cstring>
#include <deque>
#include <experimental/filesystem>
#include <fstream>
#include <unordered_map>

#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace fs = std::experimental::filesystem;
using json = nlohmann::json;

namespace {

using Table = std::unordered_map<std::string, std::string>;

constexpr const char *NAME_KEY = "_language";

// The code is written in English with some Canadian spelling: what is spelt
// another way, for the English of each country. tools/check_languages.py looks
// for what is missing here.
constexpr const char *AMERICAN[][2] = {
  {"Colour", "Color"},
  {"Colour: {}", "Color: {}"},
  {"Second colour", "Second color"},
  {"Tile colours", "Tile colors"},
  {"Match colours", "Match colors"},
  {"Choose material and colour", "Choose material and color"},
  {"{}: which colour is the {}?", "{}: which color is the {}?"},
  {"No colour", "No color"},
  {"Different colour", "Different color"},
  {"Grey", "Gray"},
  {"Cancelled {}", "Canceled {}"},
};
constexpr const char *CANADIAN[][2] = {
  {"Center", "Centre"},
};

Table table;
std::string active = "en";

struct ButtonMap {
  std::vector<std::string> english;
  std::vector<const char *> shown;
};
// a deque so a map keeps its address when another is added
std::deque<ButtonMap> button_maps;

void refresh_map(ButtonMap &m) {
  for (size_t i = 0; i < m.english.size(); i++) {
    m.shown[i] = I18n::tr(m.english[i].c_str());
  }
}

bool read_json(const std::string &path, json &out) {
  std::ifstream in(path);
  if (!in) {
    return false;
  }
  out = json::parse(in, nullptr, false);
  return out.is_object();
}

// languages/ beside the program, or where the Android app unpacks its own
std::string default_dir() {
#ifdef __ANDROID__
  return AndroidApp::files_dir() + "/languages";
#else
  return (fs::canonical("/proc/self/exe").parent_path() / "languages").string();
#endif
}

bool read_language(const std::string &code, const std::string &dir, json &out) {
  if (dir.empty()) {
    if (const auto *built_in = Languages::find(code + ".json")) {
      out = json::parse(built_in->data, built_in->end, nullptr, false);
      return out.is_object();
    }
  }
  return read_json((fs::path(dir.empty() ? default_dir() : dir) / (code + ".json")).string(), out);
}

}  // namespace

namespace I18n {

const char *tr(const char *text) {
  if (text == nullptr || table.empty()) {
    return text;
  }
  const auto found = table.find(text);
  if (found != table.end()) {
    return found->second.c_str();
  }

  // "Extruder 0", "Head T1": translate the name and keep the number. In the
  // table, the result outlives this call.
  const std::string whole(text);
  const size_t space = whole.find_last_of(' ');
  if (space == std::string::npos || space == 0) {
    return text;
  }
  const size_t number = space + (whole[space + 1] == 'T' ? 2 : 1);
  if (number >= whole.size() || whole.find_first_not_of("0123456789", number) != std::string::npos) {
    return text;
  }
  const auto name = table.find(whole.substr(0, space));
  if (name == table.end()) {
    return text;
  }
  return table.emplace(whole, name->second + whole.substr(space)).first->second.c_str();
}

const char **map(const char *const *english) {
  std::vector<std::string> keys;
  for (size_t i = 0; english[i][0] != '\0'; i++) {
    keys.emplace_back(english[i]);
  }

  for (ButtonMap &m : button_maps) {
    if (m.english == keys) {
      return m.shown.data();
    }
  }
  ButtonMap &m = button_maps.emplace_back();
  m.english = std::move(keys);
  m.shown.assign(m.english.size() + 1, "");
  refresh_map(m);
  return m.shown.data();
}

std::vector<Language> available(const std::string &dir) {
  std::vector<Language> languages;
  if (dir.empty()) {
    for (const auto *file = Languages::begin(); file != Languages::end(); ++file) {
      if (file->language[0] != '\0') {
        languages.push_back({fs::path(file->name).stem().string(), file->language});
      }
    }
  }
  std::error_code ec;
  for (const auto &entry : fs::directory_iterator(dir.empty() ? default_dir() : dir, ec)) {
    // older versions had theirs there: what the program has goes first
    if (entry.path().extension() != ".json" ||
        (dir.empty() && Languages::find(entry.path().filename().string()) != nullptr)) {
      continue;
    }
    const std::string code = entry.path().stem().string();
    json file;
    if (code == "en" || code == "en-CA" || !read_json(entry.path().string(), file)) {
      continue;
    }
    const auto name = file.find(NAME_KEY);
    if (name != file.end() && name->is_string()) {
      languages.push_back({code, name->get<std::string>()});
    }
  }
  std::sort(languages.begin(), languages.end(),
            [](const Language &a, const Language &b) { return a.name < b.name; });
  languages.insert(languages.begin(), {{"en", "English (US)"}, {"en-CA", "English (Canada)"}});
  return languages;
}

const std::string &current() {
  return active;
}

size_t loaded_strings() {
  return table.size();
}

std::string from_web(const std::string &locale) {
  std::string code = locale.substr(0, locale.find_first_of("-_"));
  for (char &c : code) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  if (code == "cz") {
    return "cs";  // Mainsail names it after the country
  }
  return code == "default" ? "" : code;
}

bool load(const std::string &code, const std::string &dir) {
  Table next;
  {
    json file;
    if (!read_language(code, dir, file)) {
      // English is the text in the code, so it works without a file
      if (code == "en") {
        for (const auto &text : AMERICAN) {
          next.emplace(text[0], text[1]);
        }
      } else if (code == "en-CA") {
        for (const auto &text : CANADIAN) {
          next.emplace(text[0], text[1]);
        }
      } else {
        return false;
      }
      file = json::object();
    }
    for (auto it = file.begin(); it != file.end(); ++it) {
      if (it.key() != NAME_KEY && it->is_string()) {
        next.emplace(it.key(), it->get<std::string>());
      }
    }
  }  // the parsed file is gone before the old table goes

  table.swap(next);
  active = code;
  for (ButtonMap &m : button_maps) {
    refresh_map(m);
  }

  // releases the previous language; nothing points into it any more
  Table().swap(next);
#ifdef __GLIBC__
  malloc_trim(0);
#endif
  return true;
}

}  // namespace I18n
