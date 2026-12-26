#include "easter_eggs.h"

#include "party.h"
#include "print_panel.h"
#include "snake_game.h"
#include "stack_game.h"

#include <algorithm>
#include <cctype>
#include <cstddef>

namespace EasterEggs {

// made when it is found, and there for as long as the screen
template <typename Game>
static bool play() {
  static Game *game = nullptr;
  if (PrintPanel::printer_busy()) {
    return false;
  }
  if (game == nullptr) {
    game = new Game();
  }
  game->open();
  return true;
}

bool play_snake() { return play<SnakeGame>(); }
bool play_stack() { return play<StackGame>(); }

bool party(void (*show)()) {
  if (PrintPanel::printer_busy()) {
    return false;
  }
  show();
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
  std::string said;
  for (const unsigned char c : typed) {
    if (std::isspace(c) ? !said.empty() && said.back() != ' ' : std::isalnum(c)) {
      said += static_cast<char>(std::isspace(c) ? ' ' : std::tolower(c));
    }
  }
  if (!said.empty() && said.back() == ' ') {
    said.pop_back();
  }
  if (said == "play snake") {
    return play_snake() ? "Mind your tail!" : "Work first. We are printing!";
  }
  if (said == "play stack") {
    return play_stack() ? "Mind the overhang!" : "Work first. We are printing!";
  }
  static constexpr struct {
    const char *said;
    void (*show)();
    const char *answer;
  } SHOWS[] = {
    {"party time", Party::confetti, "Woohoo!"},
    {"release the benchy", Party::benchy, "Ahoy!"},
    {"make spaghetti", Party::spaghetti, "Dinner is served. Wipe it off when you are done."},
    {"look at me", Party::eyes, "I see you."},
  };
  for (const auto &known : SHOWS) {
    if (said == known.said) {
      return party(known.show) ? known.answer : "Work first. We are printing!";
    }
  }
  if (said == "tell me a joke") {
    return joke();
  }
  static constexpr struct {
    const char *said;
    const char *answer;
  } ANSWERS[] = {
    {"hello there", "General Kenobi!"},
    {"are you happy", "It's in the name :)"},
    {"make me a sandwich", "What? Make it yourself."},
    {"sudo make me a sandwich", "Okay. Slicing..."},
    {"open the pod bay doors", "I'm sorry Dave, I'm afraid I can't do that."},
    {"what is the meaning of life", "42. Also, a good first layer."},
    {"i love you", "I know."},
    {"good bot", ":D"},
    {"thank you", "Any time!"},
  };
  for (const auto &known : ANSWERS) {
    if (said == known.said) {
      return known.answer;
    }
  }
  return "";
}

}  // namespace EasterEggs
