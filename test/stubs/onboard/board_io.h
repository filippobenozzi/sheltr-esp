#pragma once
extern bool g_relay[2];
extern float g_celsius;
namespace board_io {
inline void setRelay(int index, bool closed) { g_relay[index] = closed; }
inline bool temperature(float &out) { out = g_celsius; return true; }
}  // namespace board_io
