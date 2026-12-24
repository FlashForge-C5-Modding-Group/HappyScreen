#ifndef __SNAKE_GAME_H__
#define __SNAKE_GAME_H__

#include "button_container.h"
#include "lvgl/lvgl.h"

#include <vector>

// A secret, behind a long press on the About page's banner: a filament that
// eats spools and takes on their colours. It is steered by the pad beside it
// or towards a finger on the field, leaves at one edge to come in at the other,
// and only its own tail ends it.
class SnakeGame {
 public:
  SnakeGame();
  ~SnakeGame();

  void open();
  void close();
  // up, down, left or right, whichever it can turn to; two in a row are kept
  void turn(int dx, int dy);
  void step();
  int score() const { return static_cast<int>(colours.size()) - START; }
  bool over() const { return ended; }

 private:
  static constexpr int START = 4;
  struct Cell {
    int x, y;
    bool operator==(const Cell &other) const { return x == other.x && y == other.y; }
  };

  void restart();
  void place_spool();
  void show_score();
  void touch(const lv_point_t &point);
  void draw(lv_event_t *e);
  lv_area_t area_of(const Cell &cell) const;
  void redraw(const Cell &cell);

  lv_obj_t *page;
  ButtonContainer back_btn;
  lv_obj_t *body;
  lv_obj_t *field;
  lv_obj_t *pad;
  lv_obj_t *message;
  lv_timer_t *timer;
  int cell_px;
  int columns = 1;
  int rows = 1;
  std::vector<Cell> cells;           // the head first
  std::vector<lv_color_t> colours;   // of each, from the head back
  Cell spool{};
  lv_color_t spool_colour{};
  Cell direction{1, 0};
  std::vector<Cell> turns;  // to take next
  int best = 0;
  bool ended = false;
};

#endif  // __SNAKE_GAME_H__
