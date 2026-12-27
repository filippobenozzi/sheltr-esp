#include "power.h"

#include <Arduino.h>
#include <time.h>

#include "board_io.h"
#include "board_pins.h"
#include "devices.h"
#include "mqtt_bridge.h"
#include "notifier.h"
#include "power_watch.h"
#include "settings.h"

namespace power {

#if SHELTR_HAS_POWER_SENSE

namespace {

Watch g_watch;
bool g_published = false;
bool g_publishedBattery = false;

String clockAt(uint32_t atMs) {
  if (!devices::timeSynced()) return String();
  const time_t moment = time(nullptr) - static_cast<time_t>((millis() - atMs) / 1000);
  struct tm local;
  localtime_r(&moment, &local);
  char text[8];
  strftime(text, sizeof(text), "%H:%M", &local);
  return String(text);
}

String durationText(uint32_t ms) {
  const uint32_t minutes = (ms + 30000) / 60000;
  if (minutes < 1) return F("meno di un minuto");
  if (minutes < 60) return String(minutes) + (minutes == 1 ? F(" minuto") : F(" minuti"));
  const uint32_t hours = minutes / 60;
  String text = String(hours) + (hours == 1 ? F(" ora") : F(" ore"));
  if (minutes % 60) text += String(F(" e ")) + (minutes % 60) + F(" min");
  return text;
}

String eventJson(bool notify, const String &text) {
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  root["type"] = "power";
  root["state"] = onBattery() ? "battery" : "mains";
  root["battery"] = cfg::config().power.battery;
  root["notify"] = notify;
  if (text.length()) root["text"] = text;
  if (devices::timeSynced()) root["at"] = static_cast<uint32_t>(time(nullptr));
  String payload;
  serializeJson(doc, payload);
  return payload;
}

}  // namespace

bool available() { return true; }

bool onBattery() { return board_io::onBattery(); }

void publishState() {
  g_published = true;
  g_publishedBattery = onBattery();
  mqtt::publishEvent(eventJson(false, ""));
}

void loop() {
  const Watch::Event event = g_watch.update(onBattery(), millis());
  if (event != Watch::Event::None) {
    const bool lost = event == Watch::Event::Lost;
    const uint32_t at = lost ? g_watch.lostAt() : g_watch.lostAt() + g_watch.durationMs();
    const String clock = clockAt(at);
    String text = lost ? F("Manca la corrente") : F("La corrente è tornata");
    if (clock.length()) text += (lost ? String(F(" dalle ")) : String(F(" alle "))) + clock;
    if (lost) {
      text += F(": il gateway funziona a batteria");
    } else {
      text += String(F(" (mancata per ")) + durationText(g_watch.durationMs()) + ")";
    }
    log_w("%s", text.c_str());
    const cfg::PowerCfg &settings = cfg::config().power;
    if (settings.battery && settings.notify) {
      // Porta con se' anche lo stato nuovo: non serve pubblicarlo a parte.
      notifier::raise(lost ? "power-lost" : "power-restored", eventJson(true, text), text);
      g_publishedBattery = onBattery();
      return;
    }
  }
  if (g_published && g_publishedBattery != onBattery() && mqtt::cloudConnected()) publishState();
}

void statusJson(JsonObject out) {
  out["source"] = onBattery() ? "battery" : "mains";
  out["battery"] = cfg::config().power.battery;
}

#else

bool available() { return false; }
bool onBattery() { return false; }
void publishState() {}
void loop() {}
void statusJson(JsonObject) {}

#endif

}  // namespace power
