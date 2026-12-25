#ifndef __POSITION_PAGE_H__
#define __POSITION_PAGE_H__

#include "button_container.h"
#include "numpad.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <array>
#include <functional>
#include <memory>
#include <string>

// Where the nozzle is, how far each axis reaches and how much of that moves by
// hand may use, in the coordinates prints use: the active head's offset is
// taken off the limits.
struct Travel {
  std::array<double, 3> at{};
  std::array<double, 3> low{};
  std::array<double, 3> high{};
  std::array<bool, 3> homed{};
  // the allowed part of X and Y
  std::array<double, 2> from{};
  std::array<double, 2> to{};

  // false until Klipper has said all of it
  static bool read(Travel *out);
  // setting is "minX,maxX,minY,maxY"; anything else leaves it to the printer:
  // all of it, but in X only up to docks
  void allow(const std::string &setting, double docks);
  std::string text() const;  // where it is, a line for each axis
  double clamp(int axis, double value) const;
  bool allows(double x, double y) const;
  // the axis is in the no-go part
  bool outside(int axis) const;
  // Where a step by hand along X or Y ends: at the edge at the latest. Out of
  // the no-go part it only goes back, X before Y. Where it is, if nowhere.
  double step(int axis, double by) const;
  // G-code for a move, with the bed out of the way before X or Y changes and
  // out of the no-go part along one axis at a time
  std::string to_xy(double x, double y) const;
};

// The bed from above with the nozzle on it, to send it somewhere by a tap. Open
// only while the axes are homed and nothing prints.
class PositionPage {
 public:
  explicit PositionPage(KWebSocketClient &ws) : ws(ws) {}
  ~PositionPage();

  std::function<void()> area_changed;  // to be followed by an update()

  // caller holds lv_lock
  void open(int navigation, const Travel &now);
  void close();
  void update(const Travel &now);

 private:
  // the bed's low corner on the map, and pixels for a millimetre
  struct View {
    double x, y, scale;
  };
  View view() const;
  void draw_bed(lv_event_t *e);
  void tapped();
  void go(double x, double y);  // or say why not
  // the sheet with the allowed area's four edges
  void open_area();
  void close_area();
  void ask(int edge);
  void show_area();
  double edge(int index) const { return (index % 2 == 0 ? travel.from : travel.to)[index / 2]; }

  KWebSocketClient &ws;
  int navigation = 0;
  Travel travel;
  lv_obj_t *page = nullptr;
  std::unique_ptr<ButtonContainer> header;
  lv_obj_t *map = nullptr;
  lv_obj_t *nozzle = nullptr;
  lv_obj_t *coordinates = nullptr;
  bool refused = false;  // the last tap was in the no-go part
  lv_obj_t *sheet = nullptr;
  std::unique_ptr<Numpad> numpad;  // a child of sheet
  std::array<lv_obj_t *, 4> edges{};
};

#endif  // __POSITION_PAGE_H__
