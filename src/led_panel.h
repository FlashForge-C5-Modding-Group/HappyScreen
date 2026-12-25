#ifndef __LED_PANEL_H__
#define __LED_PANEL_H__

#include "lvgl/lvgl.h"
#include "websocket_client.h"
#include "notify_consumer.h"
#include "button_container.h"
#include "dial_list.h"

#include <array>
#include <mutex>
#include <string>
#include <vector>

class LedPanel : public NotifyConsumer {
 public:
  LedPanel(KWebSocketClient &, std::mutex &);
  ~LedPanel();

  void consume(json &j);
  bool consume_while_asleep() const { return true; }  // it can go off by itself then

  lv_obj_t *get_container() { return ledpanel_cont; }
  void init(json&);
  // Klipper's settings say what each light can do; they come after the lights
  void settings_arrived();
  // all off when any is on, else all on, each as bright as it last was
  void toggle();
  bool is_on() const;
  // turns off what is on, until restore() or something else turns it on
  void rest();
  void restore();
  bool rests() const;
  // "On", "Off", or the brightness of the brightest one that dims
  std::string value_text() const;
  // whether there is more to set than on and off
  bool has_page() const;
  void foreground();
  void background();

 private:
  struct Led {
    std::string key;
    bool dimmable;
    bool coloured;       // red, green and blue of its own
    bool white;          // and a white one, or only that
    double value = 0;
    double last_on = 1;  // what a tap brings back
    bool rested = false;
    // the colour at full brightness; {0, 0, 0} is the white LED's
    std::array<double, 3> colour = {0, 0, 0};
  };

  // the gcode that sets one led to a fraction, by the kind of object it is
  static std::string led_gcode(const Led &led, double fraction);
  // brightness and colour from a status object; one that names neither is left
  void read(Led &led, const json &status);
  void show(Led &led, double value);
  void set(Led &led, double value);
  void tell_klipper();
  Led *find(const std::string &key);
  void show_swatches(const std::string &key);
  void choose_colour(size_t swatch);

  KWebSocketClient &ws;
  lv_obj_t *ledpanel_cont;
  ButtonContainer back_btn;
  lv_obj_t *body;
  DialList dials;
  std::vector<Led> leds;
  json config;  // as given to init
  lv_obj_t *swatches;
};

#endif // __LED_PANEL_H__
