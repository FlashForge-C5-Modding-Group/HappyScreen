#ifdef HAPPY_PLUGINS
#include "plugin_uses.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <sstream>
#include <sys/stat.h>
#include <vector>

namespace {

constexpr size_t MOST_FILES = 100;
constexpr off_t MOST_BYTES = 1024 * 1024;  // of a file: nobody writes that much by hand
constexpr size_t MOST_NAMES = 20, MOST_NAME = 48;

struct Token {
  char kind;  // 'n'ame, 's'tring, 'c'oncatenation, 0 at the end, or the character itself
  std::string text;
};

bool ends_with(const std::string &text, const char *end) {
  const size_t length = std::strlen(end);
  return text.size() > length && text.compare(text.size() - length, length, end) == 0;
}

// Where "[[" or "[==[" at i ends, npos when there is none. Its text is in *inside.
size_t long_bracket(const std::string &s, size_t i, std::string *inside) {
  size_t open = i + 1;
  while (open < s.size() && s[open] == '=') {
    open++;
  }
  if (s[i] != '[' || open >= s.size() || s[open] != '[') {
    return std::string::npos;
  }
  const std::string close = "]" + std::string(open - i - 1, '=') + "]";
  const size_t end = std::min(s.find(close, open + 1), s.size());
  if (inside != nullptr) {
    *inside = s.substr(open + 1, end - open - 1);
  }
  return std::min(end + close.size(), s.size());
}

// Lua's words, without comments and numbers
std::vector<Token> tokens_of(const std::string &s) {
  std::vector<Token> tokens;
  const auto letter = [&s](size_t i) { return i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'); };
  for (size_t i = 0; i < s.size();) {
    const char c = s[i];
    std::string text;
    if (std::isspace(static_cast<unsigned char>(c))) {
      i++;
    } else if (s.compare(i, 2, "--") == 0) {
      const size_t end = i + 2 < s.size() ? long_bracket(s, i + 2, nullptr) : std::string::npos;
      i = end != std::string::npos ? end : std::min(s.find('\n', i), s.size());
    } else if (c == '"' || c == '\'') {
      for (i++; i < s.size() && s[i] != c && s[i] != '\n'; i++) {
        if (s[i] == '\\' && i + 1 < s.size()) {
          i++;
          text += s[i] == 'n' ? '\n' : s[i];
        } else {
          text += s[i];
        }
      }
      i++;
      tokens.push_back({'s', text});
    } else if (s.compare(i, 2, "..") == 0) {
      i = std::min(s.find_first_not_of('.', i), s.size());
      tokens.push_back({'c', ""});
    } else if (std::isdigit(static_cast<unsigned char>(c))) {
      while (letter(i) || (i < s.size() && s[i] == '.' && s.compare(i, 2, "..") != 0)) {
        i++;
      }
    } else if (letter(i)) {
      while (letter(i)) {
        text += s[i++];
      }
      tokens.push_back({'n', text});
    } else {
      const size_t end = long_bracket(s, i, &text);
      if (end != std::string::npos) {
        tokens.push_back({'s', text});
        i = end;
      } else {
        tokens.push_back({c, ""});
        i++;
      }
    }
  }
  return tokens;
}

struct Files {
  std::vector<std::string> lua;
  bool python = false;
};

void look(const std::string &folder, int depth, Files *files) {
  DIR *dir = opendir(folder.c_str());
  if (dir == nullptr) {
    return;
  }
  while (const dirent *entry = readdir(dir)) {
    const std::string name = entry->d_name, path = folder + "/" + name;
    struct stat info;
    if (name[0] == '.' || files->lua.size() >= MOST_FILES || stat(path.c_str(), &info) != 0) {
      continue;
    }
    if (S_ISDIR(info.st_mode) && depth > 0) {
      look(path, depth - 1, files);
    } else if (S_ISREG(info.st_mode) && ends_with(name, ".lua") && info.st_size <= MOST_BYTES) {
      files->lua.push_back(path);
    }
    files->python = files->python || ends_with(name, ".py");
  }
  closedir(dir);
}

class Scan {
 public:
  Scan(const std::string &source, bool python_there, PluginUses *u)
    : tokens(tokens_of(source)), has_python(python_there), uses(*u) {}

  void run() {
    for (size_t i = 0; i < tokens.size(); i++) {
      const char before = i > 0 ? tokens[i - 1].kind : 0;
      if (is(i, "printer") && before != '.' && before != ':') {
        printer(i);
      } else if (is(i, "app") && before != '.' && (at(i + 1).kind == '{' || at(i + 1).kind == '(')) {
        app(i + 1);
      }
    }
  }

 private:
  const Token &at(size_t i) const {
    static const Token end{0, ""};
    return i < tokens.size() ? tokens[i] : end;
  }
  bool is(size_t i, const char *name) const { return at(i).kind == 'n' && at(i).text == name; }

  void add(const char *kind, const std::string &name = "") {
    auto &names = uses[kind];
    if (name.empty() || names.size() >= MOST_NAMES) {
      return;
    }
    std::string clean;
    for (const char c : name.substr(0, MOST_NAME)) {
      clean += c > ' ' && c <= '~' ? c : '?';
    }
    names.insert(clean);
  }

  // The first text among a call's arguments: "G28", ("G1 X%d"):format(x) or
  // string.format("G1 X%d", x)
  const std::string *first_text(size_t i) const {
    for (const size_t end = i + 8; i < end; i++) {
      const Token &token = at(i);
      if (token.kind == 's') {
        return &token.text;
      }
      if (token.kind != '(' && token.kind != '.' && !is(i, "string") && !is(i, "format")) {
        break;
      }
    }
    return nullptr;
  }

  void printer(size_t i) {
    if (at(i + 1).kind == '=') {
      return;  // something else by that name
    }
    const bool field = at(i + 1).kind == '.';
    if (field && (is(i + 2, "watch") || is(i + 2, "printing"))) {
      return;
    }
    if (field && is(i + 2, "gcode")) {
      add("gcode");
      if (const auto *text = first_text(i + 3)) {
        std::istringstream lines(*text);
        for (std::string line; std::getline(lines, line);) {
          std::string command;
          std::istringstream(line) >> command;
          add("gcode", command);
        }
      }
    } else if (field && is(i + 2, "call")) {
      add("moonraker");
      if (const auto *text = first_text(i + 3)) {
        add("moonraker", *text);
      }
    } else {
      add("gcode");  // handed on under another name: it can be either
      add("moonraker");
    }
  }

  // app {run = "paint.py"}, or "plasma-" .. ui.arch
  void app(size_t i) {
    int depth = 0;
    for (; i < tokens.size(); i++) {
      const char kind = tokens[i].kind;
      depth += kind == '{' || kind == '(' ? 1 : kind == '}' || kind == ')' ? -1 : 0;
      if (depth <= 0) {
        break;
      }
      if (is(i, "run") && at(i + 1).kind == '=' && at(i + 2).kind == 's') {
        const std::string &file = at(i + 2).text;
        const bool goes_on = at(i + 3).kind == 'c';
        add(goes_on ? "native" : app_kind(file), goes_on ? file + "*" : file);
        return;
      }
    }
    add("native");
    if (has_python) {
      add("python");
    }
  }

  const std::vector<Token> tokens;
  const bool has_python;
  PluginUses &uses;
};

}  // namespace

const char *app_kind(const std::string &file) {
  return ends_with(file, ".py") ? "python" : "native";
}

PluginUses plugin_uses(const std::string &folder, const std::string &main) {
  Files files;
  look(folder, 3, &files);
  if (!ends_with(main, ".lua")) {
    files.lua.push_back(folder + "/" + main);
  }
  PluginUses uses;
  for (const auto &path : files.lua) {
    std::ifstream in(path, std::ios::binary);
    Scan(std::string(std::istreambuf_iterator<char>(in), {}), files.python, &uses).run();
  }
  return uses;
}
#endif
