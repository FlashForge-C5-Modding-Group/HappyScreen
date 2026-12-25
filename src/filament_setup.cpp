#include "filament_setup.h"
#include "mmu_panel.h"
#include "mmu_tools.h"
#include "config.h"
#include "logger.h"
#include "theme.h"
#include "utils.h"

#include <algorithm>
#include <cstdlib>

using namespace Theme;

// tile values that aren't an index
static const int CUSTOM_COLOUR = -1;
static const int NO_COLOUR = -2;
static const int SAME_AS_BEFORE = -3;
static const int SET_UP = -4;
static const int BIG_SPOOL = -5;
static const int CUSTOM_AMOUNT = -6;
static const int NO_VENDOR = -7;
static const int RECENT = -10;  // and down: an index into recent

static const int AMOUNTS[] = {100, 75, 50, 25};
static const int BIG_SPOOL_GRAMS = 3000;
static const int MAX_GRAMS = 10000;
static const size_t RECENT_SHOWN = 3;
static const size_t RECENT_KEPT = 5;  // more than fit, as what is in the slot is left out

static std::string describe(const FilamentSetup::Filament &f) {
  const std::string colour = mmu_colour_name(f.colour);
  return (f.vendor.empty() ? "" : f.vendor + " ") + (colour.empty() ? "" : I18n::tr(colour.c_str()) + std::string(" ")) + f.material;
}

static bool same_filament(const FilamentSetup::Filament &a, const FilamentSetup::Filament &b) {
  return mmu_same_material(a.material, b.material) && a.vendor == b.vendor && a.colour == b.colour;
}

// "F44336|Polymaker|PLA,||PETG": the material last, as it is never empty
static std::vector<FilamentSetup::Filament> recent_filaments() {
  std::vector<FilamentSetup::Filament> out;
  for (const std::string &entry :
       KUtils::split(Config::get_instance()->get<std::string>("/ui/recent_filaments", ""), ',')) {
    const std::vector<std::string> fields = KUtils::split(entry, '|');
    if (fields.size() == 3) {
      out.push_back({fields[2], fields[0], 0, fields[1]});
    }
  }
  return out;
}

static int full_weight(const MmuSlot &slot) {
  return slot.full_weight > 0 ? slot.full_weight : 1000;
}

FilamentSetup::~FilamentSetup() {
  numpad.reset();
  if (cont != NULL) {
    lv_obj_del(cont);
  }
}

void FilamentSetup::create() {
  if (cont != NULL) {
    return;
  }
  cont = create_screen(NULL);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);

  lv_obj_t *head = create_row(cont);
  lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  title = lv_label_create(head);
  Theme::fit_text(title);
  lv_obj_set_flex_grow(title, 1);
  lv_obj_set_style_text_font(title, scale_font(16), 0);
  progress = create_row(head);
  lv_obj_set_size(progress, scale_w(84), scale_r(3));
  lv_obj_set_flex_flow(progress, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(progress, scale_r(3), 0);

  body = create_row(cont);
  lv_obj_set_width(body, LV_PCT(100));
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  manage_scroll(body);

  footer = create_row(cont);
  lv_obj_set_size(footer, LV_PCT(100), scale_r(40));
  lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);

  // the right half, leaving the question in view
  numpad = std::make_unique<Numpad>(cont);
  lv_obj_update_layout(cont);
  numpad->cover_from(lv_obj_get_content_width(cont) / 2);
}

