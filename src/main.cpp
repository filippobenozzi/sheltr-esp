#include <Arduino.h>

#include "board_io.h"
#include "board_pins.h"
#include "bus.h"
#include "devices.h"
#include "display.h"
#include "inputs.h"
#include "metrics.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "notifier.h"
#include "onboard.h"
#include "panel.h"
#include "power.h"
#include "remote_admin.h"
#include "rtc.h"
#include "schedules.h"
#include "sequences.h"
#include "settings.h"
#include "updater.h"
#include "web_ui.h"
#include "zigbee_link.h"

void setup() {
  board_io::begin();  // per primo: i rele' non devono scattare
  Serial.begin(115200);
#if defined(CEREBRO_REMOTE)
  Serial.setTxTimeoutMs(0);  // console USB: senza nessuno che legge non si deve aspettare
#endif
  delay(300);
  Serial.println();
  Serial.println(F("========================================"));
  Serial.printf("  " SHELTR_PRODUCT_NAME " %s (%s)\n", SHELTR_FW_VERSION, SHELTR_BOARD_NAME);
  Serial.println(F("  Gateway protocollo AlgoDomo 1.6"));
  Serial.println(F("========================================"));

  cfg::begin();
  Serial.printf("Dispositivo: %s (%s)\n", cfg::config().device.name.c_str(),
                cfg::config().device.id.c_str());

  devices::begin();
  onboard::begin();
  rtc::begin();
  display::begin();
  panel::begin();
  inputs::begin();
  zigbee::begin();

  // Comandi di scenario inviati spontaneamente sul bus (AA01, AA02, …).
  Bus.onTrigger([](uint16_t trigger) {
    String error;
    if (!sequences::startByBusTrigger(trigger, error)) {
      log_w("Trigger bus AA%02X ignorato: %s", trigger, error.c_str());
    }
  });

  // Rele' a bordo e dispositivi Zigbee si vedono anche dal bus, come schede: se un altro
  // master li interroga o li comanda si risponde per loro.
  Bus.onFrame([](const protocol::Frame &frame) {
    if (!onboard::handles(frame.address) && !zigbee::handles(frame.address)) return;
    const SheltrBus::Result result = Bus.sendRaw(frame.raw);
    if (result.ok && result.hasFrame) Bus.reply(result.frame.raw);
  });

  net::begin();
  webserver::begin();
  updater::begin();
  mqtt::begin();
  remote::begin();
  notifier::begin();

  Serial.printf("Interfaccia locale: http://%s.local\n", cfg::config().network.hostname.c_str());
}

void loop() {
  const uint32_t startedAt = micros();

  net::loop();
  webserver::loop();
  mqtt::loop();
  remote::loop();
  devices::loop();
  inputs::loop();
  Bus.listen();
  zigbee::loop();
  schedules::loop();
  sequences::loop();
  rtc::loop();
  updater::loop();
  notifier::loop();
  board_io::loop();
  onboard::loop();
  power::loop();
  panel::loop();
  display::loop();

  metrics::sample(micros() - startedAt);
  delay(2);  // lascia girare il task idle (watchdog) e le attività di rete
}
