/*********************
 *      INCLUDES
 *********************/

#include "lv_tc_screen.h"

#include "math.h"
#include "string.h"

#include "lv_tc.h"
#include "lv_tc_config.h"


/*********************
 *      DEFINES
 *********************/

#define MY_CLASS &lv_tc_screen_class

#define STEP_INIT 0
#define STEP_FIRST 1
#define STEP_FINISH 4
#define INDICATOR_SIZE 50

/**********************
 *  STATIC PROTOTYPES
 **********************/

static void lv_tc_screen_constructor(const lv_obj_class_t *class_p, lv_obj_t *obj);

static void lv_tc_screen_auto_set_points(lv_obj_t *screenObj);

static bool lv_tc_screen_input_cb(lv_obj_t *screenObj, lv_indev_data_t *data);
static void lv_tc_screen_process_input(lv_obj_t *screenObj, lv_point_t tchPoint);
static void lv_tc_screen_step(lv_obj_t *screenObj, uint8_t step, lv_point_t tchPoint);
static void lv_tc_screen_set_indicator_pos(lv_obj_t *screenObj, lv_point_t point, bool visible);

static void lv_tc_screen_finish(lv_obj_t *screenObj);
static void lv_tc_screen_ready(lv_obj_t *screenObj);

static void lv_tc_screen_recalibrate_btn_click_cb(lv_event_t *event);
static void lv_tc_screen_accept_btn_click_cb(lv_event_t *event);

static void lv_tc_screen_recalibrate_timer(lv_timer_t *timer);
static void lv_tc_screen_start_delay_timer(lv_timer_t *timer);

/**********************
 *  STATIC VARIABLES
 **********************/

const lv_obj_class_t lv_tc_screen_class = {
    .constructor_cb = lv_tc_screen_constructor,
    .instance_size = sizeof(lv_tc_screen_t),
    .base_class = &lv_obj_class
};


/**********************
 *   GLOBAL FUNCTIONS
 **********************/

lv_obj_t* lv_tc_screen_create() {
    lv_obj_t *obj = lv_obj_class_create_obj(MY_CLASS, NULL);
    lv_obj_class_init_obj(obj);
    return obj;
}

void lv_tc_screen_set_points(lv_obj_t* screenObj, lv_point_t *scrPoints) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    memcpy(tCScreenObj->scrPoints, scrPoints, sizeof(lv_point_t) * 3);
}

void lv_tc_screen_start(lv_obj_t *screenObj) {
    lv_tc_screen_start_with_config(screenObj, LV_TC_START_DELAY_ENABLED);
}

void lv_tc_screen_start_with_config(lv_obj_t* screenObj, lv_tc_start_delay_t startDelayEnabled) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    if(tCScreenObj->recalibrateTimer) {
        lv_timer_delete(tCScreenObj->recalibrateTimer);
        tCScreenObj->recalibrateTimer = NULL;
    }

    lv_label_set_text_static(tCScreenObj->msgLabelObj, LV_TC_START_MSG);
    lv_obj_set_hidden(tCScreenObj->recalibrateBtnObj, true);
    lv_obj_set_hidden(tCScreenObj->acceptBtnObj, true);
    
    lv_obj_align(tCScreenObj->msgLabelObj, LV_ALIGN_CENTER, 0, -50);


    #if LV_TC_START_DELAY_MS
        lv_point_t point = {0, 0};
        lv_tc_screen_step(screenObj, STEP_INIT, point);
    #endif

    //Register this screen to the calibrated indev driver
    _lv_tc_register_input_cb(screenObj, lv_tc_screen_input_cb);

    //Start the input delay timer (or calibrate immediately)
    #if LV_TC_START_DELAY_MS
        tCScreenObj->startDelayTimer = lv_timer_create(lv_tc_screen_start_delay_timer, LV_TC_START_DELAY_MS, screenObj);
        lv_timer_set_repeat_count(tCScreenObj->startDelayTimer, 1);
    #else
        lv_point_t point = {0, 0};
        lv_tc_screen_step(screenObj, STEP_FIRST, point);
    #endif
}


/**********************
 *   STATIC FUNCTIONS
 **********************/

