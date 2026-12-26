#ifndef __STACK_GAME_H__
#define __STACK_GAME_H__

#include "button_container.h"
#include "lvgl/lvgl.h"

#include <vector>

// Another secret, behind a long press on the About page's prints: a layer slides
// over the tower and a tap prints it there. What hangs over is cut off, and a
// layer that misses the tower ends it.
class StackGame {
 public:
  StackGame();
  ~StackGame();

  void open();
  void close();
  void step();
  void drop();
  int score() const { return static_cast<int>(tower.size()) - 1; }  // the first was there
  bool over() const { return ended; }

 private:
  struct Layer {
    int x, w;
  };

  void restart();
  void next_layer();
  void show_score();
  lv_area_t area_of(const Layer &layer, int index) const;
  void draw(lv_event_t *e);

  lv_obj_t *page;
  ButtonContainer back_btn;
  lv_obj_t *field;
  lv_obj_t *message;
  lv_timer_t *timer;
  int layer_h;
  int width = 0;
  int height = 0;
  std::vector<Layer> tower;  // from the bed up
  Layer moving{};
  int speed = 0;  // of the moving one in a step; below zero to the left
  int best = 0;
  bool ended = false;
};

#endif  // __STACK_GAME_H__
