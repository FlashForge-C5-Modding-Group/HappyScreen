#ifndef __SPOOLMAN_PANEL_H__
#define __SPOOLMAN_PANEL_H__

#include "websocket_client.h"
#include "notify_consumer.h"
#include "button_container.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// just what the list shows and acts on; spoolman's full record is dropped once
// these are read from it
struct SpoolRec {
  uint32_t id = 0;
  std::string name;      // "Vendor Filament"
  std::string material;
  std::string colour;    // spoolman's color_hex, "" when unset
  double weight = 0;     // grams remaining
  double full = 0;       // grams on it when new, 0 when unknown
  double length = 0;     // metres remaining
  bool archived = false;
};

class SpoolmanPanel {
 public:
  SpoolmanPanel(KWebSocketClient &c, std::mutex &l);
  ~SpoolmanPanel();

  // Embed the list in main navigation; MMU browsing and picking use the screen.
  void attach(lv_obj_t *parent);
  void detach();
  void init();
  void foreground();
  void background();
  // the list, to pick a spool for an MMU lane: done gets the spool id, or -1
  // when the lane's own spool is tapped again. caller holds lv_lock
  void pick(const std::string &lane, int current_spool, std::function<void(int)> done);
  // "Lane 1, Lane 3" for a spool id, from the MMU; unset without one
  std::function<std::string(int)> lanes_of;

 private:
  enum class Sort { Id, Name, Material, Weight };

  // sort and redraw. caller must hold lv_lock
  void repopulate();
  void handle_active_id_update(json &j);
  void handle_row();
  void draw_rows(lv_event_t *e);
  void draw_row(lv_layer_t *ctx, uint32_t index, const lv_area_t &row);
  void end_pick();
  void hide();
  void set_title();
  void open_sheet(const SpoolRec &spool);
  void close_sheet();
  void set_archived(uint32_t id, bool archived);
  static void on_reload(lv_event_t *e);
  static void on_back(lv_event_t *e);
  static void on_sort(lv_event_t *e);
  static void on_archived(lv_event_t *e);
  static void on_sheet(lv_event_t *e);

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *cont;
  lv_obj_t *tab_parent = NULL;
  lv_obj_t *header;
  ButtonContainer back_btn;
  lv_obj_t *archived_btn;  // only while there are archived spools
  lv_obj_t *sort_btn;
  ButtonContainer reload_btn;
  lv_obj_t *body;
  lv_obj_t *spool_table;   // one empty cell per spool; draw_row paints them
  lv_obj_t *empty_label;
  lv_obj_t *sheet = NULL;  // the tapped spool, while it is open
  lv_obj_t *use_btn = NULL;
  lv_obj_t *archive_btn = NULL;
  uint32_t sheet_id = 0;
  std::string pick_lane;
  std::function<void(int)> pick_done;
  int pick_current = -1;   // the spool already in the lane being picked for
  bool listening = false;
  bool show_archived = false;
  int32_t active_id = -1;
  Sort sort = Sort::Id;
  std::map<uint32_t, SpoolRec> spools;
  std::vector<uint32_t> rows;  // the spool in each row
};

#endif // __SPOOLMAN_PANEL_H__