static void lv_tc_screen_constructor(const lv_obj_class_t *class_p, lv_obj_t *obj) {
    LV_UNUSED(class_p);
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)obj;

    tCScreenObj->inputEnabled = true;
    tCScreenObj->tapCount = 0;
    tCScreenObj->tapAccum.x = 0;
    tCScreenObj->tapAccum.y = 0;
    tCScreenObj->startDelayTimer = NULL;
    tCScreenObj->recalibrateTimer = NULL;
    
    #if LV_TC_SCREEN_ENABLE_AUTO_POINTS
        lv_tc_screen_auto_set_points(obj);
    #else
        lv_point_t points[3] = LV_TC_SCREEN_DEFAULT_POINTS;
        lv_tc_screen_set_points(obj, points);
    #endif

    lv_obj_set_scrollable(obj, false);


    LV_IMAGE_DECLARE(lv_tc_indicator_img);

    tCScreenObj->indicatorObj = lv_image_create(obj);
    lv_image_set_src(tCScreenObj->indicatorObj, &lv_tc_indicator_img);
    lv_obj_set_style_image_recolor_opa(tCScreenObj->indicatorObj, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(tCScreenObj->indicatorObj, lv_color_white(), 0);    
    lv_obj_set_clickable(tCScreenObj->indicatorObj, false);


    tCScreenObj->msgLabelObj = lv_label_create(obj);
    lv_obj_set_style_text_align(tCScreenObj->msgLabelObj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_size(tCScreenObj->msgLabelObj, lv_pct(60), LV_SIZE_CONTENT);


    tCScreenObj->recalibrateBtnObj = lv_button_create(obj);
    lv_obj_set_size(tCScreenObj->recalibrateBtnObj, lv_pct(35), LV_SIZE_CONTENT);
    lv_obj_add_event_cb(tCScreenObj->recalibrateBtnObj, lv_tc_screen_recalibrate_btn_click_cb, LV_EVENT_CLICKED, obj);
    
    lv_obj_t *recalibrateBtnLabelObj = lv_label_create(tCScreenObj->recalibrateBtnObj);
    #if LV_TC_RECALIB_TIMEOUT_S == 0
        lv_label_set_text_static(recalibrateBtnLabelObj, LV_TC_RECALIBRATE_TXT);
    #endif
    lv_obj_center(recalibrateBtnLabelObj);


    tCScreenObj->acceptBtnObj = lv_button_create(obj);
    lv_obj_set_size(tCScreenObj->acceptBtnObj, lv_pct(35), LV_SIZE_CONTENT);
    lv_obj_add_event_cb(tCScreenObj->acceptBtnObj, lv_tc_screen_accept_btn_click_cb, LV_EVENT_CLICKED, obj);

    lv_obj_t *acceptBtnLabelObj = lv_label_create(tCScreenObj->acceptBtnObj);
    lv_label_set_text_static(acceptBtnLabelObj, LV_TC_ACCEPT_TXT);
    lv_obj_center(acceptBtnLabelObj);

    lv_obj_move_to_index(tCScreenObj->indicatorObj, -1);
}

static void lv_tc_screen_auto_set_points(lv_obj_t *screenObj) {
    /* Place the three crosshairs near the top-left, top-right, and bottom-centre
     * corners.  This symmetric triangle is 15% larger in area than the previous
     * asymmetric placement, which reduces the worst-case corner error by ~19%. */
    int32_t marginH = lv_display_get_horizontal_resolution(NULL) * 0.15;
    int32_t marginV = lv_display_get_vertical_resolution(NULL) * 0.15;
    int32_t margin = (marginH < marginV) ? marginH : marginV;

    lv_point_t points[3] = {
        {margin,                                    margin},
        {lv_display_get_horizontal_resolution(NULL) - margin,        margin},
        {(int32_t)(lv_display_get_horizontal_resolution(NULL) * 0.5), lv_display_get_vertical_resolution(NULL) - margin}
    };
    lv_tc_screen_set_points(screenObj, points);
}

static bool lv_tc_screen_input_cb(lv_obj_t *screenObj, lv_indev_data_t *data) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    if(tCScreenObj->inputEnabled && data->state == LV_INDEV_STATE_PRESSED) {
        lv_tc_screen_process_input(screenObj, data->point);
    }

    if(data->state == LV_INDEV_STATE_RELEASED) {
        tCScreenObj->inputEnabled = true;
    }

    return tCScreenObj->currentStep >= STEP_FINISH;
}

