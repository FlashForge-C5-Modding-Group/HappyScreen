#ifndef __MMU_PANEL_H__
#define __MMU_PANEL_H__

#include "mmu_backend.h"
#include "filament_setup.h"
#include "tool_map_panel.h"
#include "button_container.h"
#include "colour_picker.h"
#include "websocket_client.h"
#include "notify_consumer.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// "RRGGBB", "#rrggbb" (any case) -> colour. false (and a placeholder grey in
// *out) when the string is not a colour. Shared with the spoolman table,
// which paints the same vendor hex strings.
bool parse_colour(const std::string &colour, lv_color_t *out);

// A round spool; only an outline when the colour is not known.
lv_obj_t *create_spool(lv_obj_t *parent, int size);
void paint_spool(lv_obj_t *spool, lv_color_t colour, bool known);

// shared with the print-start tool map:
// a dim sheet (cb on a tap outside) with a centred box, which it returns
lv_obj_t *create_popout(lv_obj_t **overlay, lv_event_cb_t cb, void *user_data);
void show_popout(lv_obj_t *overlay);
void hide_popout(lv_obj_t *overlay);
// a slot as a picker tile; by_name labels it by slot name, not tool
lv_obj_t *create_slot_tile(lv_obj_t *parent, const MmuSlot &slot, size_t idx, int width,
                           lv_event_cb_t cb, void *user_data, bool by_name = false);

// Vendor-agnostic MMU panel: renders the slots of whichever MmuBackend is
// active and drives it through the MmuBackend verbs only.
// the brands to choose from, given the config's
std::vector<std::string> offered_vendors(const std::string &configured);

class MmuPanel : public NotifyConsumer {
 public:
  MmuPanel(KWebSocketClient &ws, std::mutex &l);
  ~MmuPanel();

  // Probe compiled-in backends in registration order when Klipper connects.
  void add_backend(MmuBackend *b) { backends.push_back(b); }
  // Detect a supported backend; NULL leaves MMU unavailable.
  MmuBackend *select_backend();
  // names of the lanes holding spool_id, ", " separated
  std::string spool_lanes(int spool_id) const {
    return backend == NULL ? std::string() : backend->lanes_with_spool(spool_id);
  }
  // a long-pressed lane asks for a spool: the lane's name, its spool now (-1
  // for none), and what to call with the chosen spool (-1 clears)
  std::function<void(const std::string &, int, std::function<void(int)>)> pick_spool;
  std::function<void()> open_spoolman;
  void set_spoolman_available(bool available);
  // the backend's verbs, for the extruder page. caller must hold lv_lock.
  bool can_load(int slot) const { return backend != NULL && backend->can_load(slot); }
  bool can_unload(int slot) const { return backend != NULL && backend->can_unload(slot); }
  void load(int slot) {
    if (can_load(slot)) {
      backend->load(slot);
    }
  }
  void unload(int slot) {
    if (can_unload(slot)) {
      backend->unload(slot);
    }
  }
  bool bypassed() const { return bypass; }
  // the slots changed: loaded is an index into them, -1 for none, and detail
  // describes it. Called with lv_lock held; no slots means no MMU.
  std::function<void(const std::vector<MmuSlot> &slots, int loaded, const std::string &detail)> slots_changed;
  // sensors settle for a while after a connect; filament showing up in that
  // time was there all along and is not asked about
  uint32_t settle_ms = 60000;

  // build the UI into the MMU tab. caller must hold lv_lock.
  void create(lv_obj_t *parent);
  // pull current state after the initial subscribe. caller must hold lv_lock.
  void init_state();
  // Opens the print-start tool map for a file's metadata; print() runs from
  // its Print button. false when there is nothing to map: print directly.
  // Caller holds lv_lock.
  bool open_tool_map(const json &metadata, const std::string &filename,
                     std::function<void()> print);
  // Detach the backend and hide the panel. Caller must hold lv_lock.
  void clear();
  void consume(json &j);

  void handle_card(lv_event_t *e);
  void handle_status_bar(lv_event_t *e);
  void handle_page_prev(lv_event_t *e);
  void handle_page_next(lv_event_t *e);
  void handle_edit_action(lv_event_t *e);

  static void _handle_card(lv_event_t *e) {
    ((MmuPanel*)e->user_data)->handle_card(e);
  };

  static void _handle_status_bar(lv_event_t *e) {
    ((MmuPanel*)e->user_data)->handle_status_bar(e);
  };

  static void _handle_page_prev(lv_event_t *e) {
    ((MmuPanel*)e->user_data)->handle_page_prev(e);
  };

  static void _handle_page_next(lv_event_t *e) {
    ((MmuPanel*)e->user_data)->handle_page_next(e);
  };

  static void _handle_edit_action(lv_event_t *e) {
    ((MmuPanel*)e->user_data)->handle_edit_action(e);
  };

 private:
  // What a card stands for: a slot, a head, or both when the head has its own spool.
  struct Place {
    int slot = -1;
    int head = -1;
  };
  struct Page {
    std::vector<Place> rows[2];
    size_t pages = 1;
    bool wired = false;  // the units' slots above, the heads below, and wires between
    std::vector<int> shares;  // of the width, a head each, when every head is a column with its slots in it
  };
  struct Card {
    Place place;
    lv_obj_t *cont;
    lv_obj_t *title;     // NULL on a line without the room
    lv_obj_t *feed;      // direct or multiplexed, NULL where it is not said
    lv_obj_t *spool;     // NULL on a line, and on a head without a spool, which has a nozzle
    lv_obj_t *nozzle;
    lv_obj_t *swatch;    // the colour of a line in a head's column; NULL on the others
    bool many;           // of those, one of so many that it has to be brief
    lv_obj_t *material;
    lv_obj_t *vendor;    // NULL while no slot has one
    lv_obj_t *left;      // a bar of what remains, NULL on a line
    lv_obj_t *left_text;
  };