void FilamentSetup::open(MmuBackend *b, int slot, const std::vector<std::string> &m,
                         const std::vector<std::string> &brands,
                         bool is_new, const Filament &last) {
  if (b == NULL || slot < 0 || (size_t)slot >= b->slots.size()) {
    return;
  }
  create();
  const MmuSlot &s = b->slots[slot];
  backend = b;
  slot_name = s.name;
  before = last;
  draft = {s.material, mmu_normalise_hex(s.colour), s.weight, s.vendor};
  // what the slots hold and the list does not have, a typed one say, goes first
  materials.clear();
  const auto offer_material = [this, &m](const std::string &material) {
    const auto same = [&material](const std::string &other) { return mmu_same_material(material, other); };
    if (!material.empty() && std::none_of(m.begin(), m.end(), same) &&
        std::none_of(materials.begin(), materials.end(), same)) {
      materials.push_back(material);
    }
  };
  offer_material(s.material);
  offer_material(last.material);
  for (const MmuSlot &other : b->slots) {
    offer_material(other.material);
  }
  materials.insert(materials.end(), m.begin(), m.end());
  vendors.clear();
  const auto offer = [this](const std::string &vendor) {
    if (!vendor.empty() && std::find(vendors.begin(), vendors.end(), vendor) == vendors.end()) {
      vendors.push_back(vendor);
    }
  };
  offer(s.vendor);
  offer(last.vendor);
  for (const MmuSlot &other : b->slots) {
    offer(other.vendor);
  }
  std::for_each(brands.begin(), brands.end(), offer);
  recent = recent_filaments();
  if (!b->can_set_vendor()) {
    for (Filament &f : recent) {
      f.vendor.clear();
    }
  }
  const Filament &offered = is_new ? last : draft;  // has a tile of its own, or is in the slot
  recent.erase(std::remove_if(recent.begin(), recent.end(), [&offered](const Filament &f) {
    return same_filament(f, offered);
  }), recent.end());
  recent.resize(std::min(recent.size(), RECENT_SHOWN));
  inserted = is_new;
  had_filament = mmu_has_filament(s);
  // a spool nobody described yet is most likely a new one
  weight_chosen = is_new || s.material.empty();
  if (weight_chosen) {
    draft.weight = full_weight(s);
  }
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(cont);
  show(is_new ? Step::Ask : Step::Material);
}

void FilamentSetup::close(bool saved) {
  if (backend == NULL) {
    return;
  }
  backend = NULL;
  close_typing();
  numpad->background();
  lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_background(cont);
  if (closed) {
    closed(saved);
  }
}

int FilamentSetup::slot_index() const {
  for (size_t i = 0; backend != NULL && i < backend->slots.size(); i++) {
    if (backend->slots[i].name == slot_name) {
      return (int)i;
    }
  }
  return -1;
}

void FilamentSetup::update() {
  if (backend == NULL) {
    return;
  }
  const int i = slot_index();
  if (i < 0) {
    close();
    return;
  }
  const MmuSlot &s = backend->slots[i];
  // a spool tag or another screen answered first
  const bool answered = step == Step::Ask && !s.material.empty() && !s.colour.empty() &&
                        (s.material != draft.material || mmu_normalise_hex(s.colour) != draft.colour);
  if (!s.can_configure || (had_filament && !mmu_has_filament(s)) || answered) {
    close();
  }
}

lv_obj_t *FilamentSetup::add_tile(const char *text, int value, int cols, bool chosen) {
  lv_obj_update_layout(cont);
  const int width = (lv_obj_get_content_width(body) - (cols - 1) * gap()) / cols;
  lv_obj_t *b = create_text_btn(body, text, &FilamentSetup::_handle_tile, this);
  lv_obj_set_user_data(b, (void*)(intptr_t)value);
  lv_obj_set_size(b, width, scale_r(40));
  lv_obj_t *label = lv_obj_get_child(b, 0);
  Theme::fit_text(label);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_width(label, LV_PCT(100));
  if (chosen) {
    paint(b, theme_primary(), 0);
    lv_obj_set_style_text_color(b, col(ON_PRIMARY), 0);
  }
  return b;
}

