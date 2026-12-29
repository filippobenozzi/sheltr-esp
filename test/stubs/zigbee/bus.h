// Bus delle schede e seriale interna, finti: servono a provare zigbee_link.cpp sul computer.
#pragma once
#include <Arduino.h>
#include <functional>
#include <string>
#include "protocol.h"

extern uint32_t g_millis;
inline uint32_t millis() { return g_millis; }
inline void delay(uint32_t ms) { g_millis += ms; }

struct SheltrBus {
  struct Result {
    bool ok = false;
    bool hasFrame = false;
    bool retryable = true;
    protocol::Frame frame;
    String requestHex, responseHex, error;
  };
  Result sendRaw(const uint8_t *, bool = true) { return Result(); }
  void fireTrigger(uint16_t) {}
};
static SheltrBus Bus;

#define SERIAL_8N1 0
struct HardwareSerial {
  explicit HardwareSerial(int) {}
  void setRxBufferSize(size_t) {}
  void setTxBufferSize(size_t) {}
  void begin(uint32_t, int, int, int) {}
  size_t available() { return in.size(); }
  size_t read(uint8_t *out, size_t size) {
    size = std::min(size, in.size());
    memcpy(out, in.data(), size);
    in.erase(0, size);
    return size;
  }
  void write(const uint8_t *data, size_t size);  // arriva al coordinatore finto
  void flush() {}
  static std::string in;
};
struct FakeSerial {
  template <typename... T> void printf(const char *, T...) {}
  void println(const char *) {}
};
static FakeSerial Serial;
