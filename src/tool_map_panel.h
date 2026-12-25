#ifndef __TOOL_MAP_PANEL_H__
#define __TOOL_MAP_PANEL_H__

#include "mmu_backend.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <string>
#include <vector>

// Print-start tool mapping: a popout with a row per tool the file uses and a
// column per spool with filament in; a tap where they cross picks that spool.
// Picks are held until Print, which sends them through MmuBackend::map_tool();
// Cancel sends nothing. It exists only while it is open.
class ToolMapPanel {
 public:
  ~ToolMapPanel() { close(); }

  // caller holds lv_lock; print() starts the job after the popout closes
  void open(MmuBackend *backend, const std::vector<MmuFileTool> &tools,
            const std::string &filename, std::function<void()> print);
  void close();
  bool is_open() const { return overlay != NULL; }
  void update();  // backend state changed; caller holds lv_lock

 private:
  struct Row {
    lv_obj_t *note;                // what is wrong with the pick, or the weight it takes
    std::vector<lv_obj_t *> cells;  // per column
  };

  static void on_action(lv_event_t *e);
  static void on_cell(lv_event_t *e);
  void build();
  std::string slots_shown() const;  // changes when the columns have to be redrawn
  void assign(size_t t, int slot);
  std::vector<int> suggested() const;
  bool can_share() const { return backend->can_share_slot() || backend->can_allow_sharing(); }

  MmuBackend *backend = NULL;
  std::vector<MmuFileTool> tools;
  std::vector<int> want;     // picked slot per tool, -1 none
  std::vector<int> best;     // suggested() for the spools there are now
  std::vector<int> columns;  // the slot in each column
  std::string drawn;         // slots_shown() at the last build
  std::vector<Row> rows;     // per tool
  std::string title;
  std::function<void()> print;

  lv_obj_t *overlay = NULL;
  lv_obj_t *box = NULL;
  lv_obj_t *auto_btn = NULL;
  lv_obj_t *print_btn = NULL;
};

#endif // __TOOL_MAP_PANEL_H__