  void refresh();
  void populate();
  Page page(size_t number) const;
  void rebuild_grid(const Page &page);
  void dress_card(lv_obj_t *box);
  void build_line(Card &card, lv_obj_t *parent);
  int loaded_into(int head) const;  // the unit's slot in a head, -1 for none
  void draw_wires(lv_event_t *e) const;
  void draw_columns(lv_layer_t *layer) const;
  void update_nav(size_t total_pages);

  // Full-screen native panels
  void create_edit_screen();
  void open_edit(int idx);
  void close_edit();
  void update_edit_preview();

  // dim sheet + centred box, shared by the popouts; returns the box
  lv_obj_t *create_popout(lv_obj_t **overlay);
  lv_color_t slot_colour(const MmuSlot &slot, bool *valid);
  bool is_backup_slot(int idx) const;

  KWebSocketClient &ws;
  ToolMapPanel tool_map;
  FilamentSetup setup;
  std::vector<MmuBackend*> backends;
  MmuBackend *backend;
  lv_obj_t *cont;

  // Main Tab Spool Grid
  lv_obj_t *header_row;
  lv_obj_t *status_bar;
  lv_obj_t *status_label;
  std::unique_ptr<ButtonContainer> spoolman_btn;
  bool spoolman_available = false;
  lv_obj_t *cards_row1;
  lv_obj_t *wires;
  lv_obj_t *cards_row2;
  lv_obj_t *nav_row;
  lv_obj_t *nav_prev_btn;
  lv_obj_t *nav_next_btn;
  lv_obj_t *nav_label;
  std::vector<Card> visible_cards;
  size_t current_page;
  std::string built_shape;  // what the current cards were built for
  std::string wires_shown;

  // Full-Screen Native Spool Edit Panel (attached to lv_screen_active())
  lv_obj_t *edit_panel_cont;
  lv_obj_t *edit_ring;         // what is left, round the spool
  lv_obj_t *edit_spool;
  lv_obj_t *edit_material_lbl;
  lv_obj_t *edit_colour_lbl;
  lv_obj_t *edit_left_lbl;     // grams and percent
  lv_obj_t *edit_feed_lbl;     // which slots share its head
  lv_obj_t *edit_backup_lbl;   // which slots stand in for which
  // built with the edit screen rather than in the constructor, hence pointers
  std::unique_ptr<ButtonContainer> edit_load_btn;    // Load, Swap or Unload
  std::unique_ptr<ButtonContainer> edit_eject_btn;
  std::unique_ptr<ButtonContainer> edit_set_btn;     // opens the guided filament setup
  std::unique_ptr<ButtonContainer> edit_spool_btn;   // picks one of Spoolman's spools
  std::unique_ptr<ButtonContainer> edit_map_btn;     // which tool prints from this slot
  std::unique_ptr<ButtonContainer> edit_backup_btn;  // infinite spool assignment
  std::unique_ptr<ButtonContainer> edit_back_btn;
  std::vector<std::string> materials;  // /mmu/materials
  std::vector<std::string> vendors;    // /mmu/vendors
  void open_setup(int idx, bool inserted);

  // Tool picker popout: which T(n) prints from the edited slot
  lv_obj_t *map_picker;
  lv_obj_t *map_picker_list;
  void open_map_picker();
  void close_map_picker();
  void handle_map_pick(lv_event_t *e);
  static void _handle_map_pick(lv_event_t *e) { ((MmuPanel*)e->user_data)->handle_map_pick(e); }
  std::vector<int> mappable_tools() const;

  // Filament put in while the printer rests: offer to set it up. Slots are
  // remembered by name; the backend may forget a spool once it is taken out.
  struct Seen {
    bool filament = false;
    FilamentSetup::Filament last;
  };
  std::map<std::string, Seen> seen;
  uint32_t seen_since = 0;
  std::vector<std::string> to_ask;
  void watch_inserts();
  void ask_next();

  // Backup picker popout: choose which slot this one backs up
  lv_obj_t *backup_picker;
  lv_obj_t *backup_picker_list;
  std::vector<lv_obj_t*> backup_pick_btns;
  std::vector<std::string> backup_pick_names; // slot each tile was built for
  void open_backup_picker();
  void close_backup_picker();

  ColourPicker colour_picker;

  int edit_slot_idx;
  // slots are addressed by index but the backend rebuilds that vector on every
  // refresh, so the open edit screen is pinned by name and re-resolved instead
  std::string edit_slot_name;

  // local copy of the active backend's state, refreshed before each redraw
  std::vector<MmuSlot> slots;
  int loaded_idx;
  int moving_idx = -1;  // the slot the activity is about
  MmuActivity activity;
  std::string message;
  std::string dismissed_message; // tapped away locally; cleared when it changes
  bool message_error;            // banner is a fault, not information
  bool error_state;
  bool bypass;
  bool spoolman_active = false; // weights only mean something via spoolman
  bool weight_active = false;   // ... or when the backend counts them down
  // percent of the spool left, -1 when no weight is known
  int remaining_pct(const MmuSlot &slot) const;
  // "Loading ACE 3 into head T0..."
  std::string activity_line() const;
  // "#12 94%", as far as it is known
  std::string left_text(const MmuSlot &slot) const;
  // material and what is left of it
  std::string describe(const MmuSlot &slot) const;
  bool card_long_pressed = false; // its release still clicks
  void pick_spool_for(int idx);
};

#endif // __MMU_PANEL_H__