static void lv_tc_screen_process_input(lv_obj_t* screenObj, lv_point_t tchPoint) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    if(tCScreenObj->currentStep > STEP_INIT && tCScreenObj->currentStep < STEP_FINISH) {
        tCScreenObj->inputEnabled = false;

        tCScreenObj->tapAccum.x += tchPoint.x;
        tCScreenObj->tapAccum.y += tchPoint.y;
        tCScreenObj->tapCount++;

        if(tCScreenObj->tapCount >= LV_TC_TAPS_PER_POINT) {
            /* All sub-taps collected — average them and advance to next crosshair */
            lv_point_t avg = {
                tCScreenObj->tapAccum.x / LV_TC_TAPS_PER_POINT,
                tCScreenObj->tapAccum.y / LV_TC_TAPS_PER_POINT
            };
            lv_tc_screen_step(screenObj, tCScreenObj->currentStep + 1, avg);
        } else {
            /* More sub-taps needed — show progress so the user knows to tap again */
            lv_label_set_text_fmt(tCScreenObj->msgLabelObj,
                "Lift and tap again (%d/%d)",
                (int)(tCScreenObj->tapCount + 1), LV_TC_TAPS_PER_POINT);
        }
    } else if(tCScreenObj->currentStep >= STEP_FINISH) {
        /* The calibration affine maps raw touch coordinates into physical
         * panel coordinates.  Normal input is subsequently rotated into
         * LVGL's logical coordinate space by indev_pointer_proc(); mirror
         * that step here because the review indicator bypasses it. */
        lv_point_t point = lv_tc_transform_point(tchPoint);
        lv_display_t *disp = lv_display_get_default();
        if(disp) {
            lv_display_rotate_point(disp, &point);
        }

        lv_tc_screen_set_indicator_pos(screenObj, point, true);
    }
}

static void lv_tc_screen_step(lv_obj_t* screenObj, uint8_t step, lv_point_t tchPoint) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    tCScreenObj->currentStep = step;
    /* Reset sub-tap accumulator for each new crosshair; also restore the prompt
     * text so "Lift and tap again" from the previous crosshair doesn't persist. */
    tCScreenObj->tapCount = 0;
    tCScreenObj->tapAccum.x = 0;
    tCScreenObj->tapAccum.y = 0;
    if(step > STEP_INIT && step < STEP_FINISH) {
        lv_label_set_text_static(tCScreenObj->msgLabelObj, LV_TC_START_MSG);
    }

    if(step > STEP_FIRST) {
        //Store the touch controller output for the current point
        tCScreenObj->tchPoints[step - 2] = tchPoint;
    }
    if(step == STEP_FINISH) {
        /* The scrPoints are in LVGL logical coordinates, but tchPoints come
         * from evdev BEFORE LVGL's indev_pointer_proc applies the display's
         * rotation.  Express scrPoints in that same evdev space so the
         * calibration corrects only ADC imperfections — LVGL keeps handling
         * the display orientation itself. */
        lv_point_t evdevScrPoints[3];
        lv_display_t *calib_disp = lv_display_get_default();
        if(calib_disp) {
            int32_t hor = lv_display_get_original_horizontal_resolution(calib_disp);
            int32_t ver = lv_display_get_original_vertical_resolution(calib_disp);
            for(int ci = 0; ci < 3; ci++) {
                int32_t lx = tCScreenObj->scrPoints[ci].x;
                int32_t ly = tCScreenObj->scrPoints[ci].y;
                switch(lv_display_get_rotation(calib_disp)) {
                    case LV_DISPLAY_ROTATION_90:
                        evdevScrPoints[ci].x = ly;
                        evdevScrPoints[ci].y = ver - lx - 1;
                        break;
                    case LV_DISPLAY_ROTATION_180:
                        evdevScrPoints[ci].x = hor - lx - 1;
                        evdevScrPoints[ci].y = ver - ly - 1;
                        break;
                    case LV_DISPLAY_ROTATION_270:
                        evdevScrPoints[ci].x = hor - ly - 1;
                        evdevScrPoints[ci].y = lx;
                        break;
                    default:
                        evdevScrPoints[ci] = tCScreenObj->scrPoints[ci];
                        break;
                }
            }
        } else {
            for(int ci = 0; ci < 3; ci++) evdevScrPoints[ci] = tCScreenObj->scrPoints[ci];
        }
        lv_tc_compute_coeff(evdevScrPoints, tCScreenObj->tchPoints, false);
        lv_tc_screen_finish(screenObj);
        return;
    }

    lv_tc_screen_set_indicator_pos(screenObj, tCScreenObj->scrPoints[step - 1], step > STEP_INIT);
}

