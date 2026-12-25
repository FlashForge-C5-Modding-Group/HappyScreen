#include "error_help.h"

namespace {

struct Explanation {
  const char *part;  // of Klipper's text
  const char *text;
};

constexpr const char *TOO_BUSY = "The printer was too busy to keep up. Restart the firmware.";
constexpr const char *NO_ANSWER = "A control board does not answer. Turn the printer off and on.";
constexpr const char *STOPPED = "The printer was stopped by an emergency stop.";
constexpr const char *BAD_SENSOR = "A temperature sensor gives an impossible value. Check its cable.";
constexpr const char *BAD_CONFIG = "There is a mistake in printer.cfg. Undo the last change to it.";

// The first match counts, so the general ones stand last.
constexpr Explanation EXPLANATIONS[] = {
  {"Must home", "Home the printer first."},
  {"Move out of range:", "That position is out of reach."},
  {"Extrude below minimum temp", "The nozzle is too cold for this. Heat it first."},
  {"Extrude only move too long", "That is too much filament at once. Use a shorter length."},
  {"not heating at expected rate", "A heater does not get warm. Check its cable and sensor."},
  {"ADC out of range", BAD_SENSOR},
  {"Thermocouple reader fault", BAD_SENSOR},
  {"Requested temperature", "This heater does not allow that temperature."},
  {"Timer too close", TOO_BUSY},
  {"in the past", TOO_BUSY},
  {"Missed scheduling", TOO_BUSY},
  {"Lost communication with MCU", "The connection to a control board was lost. Check its cable, then restart the firmware."},
  {"Unable to connect", NO_ANSWER},
  {"Serial connection closed", NO_ANSWER},
  {"rotocol error", "The firmware of a control board does not match Klipper. It needs an update."},
  {"No trigger on", "The end stop was not reached. Check that nothing is in the way."},
  {"still triggered after retract", "An end stop stays pressed. Check that nothing is in the way."},
  {"Probe triggered prior to movement", "The probe was already pressed. Clean the nozzle and try again."},
  {"Probe samples exceed", "The bed measurements differ too much. Clean the nozzle and the plate."},
  {"reports error:", "A motor driver has a fault, often from heat. Let it cool, then restart the firmware."},
  {"Shutdown due to", STOPPED},
  {"Command request", STOPPED},
  {"Printer is not ready", "The printer is still starting. Wait a moment."},
  {"Unable to open file", "The file cannot be opened. Send it to the printer again."},
  {"pid_profile", "The saved PID values of a heater are incomplete. Tune that heater again."},
  {"valid config section", BAD_CONFIG},
  {"in section '", BAD_CONFIG},
  {"config file", BAD_CONFIG},
  {"nclude file", BAD_CONFIG},
  {"valid pin", BAD_CONFIG},
  {" shutdown: ", "A control board stopped to be safe. Restart the firmware."},
};

}  // namespace

const char *error_help(const std::string &raw) {
  for (const auto &known : EXPLANATIONS) {
    if (raw.find(known.part) != std::string::npos) {
      return known.text;
    }
  }
  return nullptr;
}