// a colour tile: the colour itself beside its name
static void add_dot(lv_obj_t *tile, const std::string &hex) {
  lv_color_t c;
  if (!parse_colour(hex, &c)) {
    return;
  }
  const int d = scale_r(18);
  lv_obj_t *dot = lv_obj_create(tile);
  lv_obj_set_size(dot, d, d);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(dot, c, 0);
  lv_obj_set_style_border_width(dot, border_w(), 0);
  lv_obj_set_style_border_color(dot, col(TEXT_DIM), 0);
  lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_align(dot, LV_ALIGN_LEFT_MID, gap(), 0);
  lv_obj_t *label = lv_obj_get_child(tile, 0);
  lv_obj_update_layout(tile);  // the tile has no width before this
  lv_obj_set_width(label, lv_obj_get_content_width(tile) - d - 3 * gap());
  lv_obj_align(label, LV_ALIGN_RIGHT_MID, 0, 0);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
}

// What was set up lately, one tap from the last step.
void FilamentSetup::add_recent() {
  for (size_t i = 0; i < recent.size(); i++) {
    lv_obj_t *tile = add_tile("", RECENT - (int)i, tall() ? 1 : RECENT_SHOWN, false);
    lv_obj_t *material = lv_obj_get_child(tile, 0);
    (lv_label_set_text)(material, recent[i].material.c_str());  // a name, as the brand is
    add_dot(tile, recent[i].colour);
    if (recent[i].vendor.empty()) {
      continue;
    }
    // the brand under it
    const int half = lv_font_get_line_height(scale_font(12)) / 2;
    lv_obj_align(material, LV_ALIGN_RIGHT_MID, 0, -half);
    lv_obj_t *brand = lv_label_create(tile);
    Theme::fit_text(brand);
    lv_obj_set_style_text_font(brand, scale_font(10), 0);
    lv_obj_add_style(brand, &styles().dim_label, 0);
    lv_obj_set_style_text_align(brand, lv_obj_get_style_text_align(material, 0), 0);
    lv_obj_set_width(brand, lv_obj_get_style_width(material, 0));
    lv_obj_align(brand, LV_ALIGN_RIGHT_MID, 0, half);
    (lv_label_set_text)(brand, recent[i].vendor.c_str());
  }
}