static void lv_tc_screen_set_indicator_pos(lv_obj_t* screenObj, lv_point_t point, bool visible) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    lv_obj_set_pos(tCScreenObj->indicatorObj, point.x - INDICATOR_SIZE / 2, point.y - INDICATOR_SIZE / 2);
    
    if(visible) {
        lv_obj_set_hidden(tCScreenObj->indicatorObj, false);
    } else {
        lv_obj_set_hidden(tCScreenObj->indicatorObj, true);
    }
}

static void lv_tc_screen_finish(lv_obj_t *screenObj) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    /* Keep the post-calibration review step, but position controls directly.
     * The former align_to() followed by set_x() combination let LVGL's stored
     * alignment overwrite the requested horizontal positions on later layouts. */
    int32_t hor = lv_display_get_horizontal_resolution(NULL);
    int32_t ver = lv_display_get_vertical_resolution(NULL);
    int32_t button_width = hor * 35 / 100;
    int32_t gap = (hor - (button_width * 2)) / 3;
    int32_t button_y = ver * 65 / 100;

    lv_label_set_text_static(tCScreenObj->msgLabelObj, LV_TC_READY_MSG);
    lv_obj_set_size(tCScreenObj->recalibrateBtnObj, button_width, LV_SIZE_CONTENT);
    lv_obj_set_size(tCScreenObj->acceptBtnObj, button_width, LV_SIZE_CONTENT);
    lv_obj_set_pos(tCScreenObj->recalibrateBtnObj, gap, button_y);
    lv_obj_set_pos(tCScreenObj->acceptBtnObj, gap * 2 + button_width, button_y);
    lv_obj_set_hidden(tCScreenObj->recalibrateBtnObj, false);
    lv_obj_set_hidden(tCScreenObj->acceptBtnObj, false);

    #if LV_TC_RECALIB_TIMEOUT_S
        lv_label_set_text_fmt(lv_obj_get_child(tCScreenObj->recalibrateBtnObj, 0),
                              LV_TC_RECALIBRATE_TXT LV_TC_RECALIBRATE_TIMEOUT_FORMAT,
                              (int)LV_TC_RECALIB_TIMEOUT_S);
        tCScreenObj->recalibrateTimer = lv_timer_create(lv_tc_screen_recalibrate_timer, 1000, screenObj);
        lv_timer_set_repeat_count(tCScreenObj->recalibrateTimer, LV_TC_RECALIB_TIMEOUT_S);
    #endif
}


static void lv_tc_screen_ready(lv_obj_t *screenObj) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)screenObj;

    //Store the calibration coefficients in NVM
    lv_tc_save_coeff();

    if(tCScreenObj->recalibrateTimer) {
        lv_timer_delete(tCScreenObj->recalibrateTimer);
        tCScreenObj->recalibrateTimer = NULL;
    }

    //Indicate that the calibration is complete and the screen can be closed
    lv_obj_send_event(screenObj, LV_EVENT_READY, lv_tc_get_coeff());
}


static void lv_tc_screen_recalibrate_btn_click_cb(lv_event_t *event) {
    lv_tc_screen_start(event->user_data);
}

static void lv_tc_screen_accept_btn_click_cb(lv_event_t *event) {
    lv_tc_screen_ready(event->user_data);
}


static void lv_tc_screen_recalibrate_timer(lv_timer_t *timer) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)timer->user_data;

    if(timer->repeat_count == 0) {
        //Restart when timed out
        lv_tc_screen_start((lv_obj_t *)tCScreenObj);
        return;
    }
    lv_label_set_text_fmt(lv_obj_get_child(tCScreenObj->recalibrateBtnObj, 0), LV_TC_RECALIBRATE_TXT LV_TC_RECALIBRATE_TIMEOUT_FORMAT, (int)timer->repeat_count);
}

static void lv_tc_screen_start_delay_timer(lv_timer_t *timer) {
    lv_tc_screen_t *tCScreenObj = (lv_tc_screen_t*)timer->user_data;

    lv_point_t point = {0, 0};
    lv_tc_screen_step((lv_obj_t *)tCScreenObj, STEP_FIRST, point);
}
