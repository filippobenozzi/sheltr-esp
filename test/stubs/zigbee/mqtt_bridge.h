#pragma once
#include <vector>
#include "bus.h"
namespace mqtt { inline void refreshDiscovery() {} inline void publishConfig() {} extern int thermostatChanges, thermostatSightings; inline void thermostatKnown(bool changed) { thermostatSightings++; thermostatChanges += changed; } extern std::vector<uint8_t> published; inline void publishPolled(const protocol::Frame &frame, uint32_t) { published.push_back(frame.address); } }
