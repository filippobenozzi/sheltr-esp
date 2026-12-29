// Il resto del gateway, finto: serve a provare remote_admin.cpp sul computer.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

#include <functional>
#include <string>
#include <vector>

#include "settings.h"

extern uint32_t g_millis;
extern bool g_portal;      // il portale risponde
extern bool g_queueEmpty;  // niente in partenza
extern bool g_viaModule;
extern std::vector<std::string> g_replies;
extern std::vector<std::string> g_zigbeeCalls;
extern std::function<void(JsonObject)> g_zigbee;
extern uint16_t g_pairing;

inline uint32_t millis() { return g_millis; }
inline void delay(uint32_t ms) { g_millis += ms; }

struct FakeSerial {
  void println(const char *) {}
};
static FakeSerial Serial;
struct FakeBus {
  uint32_t sentCount() { return 10; }
  uint32_t okCount() { return 9; }
  uint32_t errorCount() { return 1; }
  String lastError() { return "timeout"; }
};
static FakeBus Bus;

namespace board_io { inline void statusJson(JsonObject out) { out["temperature"] = 31.5; } }
namespace cloudlink { inline bool viaModule() { return g_viaModule; } inline bool idle() { return g_queueEmpty; } }
namespace devices { inline bool timeSynced() { return true; } inline String isoTimestamp() { return "2026-12-29T18:00:00"; } }
namespace mailer { inline void statusJson(JsonObject out) { out["sent"] = 1; } }
namespace metrics { inline void statusJson(JsonObject out) { out["loopUsageAvgPercent"] = 4; out["minFreeHeap"] = 90000; } }
namespace mqtt {
inline bool cloudConnected() { return g_portal; }
inline void statusJson(JsonObject out) { out["cloud"]["link"]["repeated"] = 2; }
inline void publishReply(const String &payload) { g_replies.push_back(payload.c_str()); }
}  // namespace mqtt
namespace net {
inline bool ethConnected() { return false; }
inline bool wifiConnected() { return true; }
inline bool apActive() { return false; }
inline String ethIp() { return ""; }
inline String wifiIp() { return "192.168.1.9"; }
inline String wifiSsid() { return cfg::config().network.wifiSsid; }
inline String apSsid() { return ""; }
inline int wifiRssi() { return -60; }
inline void statusJson(JsonObject) {}
inline void scanNetworks(JsonArray out) {
  const struct { const char *ssid; int rssi; bool secure; } found[] = {{"Casa", -80, true}, {"Bar", -70, false}, {"Casa", -50, true}, {"", -40, true}};
  for (const auto &item : found) {
    JsonObject one = out.add<JsonObject>();
    one["ssid"] = item.ssid;
    one["rssi"] = item.rssi;
    one["secure"] = item.secure;
  }
}
}  // namespace net
namespace panel { inline bool ownsButton(int8_t gpio) { return gpio >= 0 && gpio == cfg::config().inputs[2].gpio; } }
namespace rtc { inline bool present() { return true; } inline bool setDateTime(const String &, String &) { return true; } }
namespace schedules { inline uint32_t appliedCount() { return 3; } }
namespace sequences { inline void statusJson(JsonObject out) { out["runCount"] = 5; } }
namespace zigbee {
inline bool did(const std::string &what) { g_zigbeeCalls.push_back(what); return true; }
inline bool pair(uint16_t seconds, String &) { g_pairing = seconds; return did("pair"); }
inline bool configure(const String &ieee, JsonObjectConst values, String &) { return did(std::string("device ") + ieee.c_str() + " " + (values["name"] | "")); }
inline bool retry(const String &, String &) { return did("retry"); }
inline bool remove(const String &, String &error) { error = "Dispositivo Zigbee non trovato"; return false; }
inline bool reset(String &) { return did("reset"); }
inline bool setAntenna(const String &antenna, String &) { return did(std::string("antenna ") + antenna.c_str()); }
inline void restart() { did("restart"); }
inline uint16_t pairingLeft() { return g_pairing; }
inline void summaryJson(JsonObject out) { g_zigbee(out); }
}  // namespace zigbee
