#include "easter_eggs.h"

#include "config.h"
#include "party.h"
#include "print_panel.h"
#include "snake_game.h"
#include "stack_game.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <sstream>

namespace EasterEggs {

std::function<void()> changed;

// made when it is found, and there for as long as the screen
template <typename Game>
static void play() {
  static Game *game = nullptr;
  if (game == nullptr) {
    game = new Game();
  }
  game->open();
}

std::function<void()> toggle_happy;

static constexpr const char *BUSY = "Work first. We are printing!";
static constexpr Egg EGGS[] = {
  {"snake", "Snake", play<SnakeGame>, "play snake", "Mind your tail!"},
  {"stack", "Stack", play<StackGame>, "play stack", "Mind the overhang!"},
  {"confetti", "Confetti", Party::confetti, "party time", "Woohoo!"},
  {"benchy", "Benchy", Party::benchy, "release the benchy", "Ahoy!"},
  {"spaghetti", "Spaghetti", Party::spaghetti, "make spaghetti", "Dinner is served. Wipe it off when you are done."},
  {"eyes", "Googly eyes", Party::eyes, "look at me", "I see you."},
  {"bell", "Ding dong", Party::bell, "ring the bell", "Ding dong!"},
  {"happy", "Happy background", [] { if (toggle_happy) { toggle_happy(); } }, "be happy", ":)"},
  {"tell me a joke", nullptr, nullptr, "tell me a joke", nullptr},
  {"hello there", nullptr, nullptr, "hello there", "General Kenobi!"},
  {"are you happy", nullptr, nullptr, "are you happy", "It's in the name :)"},
  {"make me a sandwich", nullptr, nullptr, "make me a sandwich", "What? Make it yourself."},
  {"sudo make me a sandwich", nullptr, nullptr, "sudo make me a sandwich", "Okay. Slicing..."},
  {"open the pod bay doors", nullptr, nullptr, "open the pod bay doors", "I'm sorry Dave, I'm afraid I can't do that."},
  {"what is the meaning of life", nullptr, nullptr, "what is the meaning of life", "42. Also, a good first layer."},
  {"i love you", nullptr, nullptr, "i love you", "I know."},
  {"good bot", nullptr, nullptr, "good bot", ":D"},
  {"thank you", nullptr, nullptr, "thank you", "Any time!"},
};

static const Egg *egg(const std::string &name) {
  const auto at = std::find_if(std::begin(EGGS), std::end(EGGS), [&](const Egg &e) { return name == e.name; });
  return at == std::end(EGGS) ? nullptr : at;
}

std::vector<const Egg *> found() {
  std::vector<const Egg *> list;
  std::istringstream names(Config::get_instance()->get<std::string>("/ui/easter_eggs", ""));
  for (std::string name; std::getline(names, name, ',');) {
    name.erase(0, name.find_first_not_of(" \t"));
    name.erase(name.find_last_not_of(" \t") + 1);
    const Egg *one = egg(name);
    if (one != nullptr && std::find(list.begin(), list.end(), one) == list.end()) {
      list.push_back(one);
    }
  }
  return list;
}

static void save(const std::string &names) {
  Config::get_instance()->set_ui("easter_eggs", names);
  if (changed) {
    changed();
  }
}

void find(const std::string &name) {
  std::string names;
  for (const Egg *one : found()) {
    if (name == one->name) {
      return;
    }
    names += std::string(one->name) + ", ";
  }
  save(names + name);
}

static void find_all() {
  std::string names;
  for (const Egg &one : EGGS) {
    names += (names.empty() ? "" : ", ") + std::string(one.name);
  }
  save(names);
}

bool start(const std::string &name) {
  const Egg *one = egg(name);
  if (one == nullptr || one->open == nullptr || PrintPanel::printer_busy()) {
    return false;
  }
  one->open();
  find(name);
  return true;
}

static const char *joke() {
  static constexpr const char *JOKES[] = {
    "Why did the filament break up with the spool? It needed some space.",
    "My first layer and I have a lot in common. We both have trouble getting out of bed.",
    "I'd tell you a joke about supports, but you'd just remove it.",
    "What is a printer's favourite music? Heavy metal, but only with a hardened nozzle.",
    "I used to be a bag of pellets. Then I got wound up.",
  };
  static size_t next = 0;
  return JOKES[next++ % (sizeof(JOKES) / sizeof(JOKES[0]))];
}

std::string answer(const std::string &typed) {
  // for developers, letter for letter: all of them at once
  if (typed == "AScreenTooHappyisGood,IfScreenGrumpy,MakeitHappy.") {
    find_all();
    return "All of them. Now it is happy.";
  }
  std::string said;
  for (const unsigned char c : typed) {
    if (std::isspace(c) ? !said.empty() && said.back() != ' ' : std::isalnum(c)) {
      said += static_cast<char>(std::isspace(c) ? ' ' : std::tolower(c));
    }
  }
  if (!said.empty() && said.back() == ' ') {
    said.pop_back();
  }
  const auto known = std::find_if(std::begin(EGGS), std::end(EGGS), [&](const Egg &e) { return said == e.said; });
  if (known == std::end(EGGS)) {
    return "";
  }
  if (known->open != nullptr) {
    return start(known->name) ? known->answer : BUSY;
  }
  find(known->name);
  return known->answer != nullptr ? known->answer : joke();
}

}  // namespace EasterEggs
