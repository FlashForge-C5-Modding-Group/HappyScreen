#ifndef __FILE_PANEL_H__
#define __FILE_PANEL_H__

#include "lvgl/lvgl.h"
#include "button_container.h"
#include "hv/json.hpp"

#include <string>

using json = nlohmann::json;

class FilePanel {
 public:
  FilePanel(lv_obj_t *parent);
  ~FilePanel();

  void clear_view(const std::string &gcode_path, const char *message = "Loading details...");
  void refresh_view(json &j, const std::string &gcode_path, const std::string &thumbnail_path);
  void show_note(const std::string &note);  // a line under the details, with recolour codes
  lv_obj_t *get_container();
  lv_obj_t *actions() { return action_row; }  // where the page's buttons go

 private:
  void show_details(bool shown);

  lv_obj_t *file_cont;
  lv_obj_t *thumbnail_box;
  lv_obj_t *thumbnail;
  lv_obj_t *text;
  lv_obj_t *details;         // all but the actions; scrolls when a long name and many tools need it
  lv_obj_t *fname_label;
  lv_obj_t *facts;
  lv_obj_t *fact_labels[4];  // time, weight, layers, date
  lv_obj_t *filaments;       // a chip per tool, in its colour
  lv_obj_t *message_label;
  lv_obj_t *action_row;
};

#endif // __FILE_PANEL_H__
