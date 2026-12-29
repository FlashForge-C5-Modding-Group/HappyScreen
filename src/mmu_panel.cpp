#include "mmu_panel.h"
#include "notification_banner.h"
#include "mmu_tools.h"
#include "config.h"
#include "draw.h"
#include "icons.h"
#include "state.h"
#include "logger.h"
#include "theme.h"
#include "utils.h"
#include "simple_dialog.h"

#include <algorithm>
#include <cctype>
#include <numeric>
#include <cstdlib>
#include <iterator>

// every size, colour, shared style and widget factory this panel draws with
using namespace Theme;

// "PLA, PETG" -> {"PLA", "PETG"}; blanks dropped
static std::vector<std::string> split_csv(const std::string &s) {
  std::vector<std::string> out;
  for (auto &tok : KUtils::split(s, ',')) {
    tok.erase(0, tok.find_first_not_of(" \t"));
    tok.erase(tok.find_last_not_of(" \t") + 1);
    if (!tok.empty()) {
      out.push_back(tok);
    }
  }
  return out;
}

static const int HEADER_HEIGHT = 40;  // the status bar is tappable: a full touch target
static const size_t CARDS_PER_PAGE = 8;
static const size_t CARDS_PER_ROW = 4;
static const int LINES_PER_COLUMN = 4;  // the slots of one ACE

// How many of a head's slots stand one under the other: more than four only when the
// columns would get too many for the width.
static int column_height(int slots) {
  const int most = tall() ? 4 : 8;
  return std::max(LINES_PER_COLUMN, (slots + most - 1) / most);
}
// below this brightness a filament colour blends into the card, so its rim is
// drawn in a fixed grey instead of a darkened shade of itself
static constexpr int DARK_COLOUR = 60;

// What a tappable box on this panel is filled with. The header and the lane
// tiles are the same kind of thing, so they ask the same question.
static lv_color_t tile_bg() { return col(RAISED); }

