#pragma once

#include <Arduino.h>

namespace devices {

struct ThermostatState {
  float setpoint = 21.0f;
  String mode = "winter";
  int8_t isOn = -1;
};
struct CommandResult {
  bool ok = false;
  String error;
};
bool timeSynced();
const ThermostatState *thermostatState(const String &id);
CommandResult commandLight(const String &id, const String &action);
CommandResult commandShutter(const String &id, const String &action);
CommandResult commandThermostat(const String &id, bool hasSetpoint, float setpoint, const String &mode, int8_t power, bool scheduled = false);

}  // namespace devices
