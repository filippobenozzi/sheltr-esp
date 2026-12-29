#pragma once
#include <vector>
#include "bus.h"
namespace devices { void setBoardOnline(uint8_t, bool, const String &); inline bool applyPollFrame(const protocol::Frame &) { return true; } inline uint32_t stateRevision() { return 1; } inline void setThermostatSeason(uint8_t, bool) {} inline void setIdleSetpoint(uint8_t, float) {} }
