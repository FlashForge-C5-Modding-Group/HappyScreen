#ifndef __AFC_BACKEND_H__
#define __AFC_BACKEND_H__

#include "mmu_backend.h"
#include "websocket_client.h"

#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class AfcBackend : public MmuBackend {
 public:
  AfcBackend(KWebSocketClient &ws) : ws(ws) {}

  const char *vendor() const override { return "AFC"; }

  bool detect() override;
  bool owns_update(json &j) override;
  void refresh() override;

  void load(int slot) override;
  void unload(int slot) override;
  void eject(int slot) override;
  void set_colour(int slot, const std::string &hex) override;
  void set_material(int slot, const std::string &material) override;
  bool can_set_vendor() const override { return filament_info; }
  void set_vendor(int slot, const std::string &vendor) override;
  void set_backup(int slot, int backup) override;
  void reset_failure() override;
  // a slot with one of Spoolman's spools is not configurable at all; without
  // one AFC counts the weight itself, linked or not
  bool can_set_weight() const override { return weight_tracked; }
  void set_weight(int slot, int grams) override;
  void dismiss_message() override;

  // AFC refuses filament motion while a print is running (its own toolchanges
  // drive it then) and while the unit is bypassed or in an error state.
  bool can_load(int slot) const override;
  bool can_unload(int slot) const override;
  bool can_eject(int slot) const override;
  bool can_set_backup(int slot) const override;
  // SET_COLOR stores "#" + whatever it is given, so an empty argument leaves
  // AFC holding a bare "#": not a colour, but non-empty, so AFC still counts
  // the lane as coloured (RFID stops overwriting it, and its Snapmaker path
  // parses the hex and raises). AFC has no clear-colour command to send
  // instead, so the panel is told not to offer one.
  bool can_clear_colour() const override { return false; }

  // SET_MAP takes only a T(n) AFC registered, and swaps the two lanes' maps
  // unless enable_multiple_mapping is on
  bool can_map_tool(int tool) const override;
  void map_tool(int tool, int slot) override;
  bool can_share_slot() const override { return multiple_mapping; }
  bool can_allow_sharing() const override { return has_multiple_mapping && !multiple_mapping; }
  void allow_sharing() override;
  bool can_reset_tool_map() const override { return !printing && !slots.empty(); }
  void reset_tool_map() override;

  // SET_SPOOL_ID only means something with AFC's spoolman link on
  bool can_assign_spool() const override { return spoolman; }
  void assign_spool(int slot, int spool_id) override;

 private:
  bool filament_info = false;  // new enough for SET_FILAMENT_INFO
  // MmuSlot::name is a display name; AFC's gcode needs the raw lane name, so
  // keep them side by side, indexed the same as slots
  const std::string &lane_id(int slot) const {
    static const std::string none;
    return (slot >= 0 && (size_t)slot < lane_ids.size()) ? lane_ids[slot] : none;
  }

  bool motion_ok() const { return !busy() && !printing && !bypass; }

  // AFC copies a spool's brand when it is assigned and when Klipper starts: one
  // that Spoolman got later, or an AFC that does not copy it, leaves it empty
  std::string spoolman_brand(int spool_id);
  struct Brand {
    std::string name;  // "" while not answered, or when Spoolman has none
    std::chrono::steady_clock::time_point asked;
  };
  std::map<int, Brand> brands;  // by spool id
  std::mutex brands_lock;       // the answers come on the network thread

  KWebSocketClient &ws;
  std::vector<std::string> lane_ids;
  bool printing = false;
  bool multiple_mapping = false;
  bool has_multiple_mapping = false;  // AFC before it had none to turn on
  std::string acked_error;  // queued error already popped, until the queue moves on
};

#endif // __AFC_BACKEND_H__
