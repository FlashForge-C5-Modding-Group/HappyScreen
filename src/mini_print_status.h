#ifndef __MINI_PRINT_STATUS__
#define __MINI_PRINT_STATUS__

#include "lvgl/lvgl.h"
#include <string>

// a box for a print's preview, its only child, which keeps filling it
lv_obj_t *create_preview_box(lv_obj_t *parent);
void fit_preview(lv_obj_t *box);

class MiniPrintStatus {
 public:
  MiniPrintStatus(lv_obj_t *parent,
		  lv_event_cb_t cb,
		  void* user_data);

  ~MiniPrintStatus();

  void show();
  void hide();
  // shown whenever this card is not
  void set_idle_card(lv_obj_t *card);
  lv_obj_t *get_container();

  void update_name(const std::string &name);
  void update_eta(std::string &eta_str);
  // after the state: "Done at 14:35", or why it is paused; "" for nothing
  void update_note(const std::string &text);
  void update_status(std::string &status_str);
  void update_progress(int p);
  void update_img(const std::string &img_path, size_t twidth);
  void reset();

 private:
  void show_status();

  lv_obj_t *cont;
  lv_obj_t *idle_card = nullptr;
  lv_obj_t *thumb_box;
  lv_obj_t *thumb;
  lv_obj_t *text;
  lv_obj_t *status_label;
  lv_obj_t *name_label;
  lv_obj_t *figures;
  lv_obj_t *percent_label;
  lv_obj_t *eta_icon;
  lv_obj_t *eta_label;
  lv_obj_t *progress_bar;
  std::string status;
  std::string eta;
  std::string note;
};

#endif //__MINI_PRINT_STATUS__
