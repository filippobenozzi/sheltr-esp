#pragma once
#include "protocol.h"
namespace devices {
inline void setBoardOnline(uint8_t, bool, const String &) {}
inline void applyPollFrame(const protocol::Frame &) {}
}  // namespace devices
