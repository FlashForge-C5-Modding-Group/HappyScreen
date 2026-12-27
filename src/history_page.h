#ifndef __HISTORY_PAGE_H__
#define __HISTORY_PAGE_H__

#include "button_container.h"
#include "websocket_client.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// The prints Moonraker remembers, newest first. It exists only while it is open,
// and asks for more as it is scrolled.
class HistoryPage {
 public:
  struct Job {
    std::string file;
    std::string status;
    double started = 0;
    double seconds = 0;  // of printing
    double grams = 0;    // 0 when the slicer did not say
    double metres = 0;
    std::string material;
    bool exists = false;  // the file, unchanged
  };
  enum Filter { ALL, FINISHED, UNFINISHED };

  HistoryPage(KWebSocketClient &c, std::mutex &l) : ws(c), lv_lock(l) {}
  ~HistoryPage();

  // all hold the LVGL lock
  void open();
  void close();
  void show(Filter which);
  void select(size_t row);

  static Job read(const json &job);
  // "2026-12-24 18:05  •  2h 13m  •  34 g PLA", without what is not known
  static std::string line(const Job &job);

  // print this file again
  std::function<void(const std::string &)> print;

 private:
  void load();
  void refresh();
  void draw_rows(lv_event_t *e);
  void draw_row(lv_layer_t *ctx, uint32_t index, const lv_area_t &row);

  KWebSocketClient &ws;
  std::mutex &lv_lock;
  lv_obj_t *page = nullptr;
  lv_obj_t *list = nullptr;
  lv_obj_t *note = nullptr;  // instead of an empty list
  lv_obj_t *filters[3] = {};
  std::unique_ptr<ButtonContainer> header;
  std::vector<Job> jobs;
  std::vector<size_t> rows;  // of jobs, with the filter
  Filter filter = ALL;
  size_t asked = 0;  // jobs Moonraker was asked for
  bool more = false;
  bool loading = false;
  bool failed = false;
  uint32_t opened = 0;  // an answer for a page that was closed is dropped
  std::string selected;
};

#endif  // __HISTORY_PAGE_H__
