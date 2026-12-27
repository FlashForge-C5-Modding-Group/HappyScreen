#ifndef __DIAL_LIST_H__
#define __DIAL_LIST_H__

#include "lvgl/lvgl.h"

#include <functional>
#include <map>
#include <string>

// Things that run at a percentage: each with its value at the left, and a dial
// for the chosen one. With only one there is just the dial.
class DialList {
 public:
  enum class Control {
    Percent,
    Switch,  // only Off and On
    None,    // the printer runs it by itself: its value and nothing to set
  };

  // set is asked for a new value; the list shows it without waiting
  DialList(lv_obj_t *parent, const void *icon, lv_color_t colour,
           std::function<void(const std::string &key, int percent)> set);

  void clear();
  void add(const std::string &key, const std::string &name, Control control = Control::Percent);
  void finish();  // after the last add
  void show(const std::string &key, int percent);
  // a small line under the value, none when empty
  void show_note(const std::string &key, const std::string &text);
  // told which one the dial is for, on every change of it
  std::function<void(const std::string &key)> chosen;
  const std::string &current() const { return selected; }
  void set_colour(lv_color_t colour);
  // a line of the owner's between the dial and its presets
  lv_obj_t *add_line();

 private:
  struct Item {
    std::string name;
    lv_obj_t *row;
    lv_obj_t *value;
    lv_obj_t *note;
    int percent;
    Control control;
  };

  void select(const std::string &key);
  void show_dial(int percent);
  void change(const std::string &key, int percent);
  void change_all(int percent);

  std::function<void(const std::string &, int)> set;
  lv_obj_t *side;
  lv_obj_t *list;
  lv_obj_t *card;
  lv_obj_t *name_label;
  lv_obj_t *dial;
  lv_obj_t *value_label;
  lv_obj_t *note_label;
  lv_obj_t *presets;
  std::map<std::string, Item> items;
  std::string selected;
};

#endif  // __DIAL_LIST_H__
