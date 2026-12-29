#include "gateway_apply.h"

#include <initializer_list>

#include "bus.h"
#include "devices.h"
#include "inputs.h"
#include "json_utils.h"
#include "mailer.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "onboard.h"
#include "panel.h"
#include "remote_config.h"
#include "rtc.h"
#include "settings.h"
#include "zigbee_link.h"

namespace gateway {

namespace {

constexpr size_t SYSTEM_PASSWORD_MIN = 4;

// Le parti della configurazione che, cambiando, chiedono di rifare qualcosa: di ognuna si tiene
// l'impronta, non due copie.
struct Fingerprint {
  String network;
  String ntp;
  String bus;
  String rtc;
  String mqtt;
  String cloud;
  String boards;
  String portal;
};

Fingerprint fingerprint() {
  JsonDocument doc(&SpiRamAllocator::instance());
  JsonObject root = doc.to<JsonObject>();
  cfg::toJson(root, true);
  root["network"].remove("wifiSsid");  // il WiFi si applica da se'
  root["network"].remove("wifiPassword");
  root["cloud"].remove("settingsRevision");
  const auto hash = [&root](std::initializer_list<const char *> sections) {
    String all;
    for (const char *section : sections) all += remote::hashOf(root[section]);
    return all;
  };
  Fingerprint print;
  print.network = hash({"network"});
  print.ntp = hash({"ntp"});
  print.bus = hash({"bus"});
  print.rtc = hash({"rtc"});
  print.mqtt = hash({"mqtt"});
  print.cloud = hash({"cloud"});
  print.boards = hash({"device", "boards", "sequences"});
  // Quello che il portale rispecchia: attraverso un DR154 rimandarlo costa traffico della SIM.
  print.portal = hash({"device", "boards", "sequences", "inputs", "roomColors", "display", "power"}) + String(cfg::config().bus.pollIntervalSec);
  return print;
}

// Applica la configurazione nuova toccando solo cio' che e' cambiato: salvare il nome di un
// ingresso non deve far cadere il collegamento col portale.
// Ritorna true se serve un riavvio (impostazioni di rete).
bool applyRuntimeConfig(const Fingerprint &before) {
  const Fingerprint after = fingerprint();
  if (after.bus != before.bus) {
    const cfg::BusCfg &bus = cfg::config().bus;
    Bus.reconfigure(bus.rx, bus.tx, bus.de, bus.baud, bus.timeoutMs);
  }
  if (after.rtc != before.rtc) rtc::reconfigure();
  if (after.ntp != before.ntp) net::reconfigureClock();
  inputs::reconfigure();
  panel::reconfigure();
  if (after.mqtt != before.mqtt) mqtt::reloadLocal();
  else if (after.boards != before.boards) mqtt::refreshDiscovery();
  if (after.cloud != before.cloud) mqtt::reloadCloud();
  else if (after.portal != before.portal) mqtt::publishConfig();
  return after.network != before.network;
}

}  // namespace

Applied apply(JsonObjectConst input) {
  Applied result;
  const Fingerprint before = fingerprint();
  const devices::FixedSnapshot fixedBefore;
  const String passwordBefore = cfg::config().auth.systemPassword;

  String password = input["auth"]["systemPassword"] | "";
  password.trim();
  if (password.length() > 0 && password.length() < SYSTEM_PASSWORD_MIN) {
    result.status = 400;
    result.error = F("La password di Configurazione e Sistema deve avere almeno 4 caratteri");
    return result;
  }
  if (!zigbee::checkBoards(input, result.error) || !cfg::applyJson(input, result.error)) {
    result.status = 400;
    return result;
  }
  zigbee::configChanged();
  onboard::configChanged();
  fixedBefore.sendChanged();
  if (!cfg::save()) {
    result.status = 500;
    result.error = F("Salvataggio configurazione fallito");
    return result;
  }
  result.passwordChanged = cfg::config().auth.systemPassword != passwordBefore;
  result.restart = applyRuntimeConfig(before);
  return result;
}

bool testEmail(const String &to, String &error) {
  const String recipients = to.length() ? to : cfg::config().email.recipients;
  if (recipients.indexOf('@') <= 0) {
    error = F("Indica almeno un indirizzo a cui mandare la prova");
    return false;
  }
  const String text = String(F("Notifica di prova da ")) + cfg::config().device.name +
                      F("\r\n\r\nSe leggi questo messaggio, il server di posta e' configurato bene.");
  String reason;
  if (mailer::sendNow(F(SHELTR_PRODUCT_NAME " - prova invio"), text, recipients, reason)) return true;
  error = String(F("Invio non riuscito: ")) + reason;
  return false;
}

}  // namespace gateway