lv_obj_t *create_spool(lv_obj_t *parent, int size) {
  lv_obj_t *spool = lv_obj_create(parent);
  lv_obj_add_style(spool, &styles().row, 0);
  lv_obj_set_size(spool, size, size);
  lv_obj_set_style_radius(spool, LV_RADIUS_CIRCLE, 0);
  lv_obj_t *hole = lv_obj_create(spool);
  lv_obj_add_style(hole, &styles().row, 0);
  lv_obj_set_size(hole, size / 3, size / 3);
  lv_obj_set_style_radius(hole, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(hole, col(BG), 0);
  lv_obj_set_style_bg_opa(hole, LV_OPA_COVER, 0);
  lv_obj_center(hole);
  for (lv_obj_t *obj : {spool, hole}) {
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    lv_obj_set_style_border_width(obj, scale_r(2), 0);
  }
  return spool;
}

void paint_spool(lv_obj_t *spool, lv_color_t colour, bool known) {
  lv_obj_set_style_bg_color(spool, colour, 0);
  lv_obj_set_style_bg_opa(spool, known ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
  // a colour close to the card's would lose its edge
  const int level = lv_color_brightness(colour);
  const lv_color_t rim = !known ? col(BORDER_DIM)
                         : level < DARK_COLOUR || level > 200 ? col(TEXT_DIM) : lv_color_darken(colour, LV_OPA_30);
  lv_obj_set_style_border_color(spool, rim, 0);
  lv_obj_set_style_border_color(lv_obj_get_child(spool, 0), rim, 0);
}

static bool runs_low(int percent) { return percent >= 0 && percent <= 10; }

static lv_color_t left_colour(int percent) {
  return percent <= 10 ? col(DANGER) : percent <= 25 ? col(WARNING) : col(SUCCESS);
}

// What a card or tile calls a slot: its physical position, counted from 1 in
// the order the backend reports the slots, and the tool(s) mapped to it --
// "S1 (T2)". A tool number alone reads as a position, and T2 need not be in
// the second slot. With several heads a position says nothing, so the slot's
// name stands in: "ACE 1 (T0)", and "Head T1" while T1 prints from it.
static std::string slot_label(const MmuSlot &s, size_t idx) {
  if (s.head >= 0) {
    const std::string name = I18n::tr(s.name.c_str());
    return s.map.empty() || (s.direct && s.map == fmt::format("T{}", s.head))
               ? name : fmt::format("{} ({})", name, s.map);
  }
  return s.map.empty() ? fmt::format("S{}", idx + 1) : fmt::format("S{} ({})", idx + 1, s.map);
}

// Every colour the panel handles is a vendor string: "RRGGBB", "#rrggbb", ""
// or "NONE". mmu_normalise_hex() and this are the only places that know that.
bool parse_colour(const std::string &colour, lv_color_t *out) {
  const std::string hex = mmu_normalise_hex(colour);
  if (hex.size() >= 6) {
    try {
      *out = lv_color_hex(std::stoul(hex.substr(0, 6), nullptr, 16));
      return true;
    } catch (const std::exception &) {}
  }
  *out = col(BORDER_DIM);
  return false;
}

MmuPanel::MmuPanel(KWebSocketClient &c, std::mutex &l)
  : NotifyConsumer(l)
  , ws(c)
  , backend(NULL)
  , cont(NULL)
  , header_row(NULL)
  , status_bar(NULL)
  , status_label(NULL)
  , cards_row1(NULL)
  , wires(NULL)
  , cards_row2(NULL)
  , nav_row(NULL)
  , nav_prev_btn(NULL)
  , nav_next_btn(NULL)
  , nav_label(NULL)
  , current_page(0)
  , edit_panel_cont(NULL)
  , edit_ring(NULL)
  , edit_spool(NULL)
  , edit_material_lbl(NULL)
  , edit_colour_lbl(NULL)
  , edit_left_lbl(NULL)
  , edit_feed_lbl(NULL)
  , edit_backup_lbl(NULL)
  , map_picker(NULL)
  , map_picker_list(NULL)
  , backup_picker(NULL)
  , backup_picker_list(NULL)
  , edit_slot_idx(-1)
  , loaded_idx(-1)
  , activity(MmuActivity::Idle)
  , message_error(false)
  , error_state(false)
  , bypass(false)
{
  // Screens are built lazily in create() so printers without an MMU
  // never allocate any of this panel's LVGL objects
  ws.register_notify_update(this);
  setup.pick_colour = [this](const std::string &start, std::function<void(const std::string &)> picked) {
    colour_picker.open(start, picked);
  };
  setup.closed = [this](bool saved) {
    colour_picker.close();
    if (saved) {
      close_edit();
    }
    ask_next();
  };
}

MmuPanel::~MmuPanel() {
  NotificationBanner::instance().clear(NotificationBanner::Source::Mmu);
  ws.unregister_notify_update(this);
  if (backup_picker != NULL) {
    lv_obj_delete(backup_picker);
    backup_picker = NULL;
  }
  if (map_picker != NULL) {
    lv_obj_delete(map_picker);
    map_picker = NULL;
  }
  if (edit_panel_cont != NULL) {
    lv_obj_delete(edit_panel_cont);
    edit_panel_cont = NULL;
  }
  // cont is owned by the tabview; MainPanel deletes it with the tab
}

// =========================================================================
// MAIN TAB VIEW: paginated slot grid with status header
// =========================================================================
void MmuPanel::create(lv_obj_t *parent) {
  if (cont != NULL) {
    lv_obj_set_hidden(cont, false);
    return;
  }

  cont = create_screen(parent);  // fills the tab: it is the page
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);

  // Top Header Row (status container)
  header_row = create_row(cont);
  lv_obj_set_size(header_row, LV_PCT(100), scale_r(HEADER_HEIGHT));
  lv_obj_set_flex_flow(header_row, LV_FLEX_FLOW_ROW);

  // Status Bar inside header row (Flex grow fills available space)
  status_bar = lv_obj_create(header_row);
  lv_obj_set_height(status_bar, LV_PCT(100));
  lv_obj_set_flex_grow(status_bar, 1);
  lv_obj_add_style(status_bar, &styles().card, 0);
  lv_obj_add_style(status_bar, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_set_style_border_width(status_bar, 0, 0);
  lv_obj_set_style_bg_opa(status_bar, LV_OPA_TRANSP, 0);  // a title, until there is something to act on
  lv_obj_set_style_pad_hor(status_bar, gap() * 2, 0);
  lv_obj_set_style_pad_ver(status_bar, gap() / 2, 0);
  lv_obj_set_scrollable(status_bar, false);
  lv_obj_set_clickable(status_bar, true);
  lv_obj_add_event_cb(status_bar, &MmuPanel::_handle_status_bar, LV_EVENT_CLICKED, this);

  status_label = lv_label_create(status_bar);
  Theme::fit_text(status_label);
  lv_label_set_text(status_label, "MMU Standby");
  lv_obj_set_style_text_font(status_label, scale_font(16), 0);
  lv_obj_align(status_label, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_set_width(status_label, LV_PCT(100));
  lv_obj_set_clickable(status_label, false);

  if (open_spoolman) {
    spoolman_btn = std::make_unique<ButtonContainer>(header_row, Icons::NAV_SPOOLMAN, "Spoolman",
        [](lv_event_t *e) {
          auto *self = static_cast<MmuPanel *>(lv_event_get_user_data(e));
          if (self->spoolman_available && self->open_spoolman) {
            self->open_spoolman();
          }
        }, this);
    spoolman_btn->use_line();
    lv_obj_set_size(spoolman_btn->get_container(), scale_w(118), LV_PCT(100));
    set_spoolman_available(spoolman_available);
  }

  // Row 1: Spools 1 - 4. The card rows flex-grow to split whatever height
  // the header and nav rows leave over
  cards_row1 = create_row(cont);
  lv_obj_set_width(cards_row1, LV_PCT(100));
  lv_obj_set_flex_grow(cards_row1, 1);
  // upright, each row's four are two by two
  lv_obj_set_flex_flow(cards_row1, tall() ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(cards_row1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, tall() ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_CENTER);

  // the room for the wires, which the page draws behind the cards
  wires = create_row(cont);
  lv_obj_set_size(wires, LV_PCT(100), scale_r(tall() ? 24 : 14));
  lv_obj_set_clickable(wires, false);
  lv_obj_set_hidden(wires, true);
  lv_obj_add_event_cb(cont, [](lv_event_t *e) {
    static_cast<MmuPanel *>(lv_event_get_user_data(e))->draw_wires(e);
  }, LV_EVENT_DRAW_MAIN_END, this);

  // Row 2: Spools 5 - 8, or the heads
  cards_row2 = create_row(cont);
  lv_obj_set_width(cards_row2, LV_PCT(100));
  lv_obj_set_flex_grow(cards_row2, 1);
  lv_obj_set_flex_flow(cards_row2, tall() ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(cards_row2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, tall() ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_CENTER);

  // Row 3: Page navigation (if > 8 spools). Aligned, not flexed: hiding one
  // arrow must not shift the page label. Kept low: every pixel here comes
  // off the two card rows above
  nav_row = create_row(cont);
  lv_obj_set_size(nav_row, LV_PCT(100), scale_h(26));
  lv_obj_set_hidden(nav_row, true);

  nav_prev_btn = create_text_btn(nav_row, "< Prev", &MmuPanel::_handle_page_prev, this);
  lv_obj_set_size(nav_prev_btn, scale_w(70), LV_PCT(100));
  lv_obj_align(nav_prev_btn, LV_ALIGN_LEFT_MID, 0, 0);

  nav_label = lv_label_create(nav_row);
  lv_label_set_text(nav_label, "Page 1 / 1");
  lv_obj_center(nav_label);

  nav_next_btn = create_text_btn(nav_row, "Next >", &MmuPanel::_handle_page_next, this);
  lv_obj_set_size(nav_next_btn, scale_w(70), LV_PCT(100));
  lv_obj_align(nav_next_btn, LV_ALIGN_RIGHT_MID, 0, 0);
}

void MmuPanel::set_spoolman_available(bool available) {
  spoolman_available = available;
  if (spoolman_btn != NULL) {
    if (available) {
      spoolman_btn->enable();
      spoolman_btn->show();
    } else {
      spoolman_btn->disable();
      spoolman_btn->hide();
    }
  }
}

// =========================================================================
// FULL-SCREEN SPOOL EDIT PANEL (480x272 on lv_screen_active())
// =========================================================================
void MmuPanel::create_edit_screen() {
  if (edit_panel_cont != NULL) {
    return;
  }

  edit_panel_cont = create_screen(NULL);
  // the slot's name is the page's title; it lands there on open
  edit_back_btn.reset(new ButtonContainer(edit_panel_cont, Icons::BACK, "",
                                          &MmuPanel::_handle_edit_action, this));
  edit_back_btn->use_header("");
  lv_obj_t *body = create_row(edit_panel_cont);
  style_subpage(edit_panel_cont, body);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);

  // The spool with a ring of what is left round it, and what it is.
  lv_obj_t *about = create_row(body);
  lv_obj_set_width(about, LV_PCT(100));
  lv_obj_set_flex_grow(about, 1);
  lv_obj_set_flex_flow(about, tall() ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_row(about, 5 * gap(), 0);
  lv_obj_set_flex_align(about, tall() ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_hor(about, 4 * gap(), 0);
  lv_obj_set_style_pad_column(about, 5 * gap(), 0);

  const int ring = scale_r(158);
  edit_ring = lv_arc_create(about);
  lv_obj_remove_style(edit_ring, NULL, LV_PART_KNOB);
  lv_obj_set_clickable(edit_ring, false);
  lv_obj_set_size(edit_ring, ring, ring);
  lv_obj_set_style_pad_all(edit_ring, 0, 0);
  lv_arc_set_rotation(edit_ring, 270);
  lv_arc_set_bg_angles(edit_ring, 0, 360);
  lv_arc_set_range(edit_ring, 0, 100);
  for (const lv_part_t part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
    lv_obj_set_style_arc_width(edit_ring, scale_r(6), part);
  }
  edit_spool = create_spool(edit_ring, ring - scale_r(24));
  lv_obj_center(edit_spool);

  lv_obj_t *words = create_row(about);
  lv_obj_set_size(words, tall() ? LV_PCT(100) : 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(words, tall() ? 0 : 1);
  lv_obj_set_style_text_align(words, tall() ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_flex_flow(words, LV_FLEX_FLOW_COLUMN);
  const auto line = [words](int font, Colour colour) {
    lv_obj_t *label = lv_label_create(words);
    lv_label_set_text(label, "");
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_font(label, scale_font(font), 0);
    lv_obj_set_style_text_color(label, col(colour), 0);
    Theme::fit_text(label);
    return label;
  };
  edit_material_lbl = line(18, TEXT);
  edit_colour_lbl = line(14, TEXT_DIM);
  edit_left_lbl = line(16, TEXT);
  edit_feed_lbl = line(12, TEXT_DIM);
  edit_backup_lbl = line(12, TEXT_DIM);

  // What can be done with it, in one row along the bottom.
  lv_obj_t *actions = create_row(body);
  // or upright in rows of three
  lv_obj_set_size(actions, LV_PCT(100), tall() ? LV_SIZE_CONTENT : scale_r(60));
  lv_obj_set_flex_flow(actions, tall() ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
  const auto action = [this, actions](const lv_image_dsc_t *icon, const char *text) {
    auto button = std::make_unique<ButtonContainer>(actions, icon, text, &MmuPanel::_handle_edit_action, this);
    button->use_plain();
    if (tall()) {
      lv_obj_set_size(button->get_container(), (lv_display_get_horizontal_resolution(NULL) - 4 * gap()) / 3, scale_r(56));
    } else {
      lv_obj_set_size(button->get_container(), 0, LV_PCT(100));
      lv_obj_set_flex_grow(button->get_container(), 1);
    }
    return button;
  };
  edit_load_btn = action(Icons::LOAD_FILAMENT_IMG, "Load");
  edit_eject_btn = action(Icons::ARROW_UP, "Eject");
  edit_set_btn = action(Icons::FINE_TUNE_IMG, "Edit");
  edit_spool_btn = action(Icons::NAV_SPOOLMAN, "Spoolman");
  edit_map_btn = action(Icons::EXTRUDER, "");
  edit_backup_btn = action(Icons::INFINITY_IMG, "Backup");

  // built hidden below everything; open_edit() lifts it
  lv_obj_set_hidden(edit_panel_cont, true);
  lv_obj_move_to_index(edit_panel_cont, 0);
}

MmuBackend *MmuPanel::select_backend() {
  // runs on the websocket thread, and again on every klipper reconnect, so it
  // can race LVGL event callbacks reading the backend on the UI thread
  std::lock_guard<std::mutex> guard(lv_lock);
  clear();
  for (MmuBackend *b : backends) {
    if (!b->detect()) {
      continue;
    }
    LOG_INFO("MMU backend: {}", b->vendor());
    backend = b;
    backend->changed = [this]() {
      std::lock_guard<std::mutex> lock(lv_lock);
      if (cont == NULL) {
        return;
      }
      refresh();
      populate();
    };
    return backend;
  }

  LOG_INFO("no supported MMU backend reported by Klipper");
  return NULL;
}

void MmuPanel::init_state() {
  if (cont == NULL) {
    return;
  }
  refresh();
  seen.clear();
  seen_since = lv_tick_get();
  watch_inserts();
  populate();
}

// Drop the binding and any controls or messages from the previous session.
void MmuPanel::clear() {
  if (backend != NULL) {
    backend->changed = nullptr;
  }
  backend = NULL;
  NotificationBanner::instance().clear(NotificationBanner::Source::Mmu);
  dismissed_message.clear();
  tool_map.close();
  to_ask.clear();
  setup.close();
  current_page = 0;
  refresh();
  if (slots_changed) {
    slots_changed(slots, -1, "");
  }
  if (cont != NULL) {
    close_edit();
    lv_obj_set_hidden(cont, true);
  }
}

void MmuPanel::refresh() {
  slots.clear();
  loaded_idx = -1;
  moving_idx = -1;
  activity = MmuActivity::Idle;
  message = "";
  message_error = false;
  error_state = false;
  bypass = false;
  spoolman_active = false;
  weight_active = false;

  if (backend == NULL) {
    return;
  }

  backend->refresh();
  slots = backend->slots;
  // what a backend remembers of a spool that is gone would read as one that is there
  for (MmuSlot &slot : slots) {
    if (!mmu_has_filament(slot)) {
      slot.material.clear();
      slot.colour.clear();
      slot.weight = 0;
      slot.spool_id = -1;
    }
  }
  loaded_idx = backend->loaded_slot;
  moving_idx = backend->moving_slot;
  activity = backend->activity;
  message = backend->message;
  message_error = backend->message_error;
  error_state = backend->error;
  bypass = backend->bypass;
  spoolman_active = backend->spoolman;
  weight_active = backend->weight_tracked;

  // Stop suppressing as soon as the backend reports something else. Only
  // clearing on an empty message would swallow a repeat: a queue-backed
  // backend can go A -> B -> A without ever passing through "".
  if (message != dismissed_message) {
    dismissed_message.clear();
  }
}

// The backend reports a neutral activity; the wording is the panel's
static const char *activity_text(MmuActivity a) {
  switch (a) {
    case MmuActivity::Loading:   return "Loading";
    case MmuActivity::Unloading: return "Unloading";
    case MmuActivity::Swapping:  return "Swapping";
    case MmuActivity::Ejecting:  return "Ejecting";
    case MmuActivity::Moving:    return "Moving";
    case MmuActivity::Error:     return "Error";
    case MmuActivity::Idle:      break;
  }
  return "Idle";
}

std::string MmuPanel::activity_line() const {
  if (moving_idx < 0) {
    return I18n::tr(activity_text(activity)) + std::string(activity == MmuActivity::Error ? "" : "...");
  }
  const MmuSlot &slot = slots[moving_idx];
  const std::string name = slot.head >= 0 ? I18n::tr(slot.name.c_str()) : slot_label(slot, moving_idx);
  // a head's own slot is named after that head
  const bool named_head = slot.head >= 0 && !slot.direct;
  switch (activity) {
    case MmuActivity::Loading:
      return named_head ? fmt::format(I18n::tr("Loading {} into head T{}..."), name, slot.head)
                        : fmt::format(I18n::tr("Loading {}..."), name);
    case MmuActivity::Unloading:
      return named_head ? fmt::format(I18n::tr("Unloading {} from head T{}..."), name, slot.head)
                        : fmt::format(I18n::tr("Unloading {}..."), name);
    default:
      return fmt::format(I18n::tr("Changing to {}..."), name);
  }
}

int MmuPanel::remaining_pct(const MmuSlot &slot) const {
  if (!(spoolman_active || weight_active) || slot.weight <= 0 || slot.full_weight <= 0) {
    return -1;
  }
  return std::min(100, (slot.weight * 100 + slot.full_weight / 2) / slot.full_weight);
}

// a slot is a backup when another slot names it as its backup (infinite spool)
bool MmuPanel::is_backup_slot(int idx) const {
  for (size_t i = 0; i < slots.size(); i++) {
    if ((int)i != idx && slots[i].backup == idx) {
      return true;
    }
  }
  return false;
}

lv_color_t MmuPanel::slot_colour(const MmuSlot &slot, bool *valid) {
  lv_color_t c;
  *valid = parse_colour(slot.colour, &c);
  return c;
}
// Upright, four cards share their row two by two. Its width is known by now;
// its height still changes when the dryer's tab strip comes in above.
static void size_card(lv_obj_t *card, bool two_by_two, int share = 1) {
  if (two_by_two) {
    const lv_obj_t *row = lv_obj_get_parent(card);
    lv_obj_set_size(card, (lv_obj_get_content_width(row) - gap()) / 2, LV_PCT(49));
    return;
  }
  lv_obj_set_height(card, LV_PCT(100));
  lv_obj_set_flex_grow(card, share);
}

// The brand of what is in a slot; the backend may keep that of the last spool.
static std::string vendor_text(const MmuSlot &slot) {
  return mmu_has_filament(slot) ? slot.vendor : "";
}

static bool has_vendors(const std::vector<MmuSlot> &slots) {
  return std::any_of(slots.begin(), slots.end(), [](const MmuSlot &s) { return !vendor_text(s).empty(); });
}

// Whether a unit such as an ACE feeds one of several heads: its slots may each have
// a head of their own, or share one.
static bool has_feeds(const std::vector<MmuSlot> &slots) {
  return std::any_of(slots.begin(), slots.end(), [](const MmuSlot &s) { return s.head >= 0 && !s.direct; });
}

// With units that feed several heads the page is a drawing: their slots above, every
// head below, wires in between. With more slots than fit side by side every head is a
// column: its slots as lines, one under the other, and the head below them. So four
// units with four each are one page. A head with still more has a page
// to itself, before the one with the others. Otherwise two rows of slots.
MmuPanel::Page MmuPanel::page(size_t number) const {
  Page out;
  std::vector<Place> fed;
  std::map<int, int> heads;  // and the slot with its own spool, -1 for none
  out.wired = has_feeds(slots);
  for (int i = 0; i < static_cast<int>(slots.size()); i++) {
    const int head = slots[i].head;
    if (slots[i].direct) {
      out.wired = out.wired && heads.emplace(head, i).second;  // one spool to a box
    } else {
      out.wired = out.wired && head >= 0;
      fed.push_back({i, -1});
    }
  }
  for (const Place &place : fed) {
    heads.emplace(slots[place.slot].head, -1);
  }
  out.wired = out.wired && heads.size() <= CARDS_PER_ROW;

  if (out.wired && fed.size() > CARDS_PER_ROW) {
    const int width = cont != NULL && lv_obj_get_content_width(cont) > 0 ? lv_obj_get_content_width(cont)
                                                                         : lv_display_get_horizontal_resolution(nullptr);
    const int room = width / scale_w(tall() ? 60 : 80);  // side by side, for a material to be read
    const auto feeding = [&](int head) {
      std::vector<Place> mine;
      std::copy_if(fed.begin(), fed.end(), std::back_inserter(mine), [&](const Place &p) {
        return slots[p.slot].head == head;
      });
      return mine;
    };
    std::vector<std::pair<int, int>> order(heads.begin(), heads.end());
    const auto has_a_page = [&](const std::pair<int, int> &head) { return feeding(head.first).size() > 2 * LINES_PER_COLUMN; };
    std::stable_partition(order.begin(), order.end(), has_a_page);
    std::vector<Page> pages(1);
    int used = 0;
    for (const auto &entry : order) {
      const auto [head, slot] = entry;
      const std::vector<Place> mine = feeding(head);
      const int share = has_a_page(entry) ? room : static_cast<int>(mine.size()) > LINES_PER_COLUMN ? 2 : 1;
      if (used > 0 && used + share > room) {
        pages.emplace_back();
        used = 0;
      }
      used += share;
      Page &last = pages.back();
      last.wired = true;
      last.rows[0].insert(last.rows[0].end(), mine.begin(), mine.end());
      last.rows[1].push_back({slot, head});
      last.shares.push_back(share);
    }
    out = pages[std::min(number, pages.size() - 1)];
    out.pages = pages.size();
    return out;
  }

  std::vector<Place> all = fed;
  if (!out.wired) {
    all.clear();
    for (int i = 0; i < static_cast<int>(slots.size()); i++) {
      all.push_back({i, -1});
    }
  }
  const size_t per_page = out.wired ? CARDS_PER_ROW : CARDS_PER_PAGE;
  out.pages = std::max<size_t>(1, (all.size() + per_page - 1) / per_page);
  number = std::min(number, out.pages - 1);
  for (size_t i = number * per_page; i < std::min(all.size(), (number + 1) * per_page); i++) {
    out.rows[i % per_page / CARDS_PER_ROW].push_back(all[i]);
  }
  if (out.wired) {
    for (const auto &[head, slot] : heads) {
      out.rows[1].push_back({slot, head});
    }
  }
  return out;
}

int MmuPanel::loaded_into(int head) const {
  for (size_t i = 0; i < slots.size(); i++) {
    if (slots[i].head == head && slots[i].tool_loaded) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// One wire a slot, bent square with round corners. Each has a level of its own and
// its own place at the head, both in an order that leaves no two crossing. Where
// several go into one head, they end in the adapter that joins them.
void MmuPanel::draw_wires(lv_event_t *e) const {
  if (!visible_cards.empty() && visible_cards.front().swatch != NULL) {
    draw_columns(lv_event_get_layer(e));
    return;
  }
  struct Wire {
    const Card *from;
    const Card *to;
    int x1, x2, level;
  };
  std::vector<Wire> all;
  std::map<const Card *, int> count, taken;
  const auto middle = [](const Card &card) { return (card.cont->coords.x1 + card.cont->coords.x2) / 2; };
  const int spread = scale_r(7);
  for (const Card &card : visible_cards) {
    if (card.place.head >= 0) {
      continue;
    }
    for (const Card &head : visible_cards) {
      if (head.place.head >= 0 && head.place.head == slots[card.place.slot].head) {
        all.push_back({&card, &head, middle(card), middle(head), 0});
        count[&head]++;
      }
    }
  }
  if (all.empty()) {
    return;
  }
  for (Wire &wire : all) {  // in the order of the slots, left to right
    wire.x2 += taken[wire.to]++ * spread - (count[wire.to] - 1) * spread / 2;
    if (std::abs(wire.x1 - wire.x2) < 2 * spread) {
      wire.x1 = wire.x2;  // straight down
    }
  }
  // Wires that cannot meet share a level: those from the other side to a single head.
  const bool apart = count.size() == 1;
  std::map<std::pair<const Card *, bool>, int> last;
  int levels = 0;
  const auto take_level = [&](Wire &wire, bool leftwards) {
    if (leftwards ? wire.x2 < wire.x1 : wire.x2 > wire.x1) {
      wire.level = ++last[apart ? std::pair{wire.to, leftwards} : std::pair<const Card *, bool>{nullptr, false}];
      levels = std::max(levels, wire.level);
    }
  };
  for (Wire &wire : all) {
    take_level(wire, true);
  }
  for (auto wire = all.rbegin(); wire != all.rend(); ++wire) {
    take_level(*wire, false);
  }

  auto *layer = lv_event_get_layer(e);
  const int top = lv_obj_get_parent(all.front().to->cont)->coords.y1 - lv_obj_get_height(wires) - 2 * lv_obj_get_style_pad_row(cont, LV_PART_MAIN);
  const int adapter = scale_r(4);
  const auto draw = [&](const Wire &wire, int width, lv_color_t colour) {
    const int bottom = wire.to->cont->coords.y1 - (count[wire.to] > 1 ? adapter : 0);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = colour;
    line.width = width;
    if (wire.level == 0) {
      Draw::line(layer, line, {wire.x1, top}, {wire.x2, bottom});
      return;
    }
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.color = colour;
    arc.width = width;
    const int step = (bottom - top) / (levels + 1), y = top + wire.level * step;
    const int way = wire.x2 < wire.x1 ? -1 : 1;
    const int radius = std::min({scale_r(5), std::abs(wire.x2 - wire.x1) / 2, y - top, bottom - y});
    Draw::line(layer, line, {wire.x1, top}, {wire.x1, y - radius});
    Draw::arc(layer, arc, {wire.x1 + way * radius, y - radius}, radius + width / 2, way < 0 ? 0 : 90, way < 0 ? 90 : 180);
    Draw::line(layer, line, {wire.x1 + way * radius, y}, {wire.x2 - way * radius, y});
    Draw::arc(layer, arc, {wire.x2 - way * radius, y + radius}, radius + width / 2, way < 0 ? 180 : 270, way < 0 ? 270 : 360);
    Draw::line(layer, line, {wire.x2, y + radius}, {wire.x2, bottom});
  };
  const auto active = [this](const Wire &wire) {
    return slots[wire.from->place.slot].tool_loaded || wire.from->place.slot == moving_idx;
  };
  // a tube with the filament in it; the one in use last, over the others
  const int tube = std::max(4, scale_r(4)), inside = std::max(2, tube / 2);
  for (const bool in_use : {false, true}) {
    for (const Wire &wire : all) {
      if (active(wire) != in_use) {
        continue;
      }
      const MmuSlot &slot = slots[wire.from->place.slot];
      lv_color_t colour;
      const bool filled = mmu_has_filament(slot) && parse_colour(slot.colour, &colour);
      draw(wire, tube, in_use ? theme_primary() : col(BORDER_DIM));
      draw(wire, inside, filled ? colour : col(BG));
    }
  }
  for (const auto &[head, wires_in] : count) {
    if (wires_in < 2) {
      continue;
    }
    const lv_area_t &box = head->cont->coords;
    const int half = wires_in * spread / 2 + scale_r(3), x = middle(*head);
    lv_draw_rect_dsc_t look;
    lv_draw_rect_dsc_init(&look);
    look.bg_color = loaded_into(head->place.head) >= 0 ? theme_primary() : col(BORDER_DIM);
    look.radius = adapter / 2;
    const lv_area_t area = {x - half, box.y1 - adapter - scale_r(1), x + half, box.y1 - 1};
    lv_draw_rect(layer, &look, &area);
  }
}

// A lane is the biggest button on the screen, so it is styled as one: the button grey
// inside the same hairline every button set wears, and the accent under a finger.
void MmuPanel::dress_card(lv_obj_t *box) {
  lv_obj_add_style(box, &styles().card, 0);
  paint(box, tile_bg(), 0);
  paint(box, theme_primary(), LV_STATE_PRESSED);
  lv_obj_set_style_radius(box, radius_sm(), 0);
  lv_obj_set_scrollable(box, false);
  lv_obj_set_clickable(box, true);
  lv_obj_add_event_cb(box, &MmuPanel::_handle_card, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(box, &MmuPanel::_handle_card, LV_EVENT_PRESSED, this);
  lv_obj_add_event_cb(box, &MmuPanel::_handle_card, LV_EVENT_LONG_PRESSED, this);
}

// A slot in a head's column: its colour, its material, and its numbers at the right,
// or below where the screen is upright and the lines are high.
void MmuPanel::build_line(Card &card, lv_obj_t *parent) {
  card.cont = lv_obj_create(parent);
  lv_obj_set_width(card.cont, LV_PCT(100));
  lv_obj_set_flex_grow(card.cont, 1);
  dress_card(card.cont);
  lv_obj_set_flex_flow(card.cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card.cont, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_ver(card.cont, 0, 0);
  const bool low = lv_display_get_vertical_resolution(nullptr) < 400, close = low || tall() || card.many;
  const bool bare = low && card.many;  // only room for a stripe of colour and the material
  const bool stacked = tall() || (card.many && !low);
  lv_obj_set_style_pad_hor(card.cont, scale_r(bare ? 1 : close ? 3 : 5), 0);
  lv_obj_set_style_pad_row(card.cont, tall() && !card.many ? scale_r(3) : 0, 0);

  lv_obj_t *line = create_row(card.cont);
  lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(line, 0, 0);
  lv_obj_set_style_pad_column(line, scale_r(bare ? 2 : close ? 3 : 4), 0);
  lv_obj_set_clickable(line, false);

  card.swatch = lv_obj_create(line);
  lv_obj_add_style(card.swatch, &styles().row, 0);
  lv_obj_set_clickable(card.swatch, false);
  lv_obj_set_size(card.swatch, scale_r(bare ? 4 : close ? 8 : 10), scale_r(bare ? 12 : close ? 8 : 10));
  lv_obj_set_style_radius(card.swatch, bare ? scale_r(1) : LV_RADIUS_CIRCLE, 0);

  card.material = lv_label_create(line);
  Theme::fit_text(card.material);
  lv_obj_set_flex_grow(card.material, 1);
  lv_obj_set_style_text_font(card.material, scale_font(!card.many ? 13 : tall() ? 11 : 9), 0);
  (lv_label_set_text)(card.material, "");

  if (bare) {
    return;
  }
  card.title = lv_label_create(stacked ? card.cont : line);
  lv_obj_set_style_text_font(card.title, scale_font(card.many ? 8 : 9), 0);
  lv_obj_set_style_text_align(card.title, stacked ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
  (lv_label_set_text)(card.title, "");
}

static int tube_width() { return std::max(4, scale_r(4)); }
// beside the lines of a column, for the tube: it goes straight down into the head,
// clear of its round corner
static int tube_room() { return radius_sm() + tube_width() + scale_r(3); }

// One tube a head, down past its slots, with a branch to each. The filament of a slot
// waits in its branch; what is loaded goes all the way.
void MmuPanel::draw_columns(lv_layer_t *layer) const {
  const int tube = tube_width(), inside = std::max(2, tube / 2);
  for (const Card &head : visible_cards) {
    if (head.place.head < 0 || head.nozzle == NULL) {
      continue;
    }
    std::vector<const Card *> lines;
    for (const Card &card : visible_cards) {
      if (card.swatch != NULL && slots[card.place.slot].head == head.place.head) {
        lines.push_back(&card);
      }
    }
    if (lines.empty()) {
      continue;
    }
    // One between every two columns, or left of one that has no other.
    const int bottom = head.cont->coords.y1, height = column_height(lines.size()), pair = 2 * height;
    std::map<const Card *, int> tube_of;
    for (int i = 0; i < static_cast<int>(lines.size()); i++) {
      const int first = i / pair * pair, second = first + height;
      tube_of[lines[i]] = second < static_cast<int>(lines.size())
                              ? (lines[first]->cont->coords.x2 + lines[second]->cont->coords.x1) / 2
                              : lines[first]->cont->coords.x1 - tube_room() + radius_sm() + tube / 2;
    }

    const auto draw = [&](const Card &card, int width, lv_color_t colour, bool whole) {
      const int x = tube_of[&card];
      const lv_area_t &box = card.cont->coords;
      const int y = (box.y1 + box.y2) / 2, way = box.x1 > x ? 1 : -1;
      const int from = way > 0 ? box.x1 : box.x2;
      const int radius = std::min(scale_r(6), std::abs(from - x));
      lv_draw_line_dsc_t line;
      lv_draw_line_dsc_init(&line);
      line.color = colour;
      line.width = width;
      Draw::line(layer, line, {from, y}, {x + way * radius, y});
      if (!whole) {
        return;
      }
      lv_draw_arc_dsc_t arc;
      lv_draw_arc_dsc_init(&arc);
      arc.color = colour;
      arc.width = width;
      Draw::arc(layer, arc, {x + way * radius, y + radius}, radius + width / 2, way > 0 ? 180 : 270, way > 0 ? 270 : 360);
      Draw::line(layer, line, {x, y + radius}, {x, bottom});
    };
    for (const Card *card : lines) {
      draw(*card, tube, lv_color_mix(col(TEXT_DIM), col(BG), LV_OPA_60), true);
    }
    for (const Card *card : lines) {
      draw(*card, inside, col(BG), true);
    }
    const Card *in_use = nullptr;
    const auto colour_of = [this](const Card &card, lv_color_t *colour) {
      const MmuSlot &slot = slots[card.place.slot];
      return mmu_has_filament(slot) && parse_colour(slot.colour, colour);
    };
    for (const Card *card : lines) {
      lv_color_t colour;
      if (slots[card->place.slot].tool_loaded || card->place.slot == moving_idx) {
        in_use = card;
      } else if (colour_of(*card, &colour)) {
        draw(*card, inside, colour, false);
      }
    }
    if (in_use != nullptr) {
      lv_color_t colour;
      const bool known = colour_of(*in_use, &colour);
      draw(*in_use, tube, theme_primary(), true);
      draw(*in_use, inside, known ? colour : col(BG), true);
    }
  }
}

// Builds the cards for a page *shape*: what each stands for, and which lines they
// have. Nothing slot-specific is set here -- populate() fills that on every redraw,
// so flipping to a page of the same shape reuses these objects instead of
// destroying and rebuilding eight cards.
void MmuPanel::rebuild_grid(const Page &page) {
  visible_cards.clear();
  lv_obj_clean(cards_row1);
  lv_obj_clean(cards_row2);

  const bool columns = !page.shares.empty();
  const bool single_row_mode = page.rows[1].empty() || columns;
  const bool two_by_two = tall() && !page.wired;

  // a line more on every card makes room by a smaller spool, so they line up
  const bool feeds = has_feeds(slots);
  // where two rows leave no height for both lines, the brand is only on the spool's page
  const bool low = lv_display_get_vertical_resolution(nullptr) < 400;
  // and the arrows below take from a column
  const bool tight = low || (columns && page.pages > 1 && !tall());
  const bool brands = has_vendors(slots) && !(columns && low) && (single_row_mode || !feeds || !(two_by_two || low));

  // rows flex-grow, so hiding row 2 hands its share of the height to row 1
  lv_obj_set_hidden(cards_row2, single_row_mode);
  lv_obj_set_hidden(wires, !page.wired || columns);
  for (auto *row : {cards_row1, cards_row2}) {
    lv_obj_set_flex_flow(row, two_by_two ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
  }
  lv_obj_update_layout(cont);

  struct Column {
    lv_obj_t *box;
    std::vector<lv_obj_t *> lines;  // what they stand in, side by side
    int height = LINES_PER_COLUMN, placed = 0;
  };
  std::map<int, Column> of_head;
  const auto plain = [](lv_obj_t *parent, lv_flex_flow_t flow, int space) {
    lv_obj_t *box = create_row(parent);
    lv_obj_set_flex_flow(box, flow);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_set_style_pad_gap(box, space, 0);
    lv_obj_set_clickable(box, false);
    return box;
  };
  const auto lines_over = [&](int head) {
    return static_cast<int>(std::count_if(page.rows[0].begin(), page.rows[0].end(),
                                          [&](const Place &place) { return slots[place.slot].head == head; }));
  };
  int fullest = 0;
  for (const Place &place : page.rows[1]) {
    const int count = lines_over(place.head);
    fullest = std::max(fullest, std::min(count, column_height(count)));
  }
  for (size_t i = 0; i < page.shares.size(); i++) {
    const int head = page.rows[1][i].head;
    const int count = lines_over(head);
    Column &column = of_head[head];
    column.box = plain(cards_row1, LV_FLEX_FLOW_COLUMN, scale_r(7));
    size_card(column.box, false, page.shares[i]);
    if (count == 0) {
      continue;  // a head with its own spool has the height to itself
    }
    lv_obj_t *beside = plain(column.box, LV_FLEX_FLOW_ROW, gap());
    lv_obj_set_width(beside, LV_PCT(100));
    lv_obj_set_flex_grow(beside, 1);
    column.height = column_height(count);
    lv_obj_t *pair = nullptr;  // with a tube between them
    for (int left = count; left > 0; left -= column.height) {
      if (column.lines.size() % 2 == 0) {
        const bool alone = left <= column.height;
        pair = plain(beside, LV_FLEX_FLOW_ROW, tube_room());
        size_card(pair, false, alone ? 1 : 2);
        lv_obj_set_style_pad_left(pair, alone ? tube_room() : 0, 0);
      }
      lv_obj_t *lines = plain(pair, LV_FLEX_FLOW_COLUMN, scale_r(3));
      size_card(lines, false);
      column.lines.push_back(lines);
      // as high as in the fullest column, and down at the head
      for (int i = std::min(left, column.height); i < fullest; i++) {
        lv_obj_set_flex_grow(plain(lines, LV_FLEX_FLOW_ROW, 0), 1);
      }
    }
  }
  std::vector<std::pair<lv_obj_t *, Place>> places;
  for (const Place &place : page.rows[0]) {
    places.push_back({cards_row1, place});
  }
  for (const Place &place : page.rows[1]) {
    places.push_back({cards_row2, place});
  }
  for (const auto &[row, place] : places) {
    Card card = {};
    card.place = place;
    if (columns && place.head < 0) {
      Column &column = of_head[slots[place.slot].head];
      const int shares = std::accumulate(page.shares.begin(), page.shares.end(), 0);
      card.many = column.lines.size() > 4 || (tall() && (shares > 4 || column.lines.size() > 2));
      build_line(card, column.lines[column.placed++ / column.height]);
      visible_cards.push_back(card);
      continue;
    }
    // under its lines a head is low: a nozzle in the corner, and no picture
    const bool under = columns && !of_head[place.head].lines.empty();
    const bool head = place.head >= 0;
    // the wires say it for the slots; a low screen has no room to say it for a spool
    const bool says_feed = page.wired ? head && !(columns ? tight && place.slot < 0 : low && place.slot >= 0) : feeds;
    const int lines = brands + says_feed;
    const int spool_size = scale_r(columns ? 42 : single_row_mode ? 72 : page.wired && tall() ? 38 : lines == 0 ? (page.wired ? 28 : 42)
                                   : lines == 1 ? (tall() ? 27 : page.wired && low ? 18 : 33) : 24);

    card.cont = lv_obj_create(columns ? of_head[place.head].box : row);
    size_card(card.cont, two_by_two);
    if (columns) {
      lv_obj_set_width(card.cont, LV_PCT(100));
    }
    if (under) {
      lv_obj_set_flex_grow(card.cont, 0);
      lv_obj_set_height(card.cont, scale_r(low ? 54 : tight ? 50 : 62));
    }
    dress_card(card.cont);

    // the lane, its filament, what is left
    lv_obj_set_flex_flow(card.cont, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card.cont, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(card.cont, scale_r(4), 0);
    lv_obj_set_style_pad_hor(card.cont, gap(), 0);
    lv_obj_set_style_pad_row(card.cont, 0, 0);

    card.title = lv_label_create(card.cont);
    Theme::fit_text(card.title);
    lv_obj_set_width(card.title, LV_PCT(100));
    if (head && (place.slot >= 0 || under) && !(columns && !under && (low || tall()))) {  // a small one marks the box as a head
      lv_obj_t *mark = lv_image_create(card.cont);
      lv_image_set_src(mark, Icons::EXTRUDER);
      lv_obj_set_floating(mark, true);
      lv_obj_set_style_image_recolor_opa(mark, LV_OPA_COVER, 0);
      lv_obj_set_style_image_recolor(mark, col(TEXT_DIM), 0);
      fit_img(mark, scale_r(13), scale_r(13));
      lv_obj_align(mark, LV_ALIGN_TOP_RIGHT, 0, 0);
      lv_obj_set_style_pad_right(card.title, columns ? scale_r(14) : 0, 0);
      if (under) {
        card.nozzle = mark;
      }
    }
    lv_label_set_text(card.title, "");
    lv_obj_set_style_text_font(card.title, scale_font(12), 0);

    if (says_feed) {
      card.feed = lv_label_create(card.cont);
      Theme::fit_text(card.feed);
      lv_obj_set_width(card.feed, LV_PCT(100));
      lv_obj_set_style_text_font(card.feed, scale_font(11), 0);
      (lv_label_set_text)(card.feed, "");
    }

    // the full height of a column: its lines stay together, the spool in the middle
    const auto space = [&] {
      if (columns && !under) {
        lv_obj_t *gap_between = plain(card.cont, LV_FLEX_FLOW_ROW, 0);
        lv_obj_set_flex_grow(gap_between, 1);
      }
    };
    space();
    if (place.slot >= 0) {
      card.spool = create_spool(card.cont, spool_size);
    } else if (!under) {
      card.nozzle = lv_image_create(card.cont);
      lv_image_set_src(card.nozzle, Icons::EXTRUDER);
      lv_obj_set_style_image_recolor_opa(card.nozzle, LV_OPA_COVER, 0);
      fit_img(card.nozzle, spool_size, spool_size);
    }

    card.material = lv_label_create(card.cont);
    Theme::fit_text(card.material);
    lv_obj_set_width(card.material, LV_PCT(100));
    lv_obj_set_style_text_align(card.material, under ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(card.material, scale_font(under ? 13 : 12), 0);
    lv_label_set_text(card.material, "");

    if (brands && !under) {
      card.vendor = lv_label_create(card.cont);
      Theme::fit_text(card.vendor);
      lv_obj_set_width(card.vendor, LV_PCT(100));
      lv_obj_set_style_text_align(card.vendor, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_add_style(card.vendor, &styles().dim_label, 0);
      lv_obj_set_style_text_font(card.vendor, scale_font(11), 0);
      (lv_label_set_text)(card.vendor, "");
    }

    space();
    lv_obj_t *foot = create_row(card.cont);
    lv_obj_set_size(foot, LV_PCT(100), lv_font_get_line_height(scale_font(11)));
    lv_obj_set_flex_flow(foot, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(foot, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(foot, false);
    card.left = lv_bar_create(foot);
    lv_obj_set_size(card.left, 0, scale_r(4));
    lv_obj_set_flex_grow(card.left, 1);
    lv_obj_set_clickable(card.left, false);
    lv_obj_set_style_bg_color(card.left, col(BG), 0);
    lv_obj_set_style_bg_opa(card.left, LV_OPA_60, 0);
    lv_obj_set_style_bg_grad_dir(card.left, LV_GRAD_DIR_NONE, LV_PART_INDICATOR);
    card.left_text = lv_label_create(foot);
    lv_obj_add_style(card.left_text, &styles().dim_label, 0);
    lv_obj_set_style_text_font(card.left_text, scale_font(11), 0);
    paint(card.left_text, col(DANGER));  // seen once it runs low
    lv_obj_set_style_radius(card.left_text, radius_sm() / 2, 0);
    lv_label_set_text(card.left_text, "");

    visible_cards.push_back(card);
  }

  // pad partial rows with invisible spacers so cards keep the same width
  // as a full row (cards flex-grow, spacers absorb the leftover)
  for (const auto &[row, places_in] : {std::pair{cards_row1, page.rows[0].size()}, {cards_row2, page.rows[1].size()}}) {
    for (size_t i = places_in; i < CARDS_PER_ROW && !columns && !(row == cards_row2 && single_row_mode); i++) {
      lv_obj_t *sp = create_row(row);
      size_card(sp, two_by_two);
      lv_obj_set_clickable(sp, false);
    }
  }
}

// Pagination row; hide the arrow that has nowhere to go
void MmuPanel::update_nav(size_t total_pages) {
  if (total_pages <= 1) {
    lv_obj_set_hidden(nav_row, true);
    return;
  }
  lv_obj_set_hidden(nav_row, false);
  lv_label_set_text(nav_label, fmt::format(I18n::tr("Page {} / {}"), current_page + 1, total_pages).c_str());
  if (current_page == 0) {
    lv_obj_set_hidden(nav_prev_btn, true);
  }
  else {
    lv_obj_set_hidden(nav_prev_btn, false);
  }
  if (current_page + 1 >= total_pages) {
    lv_obj_set_hidden(nav_next_btn, true);
  }
  else {
    lv_obj_set_hidden(nav_next_btn, false);
  }
}

std::string MmuPanel::left_text(const MmuSlot &slot) const {
  std::string text;
  if (spoolman_active && slot.spool_id >= 0) {
    text = fmt::format("#{}", slot.spool_id);
  }
  const int pct = remaining_pct(slot);
  if (pct >= 0) {
    // a bigger spool than the backend assumes: a percentage would sit at 100
    text += (text.empty() ? "" : " ") + (slot.weight > slot.full_weight ? fmt::format("{:.1f}kg", slot.weight / 1000.0)
                                                                      : fmt::format("{}%", pct));
  }
  return text;
}

static const char *material_text(const MmuSlot &slot) {
  return !slot.material.empty() ? slot.material.c_str() : I18n::tr(mmu_has_filament(slot) ? "Not set" : "Empty");
}

std::string MmuPanel::describe(const MmuSlot &slot) const {
  const std::string left = left_text(slot);
  return material_text(slot) + (left.empty() ? "" : " " + left);
}

void MmuPanel::populate() {
  if (cont == NULL) {
    return;
  }
  if (slots_changed) {
    const bool loaded = loaded_idx >= 0 && (size_t)loaded_idx < slots.size();
    slots_changed(slots, loaded ? loaded_idx : -1,
                  loaded ? fmt::format("{}: {}", slot_label(slots[loaded_idx], loaded_idx),
                                       describe(slots[loaded_idx])) : "");
  }

  // slots can shrink on a klipper reconfig; don't strand the view on an empty page
  Page shown = page(current_page);
  current_page = std::min(current_page, shown.pages - 1);

  std::string shape = fmt::format("{}{}{}{}", shown.wired, has_vendors(slots), has_feeds(slots), shown.pages > 1);
  for (const auto &row : shown.rows) {
    shape += '|';
    for (const Place &place : row) {
      shape += place.head >= 0 ? (place.slot < 0 ? "n" : "h") : shown.shares.empty() ? "s" : fmt::format("s{}", slots[place.slot].head);
    }
  }
  for (const int share : shown.shares) {
    shape += fmt::format(" {}", share);
  }
  if (shape != built_shape) {
    rebuild_grid(shown);
    built_shape = shape;
  }
  update_nav(shown.pages);

  lv_color_t primary = theme_primary();

  // Populate visible cards
  std::vector<Place> places = shown.rows[0];
  places.insert(places.end(), shown.rows[1].begin(), shown.rows[1].end());
  for (size_t c = 0; c < visible_cards.size(); c++) {
    Card &card = visible_cards[c];
    card.place = places[c];
    if (card.feed != NULL) {
      const int head = card.place.head >= 0 ? card.place.head : slots[card.place.slot].head;
      const bool shared = std::count_if(slots.begin(), slots.end(), [head](const MmuSlot &s) { return s.head == head; }) > 1;
      set_label_if_changed(card.feed, !shared ? I18n::tr("Direct feed") : card.place.head >= 0 ? I18n::tr("Multiplex")
                                      : fmt::format(I18n::tr("Multiplex to T{}"), head).c_str());
      lv_obj_set_style_text_color(card.feed, shared ? primary : col(TEXT_DIM), 0);
    }
    // a head without a spool of its own shows the slot that is in it
    const int slot_in = card.place.slot >= 0 ? card.place.slot : loaded_into(card.place.head);
    // which slot this card stands for changes with the page
    lv_obj_set_user_data(card.cont, (void*)(intptr_t)slot_in);
    if (card.nozzle != NULL) {
      lv_label_set_text(card.title, fmt::format("Head T{}", card.place.head).c_str());
      lv_obj_set_clickable(card.cont, slot_in >= 0);
      if (slot_in < 0) {
        lv_obj_set_style_image_recolor(card.nozzle, col(TEXT_DIM), 0);
        set_label_if_changed(card.material, I18n::tr("Empty"));
        lv_obj_set_style_text_color(card.material, col(TEXT_DIM), 0);
        if (card.vendor != NULL) {
          (lv_label_set_text)(card.vendor, "");
        }
        lv_obj_set_style_opa(card.left, LV_OPA_TRANSP, 0);
        (lv_label_set_text)(card.left_text, "");
        lv_obj_set_style_border_color(card.cont, col(BORDER), 0);
        lv_obj_set_style_border_width(card.cont, border_w(), 0);
        continue;
      }
    }
    const size_t slot_idx = slot_in;
    const MmuSlot &slot = slots[slot_idx];

    bool has_filament = mmu_has_filament(slot);
    bool colour_valid = false;
    lv_color_t colour = slot_colour(slot, &colour_valid);
    bool backup = is_backup_slot((int)slot_idx);

    if (card.swatch != NULL) {  // a ring where there is no filament, or none that is seen
      const bool seen = has_filament && colour_valid;
      const bool ring = !seen || lv_color_brightness(colour) < DARK_COLOUR;
      lv_obj_set_style_bg_color(card.swatch, seen ? colour : col(BG), 0);
      lv_obj_set_style_bg_opa(card.swatch, seen ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
      lv_obj_set_style_border_width(card.swatch, ring ? border_w() : 0, 0);
      lv_obj_set_style_border_color(card.swatch, col(TEXT_DIM), 0);
    } else if (card.spool != NULL) {
      paint_spool(card.spool, colour, colour_valid);
    } else {
      lv_obj_set_style_image_recolor(card.nozzle, colour_valid && lv_color_brightness(colour) >= DARK_COLOUR ? colour : col(TEXT), 0);
    }
    lv_obj_set_style_text_color(card.material, col(has_filament ? TEXT : TEXT_DIM), 0);
    const int pct = remaining_pct(slot);
    const bool low = runs_low(pct);
    if (card.left != NULL) {  // the bar keeps its place when nothing is known, so the cards line up
      lv_bar_set_value(card.left, std::max(0, pct), LV_ANIM_OFF);
      lv_obj_set_style_opa(card.left, pct < 0 ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(card.left, left_colour(pct), LV_PART_INDICATOR);
      set_label_if_changed(card.left_text, ((low ? I18n::tr("Low") + std::string(" ") : "") + left_text(slot)).c_str());
      lv_obj_set_style_text_color(card.left_text, col(low ? TEXT : TEXT_DIM), 0);
      lv_obj_set_style_bg_opa(card.left_text, low ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
      lv_obj_set_style_pad_hor(card.left_text, low ? scale_r(3) : 0, 0);
    }

    // Line 1: slot and tool (e.g. "S1 (T0)", "S1 (T0) (B)")
    std::string tool_str = slot_label(slot, slot_idx);
    if (backup) {
      tool_str += " (B)";
    }
    if (card.swatch != NULL && card.title != NULL) {  // "ACE 2-1" and "Lane 12" by their number, or what is left when it is little
      const std::string number = low ? fmt::format("{}%", pct) : slot.name.substr(slot.name.rfind(' ') + 1);
      const bool one = lv_display_get_vertical_resolution(nullptr) < 400;  // no height for two
      const bool stacked = lv_obj_get_parent(card.title) == card.cont;
      const std::string numbers = one ? (low || slot.map.empty() ? number : slot.map)
                                      : number + (slot.map.empty() ? "" : (stacked ? " " : "\n") + slot.map);
      if (numbers != lv_label_get_text(card.title)) {
        (lv_label_set_text)(card.title, numbers.c_str());
      }
      lv_obj_set_style_text_color(card.title, col(low ? WARNING : TEXT_DIM), 0);
    } else if (card.swatch == NULL && card.nozzle == NULL) {
      lv_label_set_text(card.title, tool_str.c_str());
    }

    const bool moving = (int)slot_idx == moving_idx;
    if (card.swatch != NULL && has_filament && !slot.material.empty()) {  // "PLA Silk" as PLA
      set_label_if_changed(card.material, slot.material.substr(0, slot.material.find(' ')).c_str());
    } else if (card.many && !has_filament) {
      set_label_if_changed(card.material, "-");
    } else if (card.swatch != NULL && has_filament && (card.many || tall() || lv_display_get_vertical_resolution(nullptr) < 400 ||
                                                       std::accumulate(shown.shares.begin(), shown.shares.end(), 0) > 4)) {
      set_label_if_changed(card.material, "?");  // no room for "Not set"
    } else {
      set_label_if_changed(card.material, moving ? I18n::tr(activity_text(activity)) : material_text(slot));
    }
    const std::string below = card.nozzle != NULL ? I18n::tr(slot.name.c_str()) : vendor_text(slot);
    if (card.vendor != NULL && below != lv_label_get_text(card.vendor)) {
      (lv_label_set_text)(card.vendor, below.c_str());  // a name, never a word to translate
    }

    // the loaded lane, and the one on its way, outlines itself in the accent,
    // a step heavier than the hairline the others wear
    const bool outlined = slot.tool_loaded || moving;
    lv_obj_set_style_border_color(card.cont, outlined ? primary : col(BORDER), 0);
    lv_obj_set_style_border_width(card.cont, outlined ? scale_r(2) : border_w(), 0);
  }

  if (shown.wired) {
    std::string now = built_shape;
    for (const Place &place : shown.rows[0]) {
      const MmuSlot &slot = slots[place.slot];
      now += fmt::format(" {} {} {} {}", place.slot, slot.head, mmu_has_filament(slot) ? slot.colour : "",
                         slot.tool_loaded || place.slot == moving_idx);
    }
    for (const Place &place : shown.rows[1]) {
      now += fmt::format(" {}", loaded_into(place.head));
    }
    if (now != wires_shown) {
      wires_shown = now;
      lv_obj_invalidate(cont);
    }
  }

  // Detailed messages use the same top overlay as Klipper errors, even on
  // another tab. Closing a fault hides its text; reset stays in the MMU panel.
  auto &banner = NotificationBanner::instance();
  // Some backends forward fault text through the Klipper console and leave
  // message empty. Don't cover that detailed banner with a generic MMU error.
  if (!message.empty() && (error_state || message != dismissed_message)) {
    banner.show(NotificationBanner::Source::Mmu,
                message,
                message_error || error_state ? NotificationBanner::Level::Error
                                             : NotificationBanner::Level::Warning,
                [this]() {
                  if (!error_state && backend != NULL) {
                    dismissed_message = message;
                    backend->dismiss_message();
                  }
                });
  } else {
    banner.clear(NotificationBanner::Source::Mmu);
  }

  // Keep the status header useful after a fault's overlay is dismissed.
  if (error_state) {
    lv_obj_set_style_bg_opa(status_bar, LV_OPA_COVER, 0);
    paint(status_bar, col(DANGER), 0);
    lv_label_set_text(status_label, "MMU error - Tap to reset");
  } else if (bypass) {
    lv_obj_set_style_bg_opa(status_bar, LV_OPA_COVER, 0);
    paint(status_bar, col(WARNING), 0);
    lv_label_set_text(status_label, "Bypass Active - Single Spool");
  } else {
    lv_obj_set_style_bg_opa(status_bar, LV_OPA_TRANSP, 0);
    std::string text;
    if (activity != MmuActivity::Idle) {
      text = activity_line();
    } else if (loaded_idx >= 0 && (size_t)loaded_idx < slots.size()) {
      const MmuSlot &slot = slots[loaded_idx];
      const std::string label = slot_label(slot, loaded_idx);
      text = slot.material.empty() ? fmt::format(I18n::tr("Loaded: {}"), label)
                                   : fmt::format(I18n::tr("Loaded: {} - {}"), label, slot.material);
    } else if (slots.empty()) {
      text = "No slots reported";
    } else {
      text = "Tap spool to configure / load";
    }
    lv_label_set_text(status_label, text.c_str());
  }

  // Keep an open edit screen in sync. The index alone is not enough: the
  // backend rebuilds `slots` on every refresh and a slot can disappear from
  // it, which would silently re-point this screen -- and its Save and its
  // Load/Eject buttons -- at a different slot. Re-resolve by name instead.
  if (edit_slot_idx >= 0) {
    edit_slot_idx = -1;
    for (size_t i = 0; i < slots.size(); i++) {
      if (slots[i].name == edit_slot_name) { edit_slot_idx = (int)i; break; }
    }
    if (edit_slot_idx >= 0) {
      update_edit_preview();
    } else {
      close_edit(); // slot disappeared on a klipper reconfig
    }
  }

  tool_map.update();
  setup.update();
}

void MmuPanel::watch_inserts() {
  std::vector<std::string> filled;
  for (const MmuSlot &slot : slots) {
    const bool known = seen.count(slot.name) > 0;
    Seen &s = seen[slot.name];
    const bool has_filament = mmu_has_filament(slot);
    if (known && !s.filament && has_filament && slot.can_configure) {
      filled.push_back(slot.name);
    }
    s.filament = has_filament;
    if (!slot.material.empty()) {
      s.last = {slot.material, mmu_normalise_hex(slot.colour), slot.weight, slot.vendor};
    }
  }
  // Several at once is a unit coming back, not a hand. A lane also comes and
  // goes while the unit unloads it, and a print must not be covered.
  json &print = State::get_instance()->get_data("/printer_state/print_stats/state"_json_pointer);
  const std::string job = print.is_string() ? print.template get<std::string>() : "";
  if (filled.size() != 1 || lv_tick_elaps(seen_since) < settle_ms || job == "printing" || job == "paused" ||
      activity == MmuActivity::Unloading || activity == MmuActivity::Swapping ||
      activity == MmuActivity::Ejecting || activity == MmuActivity::Error) {
    return;
  }
  to_ask.push_back(filled.front());
  ask_next();
}

void MmuPanel::ask_next() {
  while (backend != NULL && !setup.is_open() && !to_ask.empty()) {
    const std::string name = to_ask.front();
    to_ask.erase(to_ask.begin());
    for (size_t i = 0; i < slots.size(); i++) {
      if (slots[i].name == name && mmu_has_filament(slots[i])) {
        open_setup((int)i, true);
        break;
      }
    }
  }
}

// The config's own list. One as it came with an earlier version, which a config
// keeps, has the brands of this one.
std::vector<std::string> offered_vendors(const std::string &configured) {
  const std::vector<std::string> added = {"R3D"};
  std::vector<std::string> shipped = split_csv(
      "Generic, Anycubic, Bambu Lab, Creality, Elegoo, eSUN, FlashForge, Hatchbox, Inland, Jayo, Kingroon, "
      "Overture, Polymaker, Prusament, Sovol, SUNLU, TINMORRY, Amolen, AzureFilm, ColorFabb, Eryone, "
      "Extrudr, Fiberlogy, FormFutura, Geeetech, MatterHackers, Push Plastic, Siraya Tech, Spectrum, Ziro");
  const std::vector<std::string> own = split_csv(configured);
  if (!own.empty() && own != shipped) {
    return own;
  }
  shipped.insert(std::find(shipped.begin(), shipped.end(), "Siraya Tech"), added.begin(), added.end());
  return shipped;
}

void MmuPanel::open_setup(int idx, bool inserted) {
  if (materials.empty()) {
    materials = split_csv(Config::get_instance()->get<std::string>("/mmu/materials", ""));
    materials.erase(std::remove_if(materials.begin(), materials.end(), [](const std::string &m) {
      // vendors tell a material by one word
      return m.find_first_of(" \t") != std::string::npos;
    }), materials.end());
  }
  if (vendors.empty()) {
    vendors = offered_vendors(Config::get_instance()->get<std::string>("/mmu/vendors", ""));
  }
  setup.open(backend, idx, materials, vendors, inserted,
             inserted ? seen[slots[idx].name].last : FilamentSetup::Filament());
}

bool MmuPanel::open_tool_map(const json &metadata, const std::string &filename,
                             std::function<void()> print) {
  if (backend == NULL) {
    return false;
  }
  const std::vector<MmuFileTool> tools = mmu_file_tools(metadata);
  // a vendor with no tool map, or one refusing every tool the file uses,
  // has nothing to show here
  const bool mappable = std::any_of(tools.begin(), tools.end(), [this](const MmuFileTool &t) {
    return backend->can_map_tool(t.tool);
  });
  if (!mappable) {
    return false;
  }
  refresh();
  tool_map.open(backend, tools, filename, print);
  return true;
}

void MmuPanel::consume(json &j) {
  if (cont == NULL) {
    return;
  }

  const json &pstat_state = json_at(changed_status(j), {"print_stats", "state"});
  const bool mmu_updated = backend != NULL && backend->owns_update(j);

  if (pstat_state.is_null() && !mmu_updated) {
    return;
  }

  std::lock_guard<std::mutex> lock(lv_lock);
  refresh();
  populate();
  watch_inserts();
}

void MmuPanel::handle_card(lv_event_t *e) {
  lv_obj_t *card = lv_event_get_current_target_obj(e);
  int idx = (int)(intptr_t)lv_obj_get_user_data(card);
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    card_long_pressed = false;
    return;
  }
  if (code == LV_EVENT_LONG_PRESSED) {
    card_long_pressed = true;
    pick_spool_for(idx);
    return;
  }
  if (card_long_pressed) {
    return;
  }
  LOG_TRACE("mmu card {} clicked -> opening full-screen config", idx);
  open_edit(idx);
}

void MmuPanel::pick_spool_for(int idx) {
  if (backend == NULL || idx < 0 || (size_t)idx >= backend->slots.size() || !mmu_has_filament(backend->slots[idx])) {
    return;
  }
  if (!backend->can_assign_spool()) {
    const std::string why = fmt::format("{} {}.", backend->vendor(), backend->assign_spool_refusal());
    create_simple_dialog(lv_layer_top(), "Spoolman", why.c_str(), true, false);
    return;
  }
  if (!pick_spool) {
    return;
  }
  const std::string lane = backend->slots[idx].name;
  const int current = backend->slots[idx].spool_id;
  pick_spool(lane, current, [this, idx, lane, current](int spool_id) {
    // the unit may have changed while the list was open
    if (backend == NULL || !backend->can_assign_spool() || (size_t)idx >= backend->slots.size() ||
        backend->slots[idx].name != lane) {
      return;
    }
    if (spool_id < 0 && backend->slots[idx].spool_id != current) {
      return;
    }
    backend->assign_spool(idx, spool_id);
  });
}

void MmuPanel::handle_page_prev(lv_event_t *e) {
  if (current_page > 0) {
    current_page--;
    populate();
  }
}

void MmuPanel::handle_page_next(lv_event_t *e) {
  if (current_page + 1 < page(current_page).pages) {
    current_page++;
    populate();
  }
}

void MmuPanel::handle_status_bar(lv_event_t *e) {
  if (backend == NULL) {
    return;
  }
  if (error_state) {
    backend->reset_failure();
  }
}

// =========================================================================
// FULL-SCREEN EDIT PANEL LIFECYCLE
// =========================================================================
void MmuPanel::open_edit(int idx) {
  if (idx < 0 || (size_t)idx >= slots.size()) {
    return;
  }
  create_edit_screen(); // first tap on a card pays for it, as with the popouts
  edit_slot_idx = idx;
  edit_slot_name = slots[idx].name;

  if (edit_panel_cont != NULL) {
    lv_obj_set_hidden(edit_panel_cont, false);
    lv_obj_move_to_index(edit_panel_cont, -1);
  }
  update_edit_preview();
}

void MmuPanel::close_edit() {
  edit_slot_idx = -1;
  edit_slot_name.clear();
  // popouts belong to the edit screen; never leave one stranded on top
  close_backup_picker();
  close_map_picker();
  if (edit_panel_cont != NULL) {
    lv_obj_set_hidden(edit_panel_cont, true);
    lv_obj_move_to_index(edit_panel_cont, 0);
  }
  populate();
}

void MmuPanel::update_edit_preview() {
  if (edit_slot_idx < 0 || (size_t)edit_slot_idx >= slots.size()) {
    return;
  }
  const MmuSlot &slot = slots[edit_slot_idx];
  edit_back_btn->set_label(slot.name.c_str());

  lv_color_t colour;
  const bool colour_valid = parse_colour(slot.colour, &colour);
  const bool has_filament = mmu_has_filament(slot);
  paint_spool(edit_spool, colour, colour_valid);
  const int pct = remaining_pct(slot);
  lv_arc_set_value(edit_ring, std::max(0, pct));
  lv_obj_set_style_arc_color(edit_ring, left_colour(pct), LV_PART_INDICATOR);
  for (const lv_part_t part : {LV_PART_MAIN, LV_PART_INDICATOR}) {
    lv_obj_set_style_arc_opa(edit_ring, pct < 0 ? LV_OPA_TRANSP : LV_OPA_COVER, part);
  }

  // a line with nothing to say takes no room
  const auto say = [](lv_obj_t *label, const std::string &text) {
    if (text.empty()) {
      lv_obj_set_hidden(label, true);
    } else {
      lv_obj_set_hidden(label, false);
      lv_label_set_text(label, text.c_str());
    }
  };
  say(edit_material_lbl, vendor_text(slot).empty() ? material_text(slot) : vendor_text(slot) + " " + material_text(slot));
  say(edit_colour_lbl, I18n::tr(mmu_colour_name(slot.colour).c_str()));
  // only means something when spoolman or the backend tracks it
  std::string left;
  if ((spoolman_active || weight_active) && slot.weight > 0) {
    left = fmt::format("{}{} g", spoolman_active ? "" : "~", slot.weight);
    if (pct >= 0 && slot.weight <= slot.full_weight) {
      left += fmt::format("  •  {}%", pct);
    }
    if (runs_low(pct)) {
      left += fmt::format("  •  {}", I18n::tr("Low"));
    }
  }
  lv_obj_set_style_text_color(edit_left_lbl, col(runs_low(pct) ? DANGER : TEXT), 0);
  say(edit_left_lbl, left);

  std::string feed;
  if (has_feeds(slots)) {
    std::string others;
    for (const size_t i : mmu_sharing_head(slots, edit_slot_idx)) {
      others += (others.empty() ? "" : ", ") + std::string(I18n::tr(slots[i].name.c_str()));
    }
    feed = others.empty() ? fmt::format(I18n::tr("Direct feed: head T{} is its own"), slot.head)
                          : fmt::format(I18n::tr("Multiplex to T{} with {}"), slot.head, others);
  }
  say(edit_feed_lbl, feed);

  // The infinite-spool wiring, named both ways: the slot that takes over when this
  // one runs out, and the slots this one stands in for
  std::string wiring;
  const bool backed_up = slot.backup >= 0 && (size_t)slot.backup < slots.size();
  if (backed_up) {
    wiring = slot_label(slot, edit_slot_idx) +
             fmt::format(I18n::tr(" backed up by {}"), slot_label(slots[slot.backup], slot.backup));
  }
  std::string covers;
  for (size_t i = 0; i < slots.size(); i++) {
    if ((int)i != edit_slot_idx && slots[i].backup == edit_slot_idx) {
      covers += (covers.empty() ? "" : ", ") + slot_label(slots[i], i);
    }
  }
  // "S12 (T2) backs up S16 (T11)"; a comma when it is backed up as well
  if (!covers.empty()) {
    wiring += fmt::format(I18n::tr("{} backs up {}"), backed_up ? "," : slot_label(slot, edit_slot_idx), covers);
  }
  say(edit_backup_lbl, wiring);

  // Whether a verb is allowed right now is the backend's call -- it knows its
  // own rules about printing, faults and how far a slot is fed. The panel adds
  // only two gates of its own, both to keep the nozzle safe rather than to
  // model a vendor: unload is offered on the loaded slot only, and a slot must
  // be unloaded before it can be ejected.
  const auto allow = [](ButtonContainer &button, bool allowed) {
    if (allowed) {
      button.enable();
    } else {
      button.disable();
    }
  };
  const bool swapping = !slot.tool_loaded &&
      std::any_of(slots.begin(), slots.end(), [&slot](const MmuSlot &s) {
        return s.tool_loaded && s.head == slot.head;
      });
  const bool can_move = backend != NULL && (slot.tool_loaded ? backend->can_unload(edit_slot_idx)
                                                             : backend->can_load(edit_slot_idx));
  edit_load_btn->set_label(slot.tool_loaded ? "Unload" : swapping ? "Swap" : "Load");
  edit_load_btn->set_image(slot.tool_loaded ? Icons::UNLOAD_FILAMENT_IMG : Icons::LOAD_FILAMENT_IMG);
  edit_load_btn->tint(!can_move ? col(RAISED) : slot.tool_loaded ? col(DANGER) : theme_primary());
  allow(*edit_load_btn, can_move);
  allow(*edit_eject_btn, !slot.tool_loaded && backend != NULL && backend->can_eject(edit_slot_idx));
  // an empty slot has nothing to describe; putting filament in asks what it is
  allow(*edit_set_btn, backend != NULL && has_filament && slot.can_configure);
  allow(*edit_spool_btn, has_filament);
  // Spoolman's button only where a spool of its can go in this slot
  if (spoolman_available && pick_spool && backend != NULL && backend->can_assign_spool()) {
    edit_spool_btn->show();
  } else {
    edit_spool_btn->hide();
  }
  edit_map_btn->set_label(slot.map.empty() ? "-" : slot.map.c_str());
  allow(*edit_map_btn, backend != NULL && !mappable_tools().empty());

  // Backup toggle: off is always allowed so a stale assignment can be cleared,
  // whatever the backend says about setting a new one. The tile wears the
  // accent while this slot backs another up.
  const bool backup = is_backup_slot(edit_slot_idx);
  edit_backup_btn->tint(backup ? theme_primary() : col(RAISED));
  allow(*edit_backup_btn, backup || (backend != NULL && backend->can_set_backup(edit_slot_idx)));
}

void MmuPanel::handle_edit_action(lv_event_t *e) {
  lv_obj_t *target = lv_event_get_current_target_obj(e);

  if (edit_back_btn != nullptr && target == edit_back_btn->get_container()) {
    close_edit();
    return;
  }
  if (backend == NULL || edit_slot_idx < 0 || (size_t)edit_slot_idx >= slots.size()) {
    return;
  }
  const MmuSlot &slot = slots[edit_slot_idx];

  if (target == edit_load_btn->get_container()) {
    // one verb: "end with this slot in the tool". Whether that means a plain
    // load or swapping out what is loaded now is the backend's decision.
    if (slot.tool_loaded) {
      backend->unload(edit_slot_idx);
    }
    else {
      backend->load(edit_slot_idx);
    }
    close_edit();
    return;
  }
  if (target == edit_set_btn->get_container()) {
    open_setup(edit_slot_idx, false);
    return;
  }
  if (target == edit_spool_btn->get_container()) {
    pick_spool_for(edit_slot_idx);
    return;
  }
  if (target == edit_map_btn->get_container()) {
    open_map_picker();
    return;
  }
  if (target == map_picker) {
    close_map_picker();
    return;
  }
  if (target == edit_eject_btn->get_container()) {
    backend->eject(edit_slot_idx);
    close_edit();
    return;
  }
  if (target == edit_backup_btn->get_container()) {
    if (is_backup_slot(edit_slot_idx)) {
      // turning it off clears every slot pointing here -- the button is a
      // single toggle, so there is nothing finer for the user to aim at
      for (size_t i = 0; i < slots.size(); i++) {
        if ((int)i != edit_slot_idx && slots[i].backup == edit_slot_idx) {
          backend->set_backup((int)i, -1);
        }
      }
    } else {
      open_backup_picker(); // choose which slot this one backs up
    }
    return; // stays open; state comes back via the subscription
  }

  if (target == backup_picker) { // tap outside the popout cancels
    close_backup_picker();
    return;
  }

  for (size_t i = 0; i < backup_pick_btns.size(); i++) {
    if (target == backup_pick_btns[i]) {
      // tiles are built once per open, so a slot list rebuilt underneath them
      // would leave their positions pointing at the wrong slot -- resolve the
      // name the tile was built for instead
      int idx = -1;
      if (i < backup_pick_names.size()) {
        for (size_t s = 0; s < slots.size(); s++) {
          if (slots[s].name == backup_pick_names[i]) { idx = (int)s; break; }
        }
      }
      // one more slot pointing here, nothing cleared: a vendor that lets one
      // spare cover several slots keeps that, and one that does not enforces
      // it in its own backend
      if (idx >= 0) {
        backend->set_backup(idx, edit_slot_idx);
      }
      close_backup_picker();
      return;
    }
  }
}
// =========================================================================
// POPOUTS: a dim full-screen sheet that cancels on a tap outside, with a box
// centred on it. All are built and shown through these three helpers.
// =========================================================================
lv_obj_t *create_popout(lv_obj_t **overlay, lv_event_cb_t cb, void *user_data) {
  *overlay = lv_obj_create(lv_screen_active());
  lv_obj_set_size(*overlay, LV_PCT(100), LV_PCT(100));
  lv_obj_add_style(*overlay, &styles().popout, 0);
  lv_obj_set_scrollable(*overlay, false);
  lv_obj_set_clickable(*overlay, true);
  lv_obj_add_event_cb(*overlay, cb, LV_EVENT_CLICKED, user_data);

  lv_obj_t *box = lv_obj_create(*overlay);
  lv_obj_add_style(box, &styles().popout_box, 0);
  lv_obj_set_width(box, popout_w());
  lv_obj_set_height(box, LV_SIZE_CONTENT);
  lv_obj_center(box);
  return box;
}

lv_obj_t *MmuPanel::create_popout(lv_obj_t **overlay) {
  return ::create_popout(overlay, &MmuPanel::_handle_edit_action, this);
}

void show_popout(lv_obj_t *overlay) {
  lv_obj_set_hidden(overlay, false);
  lv_obj_move_to_index(overlay, -1);
}

void hide_popout(lv_obj_t *overlay) {
  if (overlay == NULL) {
    return;
  }
  lv_obj_set_hidden(overlay, true);
  lv_obj_move_to_index(overlay, 0);
}

lv_obj_t *create_slot_tile(lv_obj_t *parent, const MmuSlot &l, size_t idx, int width,
                           lv_event_cb_t cb, void *user_data, bool by_name) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_size(b, width, scale_h(74));
  lv_obj_set_style_pad_all(b, scale_r(4), 0);
  lv_obj_set_style_pad_row(b, scale_r(2), 0);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user_data);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  // mini spool mirrors the slot's colour; translucent when the slot is empty
  lv_color_t c;
  bool colour_valid = parse_colour(l.colour, &c);
  bool has_filament = mmu_has_filament(l);
  lv_obj_t *dot = lv_obj_create(b);
  lv_obj_set_size(dot, scale_r(30), scale_r(30));
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(dot, c, 0);
  lv_obj_set_style_bg_opa(dot, has_filament && colour_valid ? LV_OPA_COVER
                               : colour_valid ? LV_OPA_50 : LV_OPA_20, 0);
  lv_obj_set_style_border_width(dot, scale_r(2), 0);
  lv_obj_set_style_border_color(dot, l.tool_loaded ? theme_primary()
                                     : (colour_valid && lv_color_brightness(c) < DARK_COLOUR)
                                       ? col(TEXT_DIM)
                                       : col(DISABLED), 0);
  lv_obj_set_scrollable(dot, false);
  lv_obj_set_clickable(dot, false);

  std::string name = by_name ? I18n::tr(l.name.c_str()) : slot_label(l, idx);
  if (l.tool_loaded) {
    name += " *";
  }
  lv_obj_t *lbl = lv_label_create(b);
  Theme::fit_text(lbl);
  lv_obj_set_width(lbl, LV_PCT(100));
  lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(lbl, name.c_str());
  lv_obj_set_style_text_font(lbl, scale_font(12), 0);
  lv_obj_set_clickable(lbl, false);

  lv_obj_t *mat = lv_label_create(b);
  Theme::fit_text(mat);
  lv_obj_set_width(mat, LV_PCT(100));
  lv_obj_set_style_text_align(mat, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(mat, !l.material.empty() ? l.material.c_str() : has_filament ? "Not set" : "Empty");
  lv_obj_add_style(mat, &styles().dim_label, 0);
  lv_obj_set_clickable(mat, false);
  return b;
}

// =========================================================================
// BACKUP PICKER: choose which slot the edited slot backs up
// =========================================================================
void MmuPanel::open_backup_picker() {
  if (edit_slot_idx < 0 || (size_t)edit_slot_idx >= slots.size()) {
    return;
  }
  const MmuSlot &editing = slots[edit_slot_idx];

  if (backup_picker == NULL) {
    backup_picker_list = create_popout(&backup_picker);
    lv_obj_set_flex_flow(backup_picker_list, LV_FLEX_FLOW_ROW_WRAP);
  }

  lv_obj_clean(backup_picker_list);
  backup_pick_btns.clear();
  backup_pick_names.clear();

  // mini spool tiles fill the row: grow doesn't wrap in lv_flex, so compute
  // the tile width from the slot count instead
  int n = slots.size() > 0 ? (int)slots.size() - 1 : 0;
  int cols = std::max(1, std::min(n, 4));
  int tile_w = (popout_row_w() - (cols - 1) * gap()) / cols;

  lv_obj_t *title = lv_label_create(backup_picker_list);
  lv_label_set_text(title, fmt::format(I18n::tr("{} backs up:"), slot_label(editing, edit_slot_idx)).c_str());
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(14), 0);

  for (size_t i = 0; i < slots.size(); i++) {
    const MmuSlot &l = slots[i];
    if (l.name == editing.name) {
      continue;
    }

    lv_obj_t *b = create_slot_tile(backup_picker_list, l, i, tile_w,
                                   &MmuPanel::_handle_edit_action, this);
    backup_pick_btns.push_back(b);
    backup_pick_names.push_back(l.name);
  }

  lv_obj_t *cancel = create_text_btn(backup_picker_list, "Cancel",
                                     &MmuPanel::_handle_edit_action, this);
  lv_obj_set_size(cancel, LV_PCT(100), scale_r(40));
  paint(cancel, theme_primary(), LV_STATE_PRESSED);
  lv_obj_set_style_color_filter_opa(cancel, LV_OPA_TRANSP, LV_STATE_PRESSED);
  backup_pick_btns.push_back(cancel); // no name: falls through as "cancel"

  lv_obj_scroll_to_y(backup_picker_list, 0, LV_ANIM_OFF);
  show_popout(backup_picker);
}

void MmuPanel::close_backup_picker() {
  hide_popout(backup_picker);
}

// =========================================================================
// TOOL PICKER: which tool prints from the edited slot
// =========================================================================
static const int RESET_MAP = -1;
static const int CANCEL_MAP = -2;

std::vector<int> MmuPanel::mappable_tools() const {
  std::vector<int> out;
  // the tools are the ones the slots are mapped to: at least one a slot
  for (int tool = 0; backend != NULL && tool < 64; tool++) {
    if (mmu_slot_for_tool(slots, tool) >= 0 && backend->can_map_tool(tool)) {
      out.push_back(tool);
    }
  }
  return out;
}

void MmuPanel::open_map_picker() {
  if (backend == NULL || edit_slot_idx < 0 || (size_t)edit_slot_idx >= slots.size()) {
    return;
  }
  if (map_picker == NULL) {
    map_picker_list = create_popout(&map_picker);
    lv_obj_set_flex_flow(map_picker_list, LV_FLEX_FLOW_ROW_WRAP);
  }
  lv_obj_clean(map_picker_list);

  lv_obj_t *title = lv_label_create(map_picker_list);
  lv_label_set_text(title, fmt::format(I18n::tr("Print from {} when the file asks for:"),
                                       slots[edit_slot_idx].name).c_str());
  Theme::fit_text(title);
  lv_obj_set_width(title, LV_PCT(100));
  lv_obj_set_style_text_font(title, scale_font(14), 0);

  const int cols = 4;
  const int tile_w = (popout_row_w() - (cols - 1) * gap()) / cols;
  for (int tool : mappable_tools()) {
    const int now = mmu_slot_for_tool(slots, tool);
    // what feeds it now, which is what this slot trades places with
    lv_obj_t *b = create_text_btn(map_picker_list, fmt::format("T{}\n{}", tool, slots[now].name).c_str(),
                                  &MmuPanel::_handle_map_pick, this);
    lv_obj_set_user_data(b, (void*)(intptr_t)tool);
    lv_obj_set_size(b, tile_w, scale_r(44));
    lv_obj_set_style_text_align(lv_obj_get_child(b, 0), LV_TEXT_ALIGN_CENTER, 0);
    if (now == edit_slot_idx) {
      paint(b, theme_primary(), 0);
      lv_obj_set_style_text_color(b, col(ON_PRIMARY), 0);
    }
  }

  lv_obj_t *cancel = create_text_btn(map_picker_list, "Cancel", &MmuPanel::_handle_map_pick, this);
  lv_obj_set_user_data(cancel, (void*)(intptr_t)CANCEL_MAP);
  const bool resettable = backend->can_reset_tool_map();
  const int half = (popout_row_w() - gap()) / 2;
  lv_obj_set_size(cancel, resettable ? half : popout_row_w(), scale_r(40));
  if (resettable) {
    lv_obj_t *reset = create_text_btn(map_picker_list, "Reset all tools", &MmuPanel::_handle_map_pick, this);
    lv_obj_set_user_data(reset, (void*)(intptr_t)RESET_MAP);
    lv_obj_set_size(reset, half, scale_r(40));
  }

  lv_obj_scroll_to_y(map_picker_list, 0, LV_ANIM_OFF);
  show_popout(map_picker);
}

void MmuPanel::close_map_picker() {
  hide_popout(map_picker);
}

void MmuPanel::handle_map_pick(lv_event_t *e) {
  const int tool = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target_obj(e));
  close_map_picker();
  if (backend == NULL || edit_slot_idx < 0) {
    return;
  }
  if (tool == RESET_MAP) {
    backend->reset_tool_map();
  } else if (tool >= 0 && mmu_slot_for_tool(slots, tool) != edit_slot_idx) {
    backend->map_tool(tool, edit_slot_idx);
  }
}

// =========================================================================
// CUSTOM COLOUR PICKER (colour wheel popout)
// =========================================================================