// The steps so far in the accent; none for the question whether to start.
void FilamentSetup::show_progress() {
  lv_obj_clean(progress);
  if (step == Step::Ask) {
    lv_obj_add_flag(progress, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(progress, LV_OBJ_FLAG_HIDDEN);
  for (const Step s : {Step::Material, Step::Vendor, Step::Colour, Step::Amount}) {
    if (s == Step::Vendor && !backend->can_set_vendor()) {
      continue;
    }
    lv_obj_t *mark = create_row(progress);
    lv_obj_set_height(mark, LV_PCT(100));
    lv_obj_set_flex_grow(mark, 1);
    lv_obj_set_style_radius(mark, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(mark, s <= step ? theme_primary() : col(RAISED), 0);
    lv_obj_set_style_bg_opa(mark, LV_OPA_COVER, 0);
  }
}

void FilamentSetup::add_footer(const char *text, Footer action, bool primary) {
  lv_obj_t *b = create_text_btn(footer, text, &FilamentSetup::_handle_footer, this);
  lv_obj_set_user_data(b, (void*)(intptr_t)action);
  lv_obj_set_height(b, LV_PCT(100));
  lv_obj_set_flex_grow(b, 1);
  if (primary) {
    paint(b, theme_primary(), 0);
    lv_obj_set_style_text_color(b, col(ON_PRIMARY), 0);
  }
}

void FilamentSetup::show(Step next) {
  step = next;
  close_typing();
  numpad->background();
  lv_obj_clean(body);
  lv_obj_clean(footer);
  show_progress();

  switch (step) {
    case Step::Ask:
      lv_label_set_text(title, fmt::format(I18n::tr("New filament in {}"), I18n::tr(slot_name.c_str())).c_str());
      if (!before.material.empty()) {
        add_dot(add_tile(fmt::format(I18n::tr("Same as before: {}"), describe(before)).c_str(),
                         SAME_AS_BEFORE, 1, false), before.colour);
      }
      add_recent();
      add_tile("Choose material and colour", SET_UP, 1, true);
      add_footer("Not now", LATER, false);
      break;

    case Step::Material:
      lv_label_set_text(title, fmt::format(I18n::tr("{}: which material?"), I18n::tr(slot_name.c_str())).c_str());
      if (!inserted) {  // else they were on the first screen
        add_recent();
      }
      for (size_t i = 0; i < materials.size(); i++) {
        add_tile(materials[i].c_str(), (int)i, 4, mmu_same_material(materials[i], draft.material));
      }
      add_footer(inserted ? "Back" : "Cancel", BACK, false);
      add_footer("Other...", OTHER, false);
      break;

    case Step::Vendor:
      lv_label_set_text(title, fmt::format(I18n::tr("{}: which brand?"), I18n::tr(slot_name.c_str())).c_str());
      add_tile("No brand", NO_VENDOR, 4, draft.vendor.empty());
      for (size_t i = 0; i < vendors.size(); i++) {
        auto *label = lv_obj_get_child(add_tile("", (int)i, 4, vendors[i] == draft.vendor), 0);
        (lv_label_set_text)(label, vendors[i].c_str());  // a name, never a word to translate
      }
      add_footer("Back", BACK, false);
      add_footer("Other...", OTHER, false);
      break;

    case Step::Colour: {
      lv_label_set_text(title, fmt::format(I18n::tr("{}: which colour is the {}?"), I18n::tr(slot_name.c_str()),
                                           draft.material).c_str());
      const std::string chosen = draft.colour.empty() ? "" : mmu_colour_name(draft.colour);
      const std::vector<MmuColour> &colours = mmu_colours();
      for (size_t i = 0; i < colours.size(); i++) {
        add_dot(add_tile(colours[i].name, (int)i, 4, chosen == colours[i].name), colours[i].hex);
      }
      add_tile("Other...", CUSTOM_COLOUR, 4, false);
      if (backend->can_clear_colour()) {
        add_tile("No colour", NO_COLOUR, 4, false);
      }
      add_footer("Back", BACK, false);
      break;
    }

    case Step::Amount: {
      const int slot = slot_index();
      lv_label_set_text(title, fmt::format("{}: {}", I18n::tr(slot_name.c_str()), describe(draft)).c_str());
      if (backend->can_set_weight()) {
        lv_obj_t *ask = lv_label_create(body);
        lv_obj_set_width(ask, LV_PCT(100));
        std::string question = I18n::tr("How full is the spool?");
        if (draft.weight > 0) {
          question += fmt::format(" ({}g)", draft.weight);
        }
        (lv_label_set_text)(ask, question.c_str());
        const int full = slot >= 0 ? full_weight(backend->slots[slot]) : 1000;
        const char *names[] = {"Full", "3/4", "Half", "1/4"};
        bool matched = draft.weight <= 0;
        for (size_t i = 0; i < 4; i++) {
          // the nearest one: what is left is rarely a round quarter
          const bool nearest = draft.weight > 0 &&
                               std::abs(draft.weight * 100 / full - AMOUNTS[i]) <= 12;
          matched = matched || nearest;
          add_tile(names[i], (int)i, 4, nearest);
        }
        const bool big = draft.weight == BIG_SPOOL_GRAMS;
        add_tile("3 kg", BIG_SPOOL, 4, big);
        add_tile("Custom...", CUSTOM_AMOUNT, 4, !matched && !big);
      } else {
        // nothing left to ask: the spool as it will be saved
        lv_obj_update_layout(cont);
        lv_obj_t *middle = create_row(body);
        lv_obj_set_size(middle, LV_PCT(100), LV_PCT(100));
        lv_color_t colour;
        const bool known = parse_colour(draft.colour, &colour);
        lv_obj_t *spool = create_spool(middle, lv_obj_get_content_height(body) * 3 / 4);
        paint_spool(spool, colour, known);
        lv_obj_center(spool);
      }
      add_footer("Back", BACK, false);
      add_footer("Save", SAVE, true);
      if (slot >= 0 && backend->can_load(slot)) {
        add_footer("Save and load", SAVE_LOAD, false);
      }
      break;
    }
  }
  lv_obj_scroll_to_y(body, 0, LV_ANIM_OFF);
  refresh_scroll(body);
}

void FilamentSetup::handle_tile(lv_event_t *e) {
  const int value = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
  if (backend == NULL) {
    return;
  }
  if (value <= RECENT) {
    const int weight = draft.weight;
    draft = recent[RECENT - value];
    draft.weight = weight;
    show(Step::Amount);
    return;
  }
  switch (step) {
    case Step::Ask:
      if (value == SAME_AS_BEFORE) {
        // the backend took it for a full spool when it went in
        const int assumed = draft.weight;
        draft = before;
        if (draft.weight <= 0) {
          draft.weight = assumed;
        }
        show(Step::Amount);
      } else {
        show(Step::Material);
      }
      break;

    case Step::Material:
      if (value >= 0 && (size_t)value < materials.size()) {
        draft.material = materials[value];
        show(backend->can_set_vendor() ? Step::Vendor : Step::Colour);
      }
      break;

    case Step::Vendor:
      draft.vendor = value >= 0 && (size_t)value < vendors.size() ? vendors[value] : "";
      show(Step::Colour);
      break;

    case Step::Colour:
      if (value == CUSTOM_COLOUR) {
        if (pick_colour) {
          pick_colour(draft.colour, [this](const std::string &hex) {
            if (backend != NULL && step == Step::Colour) {
              draft.colour = hex;
              show(Step::Amount);
            }
          });
        }
        return;
      }
      draft.colour = value == NO_COLOUR ? "" : mmu_colours()[value].hex;
      show(Step::Amount);
      break;

    case Step::Amount:
      if (value == CUSTOM_AMOUNT) {
        numpad->set_callback([this](double grams) {
          if (backend != NULL && step == Step::Amount && grams >= 1) {
            set_weight((int)grams);
          }
        }, 1, MAX_GRAMS);
        numpad->foreground_reset();
      } else if (value == BIG_SPOOL) {
        set_weight(BIG_SPOOL_GRAMS);
      } else if (slot_index() >= 0) {
        set_weight(full_weight(backend->slots[slot_index()]) * AMOUNTS[value] / 100);
      }
      break;
  }
}

void FilamentSetup::type_other() {
  close_typing();
  auto *box = create_popout(&typing, [](lv_event_t *e) {
    if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
      static_cast<FilamentSetup *>(lv_event_get_user_data(e))->close_typing();
    }
  }, this);
  lv_obj_set_height(box, std::min(popout_max_h(), scale_r(266)));
  lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
  const bool material = step == Step::Material;
  auto *heading = lv_label_create(box);
  lv_label_set_text(heading, material ? "Type the material" : "Type the brand");
  lv_obj_set_style_text_font(heading, scale_font(16), 0);
  typed = lv_textarea_create(box);
  lv_textarea_set_one_line(typed, true);
  lv_textarea_set_max_length(typed, 32);
  lv_obj_set_width(typed, LV_PCT(100));
  lv_textarea_set_placeholder_text(typed, "");
  auto *keys = lv_keyboard_create(box);
  lv_obj_set_width(keys, LV_PCT(100));
  lv_obj_set_flex_grow(keys, 1);
  lv_keyboard_set_mode(keys, material ? LV_KEYBOARD_MODE_TEXT_UPPER : LV_KEYBOARD_MODE_TEXT_LOWER);
  lv_keyboard_set_textarea(keys, typed);
  // the keyboard is still in its own event
  lv_obj_add_event_cb(typed, [](lv_event_t *e) {
    lv_async_call([](void *p) { static_cast<FilamentSetup *>(p)->take_typed(); }, lv_event_get_user_data(e));
  }, LV_EVENT_READY, this);
  lv_obj_add_event_cb(typed, [](lv_event_t *e) {
    lv_async_call([](void *p) { static_cast<FilamentSetup *>(p)->close_typing(); }, lv_event_get_user_data(e));
  }, LV_EVENT_CANCEL, this);
  show_popout(typing);
}

void FilamentSetup::take_typed() {
  if (typing == NULL || backend == NULL) {
    return;
  }
  std::string text = lv_textarea_get_text(typed);
  text.erase(std::remove(text.begin(), text.end(), '"'), text.end());  // it is sent in quotes
  const size_t first = text.find_first_not_of(' ');
  if (first == std::string::npos) {
    close_typing();
    return;
  }
  text = text.substr(first, text.find_last_not_of(' ') - first + 1);
  if (step == Step::Material) {
    draft.material = text;
    show(backend->can_set_vendor() ? Step::Vendor : Step::Colour);
  } else if (step == Step::Vendor) {
    draft.vendor = text;
    show(Step::Colour);
  }
}

void FilamentSetup::close_typing() {
  if (typing != NULL) {
    lv_obj_del_async(typing);
    typing = NULL;
    typed = NULL;
  }
}

void FilamentSetup::set_weight(int grams) {
  draft.weight = grams;
  weight_chosen = true;
  show(Step::Amount);
}

void FilamentSetup::handle_footer(lv_event_t *e) {
  const int action = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
  if (backend == NULL) {
    return;
  }
  if (action == SAVE || action == SAVE_LOAD) {
    save(action == SAVE_LOAD);
  } else if (action == OTHER) {
    type_other();
  } else if (action == BACK && step == Step::Amount) {
    show(Step::Colour);
  } else if (action == BACK && step == Step::Colour) {
    show(backend->can_set_vendor() ? Step::Vendor : Step::Material);
  } else if (action == BACK && step == Step::Vendor) {
    show(Step::Material);
  } else if (action == BACK && inserted) {
    show(Step::Ask);
  } else {
    close();
  }
}

void FilamentSetup::remember() const {
  // what separates the entries, and what starts a comment in the file
  if (draft.material.empty() ||
      (draft.material + draft.vendor + draft.colour).find_first_of("|,#;") != std::string::npos) {
    return;
  }
  std::vector<Filament> list = recent_filaments();
  if (!list.empty() && same_filament(list.front(), draft)) {
    return;
  }
  list.erase(std::remove_if(list.begin(), list.end(), [this](const Filament &f) {
    return same_filament(f, draft);
  }), list.end());
  list.insert(list.begin(), draft);
  list.resize(std::min(list.size(), RECENT_KEPT));
  std::string saved;
  for (const Filament &f : list) {
    saved += (saved.empty() ? "" : ",") + f.colour + "|" + f.vendor + "|" + f.material;
  }
  Config::get_instance()->set_ui("recent_filaments", saved);
}

void FilamentSetup::save(bool load) {
  const int slot = slot_index();
  if (slot < 0) {
    close();
    return;
  }
  // only what changed: the backend owns these, and a spool tag may have set them
  const MmuSlot current = backend->slots[slot];
  if (!mmu_same_material(draft.material, current.material)) {
    backend->set_material(slot, draft.material);
  }
  if (backend->can_set_vendor() && draft.vendor != current.vendor) {
    backend->set_vendor(slot, draft.vendor);
  }
  if (draft.colour != mmu_normalise_hex(current.colour)) {
    backend->set_colour(slot, draft.colour);
  }
  if (weight_chosen && backend->can_set_weight()) {
    backend->set_weight(slot, draft.weight);
  }
  if (load && backend->can_load(slot)) {
    backend->load(slot);
  }
  remember();
  close(true);
}
