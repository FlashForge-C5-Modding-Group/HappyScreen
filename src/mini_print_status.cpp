#include "mini_print_status.h"
#include "icons.h"
#include "logger.h"
#include "theme.h"

using namespace Theme;

void fit_preview(lv_obj_t *box) {
  auto *preview = lv_obj_get_child(box, 0);
  const void *src = lv_img_get_src(preview);
  if (src != nullptr && lv_img_src_get_type(src) == LV_IMG_SRC_FILE) {
    fit_img(preview, lv_obj_get_width(box), lv_obj_get_height(box), 2 * LV_IMG_ZOOM_NONE);
  }
}

lv_obj_t *create_preview_box(lv_obj_t *parent) {
  auto *box = create_row(parent);
  auto *preview = lv_img_create(box);
  lv_obj_set_size(box, LV_PCT(32), LV_PCT(100));
  lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);  // taps reach the card
  lv_obj_center(preview);
  lv_img_set_size_mode(preview, LV_IMG_SIZE_MODE_REAL);
  // the card can be resized on the home screen
  lv_obj_add_event_cb(box, [](lv_event_t *e) { fit_preview(lv_event_get_target(e)); }, LV_EVENT_SIZE_CHANGED, nullptr);
  return box;
}

MiniPrintStatus::MiniPrintStatus(lv_obj_t *parent,
				 lv_event_cb_t cb,
				 void* user_data)
  : cont(lv_obj_create(parent))
  , thumb_box(create_preview_box(cont))
  , thumb(lv_obj_get_child(thumb_box, 0))
  , text(create_row(cont))
  , status_label(lv_label_create(text))
  , name_label(lv_label_create(text))
  , figures(create_row(text))
  , percent_label(lv_label_create(figures))
  , eta_icon(lv_img_create(figures))
  , eta_label(lv_label_create(figures))
  , progress_bar(lv_bar_create(text))
  , status("n/a")
  , eta("...")
{
  // the preview, beside the state, file name, percentage and time left, and
  // the progress bar
  lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_style(cont, &styles().row_card, 0);
  lv_obj_add_style(cont, &styles().card_pressed, LV_STATE_PRESSED);
  lv_obj_set_size(cont, LV_PCT(100), LV_PCT(100));
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_all(cont, 2 * gap(), 0);
  lv_obj_set_style_pad_column(cont, 2 * gap(), 0);
  lv_obj_set_size(text, 0, LV_PCT(100));
  lv_obj_set_flex_grow(text, 1);
  lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(text, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(text, 0, 0);
  lv_obj_set_size(figures, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(figures, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(figures, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  for (auto *box : {text, figures}) {
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);  // taps reach the card
  }

  lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(cont, cb, LV_EVENT_CLICKED, user_data);

  lv_label_set_text(status_label, "");
  lv_obj_add_style(status_label, &styles().dim_label, 0);
  lv_obj_set_width(status_label, LV_PCT(100));
  fit_text(status_label);

  lv_label_set_text(name_label, "");
  lv_obj_set_style_text_font(name_label, scale_font(18), 0);
  lv_obj_set_size(name_label, LV_PCT(100), lv_font_get_line_height(scale_font(18)));
  Theme::fit_text(name_label);

  lv_label_set_text(percent_label, "0%");
  lv_obj_set_style_text_font(percent_label, figure_font(), 0);
  lv_obj_set_flex_grow(percent_label, 1);

  lv_img_set_src(eta_icon, Icons::HOURGLASS);
  style_icon(eta_icon);
  fit_img(eta_icon, scale_r(16), scale_r(16));
  lv_label_set_text(eta_label, eta.c_str());

  lv_obj_set_size(progress_bar, LV_PCT(100), scale_r(8));
  style_progress(progress_bar);

}

MiniPrintStatus::~MiniPrintStatus() {
  if (cont != NULL) {
    lv_obj_del(cont);
    cont = NULL;
  }
}


void MiniPrintStatus::show() {
  lv_obj_clear_flag(cont, LV_OBJ_FLAG_HIDDEN);
  if (idle_card != NULL) {
    lv_obj_add_flag(idle_card, LV_OBJ_FLAG_HIDDEN);
  }
}

void MiniPrintStatus::hide() {
  lv_obj_add_flag(cont, LV_OBJ_FLAG_HIDDEN);
  if (idle_card != NULL) {
    lv_obj_clear_flag(idle_card, LV_OBJ_FLAG_HIDDEN);
  }
}

void MiniPrintStatus::set_idle_card(lv_obj_t *card) {
  idle_card = card;
}

lv_obj_t *MiniPrintStatus::get_container() {
  return cont;
}

void MiniPrintStatus::update_name(const std::string &name) {
  set_label_if_changed(name_label, name.c_str());
}

void MiniPrintStatus::update_eta(std::string &eta_str) {
  eta = eta_str;
  set_label_if_changed(eta_label, eta.c_str());
}

void MiniPrintStatus::update_status(std::string &status_str) {
  if (status != status_str) {
    status = status_str;
    show_status();
  }
}

void MiniPrintStatus::update_note(const std::string &text) {
  if (note != text) {
    note = text;
    show_status();
  }
}

void MiniPrintStatus::show_status() {
  const bool paused = status == "paused";
  std::string text = I18n::tr(paused ? "Paused" : "Printing");
  if (!note.empty()) {
    text += "  •  " + note;
  }
  paint(progress_bar, paused ? col(WARNING) : col(SUCCESS), LV_PART_INDICATOR);
  lv_label_set_text(status_label, text.c_str());
}

void MiniPrintStatus::update_progress(int p) {
  lv_bar_set_value(progress_bar, p, LV_ANIM_OFF);
  set_label_if_changed(percent_label, fmt::format("{}%", p).c_str());
}

void MiniPrintStatus::update_img(const std::string &img_path, size_t twidth) {
  lv_obj_update_layout(cont);
  lv_img_set_src(thumb, img_path.c_str());
  fit_img(thumb, lv_obj_get_width(thumb_box), lv_obj_get_height(thumb_box), 2 * LV_IMG_ZOOM_NONE);
}

void MiniPrintStatus::reset() {
  update_progress(0);

  // free src
  lv_img_set_src(thumb, NULL);
  // hack to color in empty space.
  ((lv_img_t*)thumb)->src_type = LV_IMG_SRC_SYMBOL;

  eta = "...";
  lv_label_set_text(eta_label, eta.c_str());
}
