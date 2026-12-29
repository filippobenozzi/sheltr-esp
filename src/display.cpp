#include "display.h"

#include "board_pins.h"

#if SHELTR_HAS_DISPLAY

#include <Arduino.h>
#include <Wire.h>
#include <time.h>

#include "board_io.h"
#include "devices.h"
#include "display_layout.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "panel.h"
#include "settings.h"
#include "zigbee_link.h"

namespace display {

namespace {

constexpr uint8_t ADDRESSES[] = {0x3C, 0x3D};
constexpr uint8_t COLUMN_OFFSET = 2;  // la RAM dell'SH1106 e' larga 132 colonne
constexpr uint32_t REFRESH_MS = 250;
constexpr uint32_t RETRY_MS = 3000;
constexpr size_t CHUNK = 32;  // la libreria Wire ha un buffer da 128 byte

bool g_present = false;
uint8_t g_address = 0;
uint32_t g_nextRefresh = 0;
uint32_t g_nextRetry = 0;
Canvas g_wanted;
Canvas g_shown;
bool g_dirty[PAGES];

bool command(const uint8_t *data, size_t length) {
  Wire.beginTransmission(g_address);
  Wire.write(static_cast<uint8_t>(0x00));  // seguono comandi
  Wire.write(data, length);
  return Wire.endTransmission() == 0;
}

bool sendPage(size_t page) {
  const uint8_t position[] = {static_cast<uint8_t>(0xB0 | page), 0x00 | COLUMN_OFFSET, 0x10};
  if (!command(position, sizeof(position))) return false;
  for (size_t at = 0; at < WIDTH; at += CHUNK) {
    Wire.beginTransmission(g_address);
    Wire.write(static_cast<uint8_t>(0x40));  // seguono dati
    Wire.write(g_wanted.pages[page] + at, CHUNK);
    if (Wire.endTransmission() != 0) return false;
  }
  memcpy(g_shown.pages[page], g_wanted.pages[page], WIDTH);
  g_dirty[page] = false;
  return true;
}

bool start() {
  for (uint8_t address : ADDRESSES) {
    g_address = address;
    Wire.beginTransmission(address);
    if (Wire.endTransmission() != 0) continue;
    static const uint8_t init[] = {0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0xAD, 0x8B, 0xA1,
                                   0xC8, 0xDA, 0x12, 0x81, 0x7F, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6};
    if (!command(init, sizeof(init))) continue;
    // Prima si riempie la memoria e poi si accende: niente disturbi a schermo.
    memset(&g_wanted, 0, sizeof(g_wanted));
    bool ok = true;
    for (size_t page = 0; page < PAGES && ok; page++) ok = sendPage(page);
    const uint8_t on[] = {0xAF};
    if (ok && command(on, sizeof(on))) {
      Serial.printf("Display: 0x%02X\n", address);
      return true;
    }
  }
  return false;
}

View currentView() {
  View view;
  view.tick = millis() / 3000;
  view.hasTime = devices::timeSynced();
  if (view.hasTime) {
    const time_t now = time(nullptr);
    struct tm local;
    localtime_r(&now, &local);
    char text[12];
    strftime(text, sizeof(text), "%d/%m", &local);
    view.date = text;
    strftime(text, sizeof(text), "%H:%M", &local);
    view.time = text;
  }

  const bool lan = net::ethConnected() || net::wifiConnected();
  view.hotspot = !lan && net::apActive();
  if (view.hotspot) {
    view.ssid = net::apSsid().c_str();
    view.password = cfg::config().network.apPassword.c_str();
    view.ip = net::apIp().c_str();
  } else if (net::ethConnected()) {
    view.ip = net::ethIp().c_str();
  } else {
    view.ssid = cfg::config().network.wifiSsid.c_str();
    if (lan) view.ip = net::wifiIp().c_str();
  }
  view.host = (net::hostname() + ".local").c_str();

#if SHELTR_HAS_ZIGBEE
  view.zigbee = true;
  view.zigbeeState = zigbee::state().c_str();
  view.devices = zigbee::deviceCount();
  view.missing = zigbee::missingCount();
#endif

  view.cloud = mqtt::cloudState();
  if (view.cloud == "paired" && !mqtt::cloudConnected()) view.cloud = "connecting";  // non risponde piu'
  view.cloudCode = cfg::deviceCode().c_str();
  view.firmware = SHELTR_FW_VERSION;

  view.hasMains = true;
  view.battery = board_io::onBattery();
  view.hasBattery = cfg::config().power.battery;
  view.hasTemperature = board_io::temperature(view.temperature);
  panel::fill(view);
  return view;
}

}  // namespace

void begin() {
  // Il bus I2C lo apre gia' l'RTC; se l'utente l'ha disattivato lo si apre qui.
  if (!cfg::config().rtc.enabled) {
    Wire.begin(PIN_SDA, PIN_SCL, 100000);
    Wire.setTimeOut(50);
  }
  g_present = start();
  if (!g_present) Serial.println(F("Display: non trovato"));
  g_nextRetry = millis() + RETRY_MS;
}

void loop() {
  const uint32_t now = millis();
  if (!g_present) {
    if (static_cast<int32_t>(now - g_nextRetry) < 0) return;
    g_nextRetry = now + RETRY_MS;
    g_present = start();
    return;
  }

  if (static_cast<int32_t>(now - g_nextRefresh) >= 0) {
    g_nextRefresh = now + REFRESH_MS;
    draw(currentView(), g_wanted);
    for (size_t page = 0; page < PAGES; page++) {
      g_dirty[page] = memcmp(g_wanted.pages[page], g_shown.pages[page], WIDTH) != 0;
    }
  }
  // Una riga per giro (12 ms a 100 kHz): il resto del gateway non aspetta il display.
  for (size_t page = 0; page < PAGES; page++) {
    if (!g_dirty[page]) continue;
    if (!sendPage(page)) {
      log_w("Display scollegato");
      g_present = false;
      g_nextRetry = now + RETRY_MS;
    }
    return;
  }
}

bool present() { return g_present; }

void refresh() { g_nextRefresh = millis(); }

}  // namespace display

#else

namespace display {
void begin() {}
void loop() {}
bool present() { return false; }
void refresh() {}
}  // namespace display

#endif
