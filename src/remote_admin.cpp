#include "remote_admin.h"

#include <algorithm>
#include <vector>

#include "board_io.h"
#include "bus.h"
#include "cloud_link.h"
#include "display.h"
#include "gateway_apply.h"
#include "json_utils.h"
#include "mailer.h"
#include "metrics.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "panel.h"
#include "power.h"
#include "remote_config.h"
#include "rtc.h"
#include "schedules.h"
#include "sequences.h"
#include "settings.h"
#include "devices.h"
#include "zigbee_link.h"

namespace remote {

namespace {

// Quanto si aspetta il portale con le impostazioni di rete nuove, prima di tornare a quelle di
// prima: un router che si riavvia ci mette un paio di minuti.
constexpr uint32_t TRIAL_MS = 5UL * 60UL * 1000UL;
// Prima di riavviarsi la risposta deve arrivare al portale, a 9600 baud.
constexpr int32_t RESTART_MIN_MS = 1500;
constexpr int32_t RESTART_MAX_MS = 15000;
// Dopo un'azione sui dispositivi Zigbee si racconta come va, senza che il portale lo richieda.
constexpr uint32_t WATCH_MS = 5UL * 60UL * 1000UL;
constexpr uint32_t WATCH_INTERVAL_MS = 2500;
constexpr size_t MAX_NETWORKS = 12;

uint32_t g_trialUntil = 0;     // 0 = niente in prova
uint32_t g_restartAsked = 0;   // 0 = nessun riavvio
bool g_restartAll = false;     // anche il coordinatore Zigbee
uint32_t g_watchUntil = 0;     // 0 = nessuno guarda
uint32_t g_nextWatch = 0;
String g_watchNews;

bool past(uint32_t at) { return static_cast<int32_t>(millis() - at) >= 0; }

void askRestart(bool all) {
  g_restartAsked = millis() | 1;
  g_restartAll = all;
}

// ------------------------------------------------------------------ le parti

void fillInfo(JsonObject out) {
  const cfg::Config &current = cfg::config();
  JsonDocument all(&SpiRamAllocator::instance());
  metrics::statusJson(all["cpu"].to<JsonObject>());
  net::statusJson(all["net"].to<JsonObject>());
  mqtt::statusJson(all["mqtt"].to<JsonObject>());
  mailer::statusJson(all["email"].to<JsonObject>());
  board_io::statusJson(all["io"].to<JsonObject>());
  sequences::statusJson(all["seq"].to<JsonObject>());
  JsonVariantConst from = all.as<JsonVariantConst>();

  out["board"] = SHELTR_BOARD_NAME;
  out["uptime"] = millis() / 1000;
  out["cpu"] = from["cpu"]["loopUsageAvgPercent"];
  out["heap"] = ESP.getFreeHeap();
  out["minHeap"] = from["cpu"]["minFreeHeap"];
  if (from["io"]["temperature"].is<float>()) out["temperature"] = from["io"]["temperature"];
  if (!cfg::filesystemMounted()) out["filesystem"] = false;
  if (cfg::backupRestored()) out["networkUndone"] = true;

  JsonObject network = out["net"].to<JsonObject>();
  if (net::ethConnected()) {
    network["type"] = "ethernet";
    network["ip"] = net::ethIp();
  } else if (net::wifiConnected()) {
    network["type"] = "wifi";
    network["ip"] = net::wifiIp();
    network["ssid"] = net::wifiSsid();
    network["rssi"] = net::wifiRssi();
  } else {
    network["type"] = "none";
  }
  if (net::apActive()) network["hotspot"] = net::apSsid();

  JsonObject bus = out["bus"].to<JsonObject>();
  bus["sent"] = Bus.sentCount();
  bus["ok"] = Bus.okCount();
  bus["errors"] = Bus.errorCount();
  if (Bus.errorCount() && Bus.lastError().length()) bus["last"] = Bus.lastError();

  JsonVariantConst link = from["mqtt"]["cloud"]["link"];
  JsonObject line = out["link"].to<JsonObject>();
  line["repeated"] = link["repeated"];
  line["collisions"] = link["collisions"];
  line["lost"] = link["lost"];

  out["time"] = devices::timeSynced() ? devices::isoTimestamp() : String();
  if (current.rtc.enabled) out["rtc"] = rtc::present();
  out["schedules"] = schedules::appliedCount();
  out["sequences"] = from["seq"]["runCount"];
  if (current.mqtt.enabled) {
    out["mqtt"]["connected"] = from["mqtt"]["local"]["connected"];
    if (strlen(from["mqtt"]["local"]["lastError"] | "")) out["mqtt"]["error"] = from["mqtt"]["local"]["lastError"];
  }
  if (current.email.enabled) {
    out["email"]["sent"] = from["email"]["sent"];
    out["email"]["failed"] = from["email"]["failed"];
    if (strlen(from["email"]["lastError"] | "")) out["email"]["error"] = from["email"]["lastError"];
  }
}

// Cosa c'e' su questa scheda, insieme alle impostazioni: il portale mostra solo quello che serve.
void fillConfig(JsonObject out) {
  configJson(out);
  for (JsonObject input : out["inputs"].as<JsonArray>()) {
    if (panel::ownsButton(cfg::config().inputs[input["index"].as<size_t>()].gpio)) input["panel"] = true;
  }
  JsonArray has = out["has"].to<JsonArray>();
  if (SHELTR_HAS_ETHERNET) has.add("ethernet");
  if (SHELTR_HAS_ZIGBEE) has.add("zigbee");
  if (SHELTR_HAS_RELAYS) {
    has.add("relays");
    has.add("relayMemory");  // "ricorda lo stato", dalla 0.9.8
  }
  if (SHELTR_FIXED_PINS) has.add("fixedPins");
#if SHELTR_HAS_DISPLAY
  has.add("display");
#endif
  if (cloudlink::viaModule() && SHELTR_USR_ON_BUS) has.add("sharedBus");
}

// Segnale e batteria ballano da soli: non sono una novita' da raccontare.
String newsOf(JsonVariantConst zigbee) {
  JsonDocument doc(&SpiRamAllocator::instance());
  doc.set(zigbee);
  for (JsonObject device : doc["devices"].as<JsonArray>()) {
    device.remove("signal");
    device.remove("battery");
  }
  return hashOf(doc.as<JsonVariantConst>());
}

void watchZigbee() {
  g_watchUntil = (millis() + WATCH_MS) | 1;
  g_nextWatch = millis() + WATCH_INTERVAL_MS;
}

// ------------------------------------------------------------------ risposte

class Reply {
 public:
  explicit Reply(const String &id) : id_(id), doc_(&SpiRamAllocator::instance()) {
    doc_["type"] = "esp";
    if (id.length()) doc_["r"] = id;
  }
  JsonDocument &doc() { return doc_; }

  void send(bool done) {
    if (id_.length() && done) doc_["done"] = true;
    String text;
    text.reserve(measureJson(doc_) + 1);
    serializeJson(doc_, text);
    mqtt::publishReply(text);
  }

  // Una parte con la sua impronta: false se il portale ha gia' questa (`have`).
  bool add(const char *name, void (*fill)(JsonObject), const String &have = String()) {
    JsonDocument part(&SpiRamAllocator::instance());
    fill(part.to<JsonObject>());
    const String hash = hashOf(part.as<JsonVariantConst>());
    if (have == hash) return false;
    doc_["hash"][name] = hash;
    doc_[name] = part;
    return true;
  }

  void addZigbee() {
    add("zigbee", zigbee::summaryJson);
    g_watchNews = newsOf(doc_["zigbee"]);
    // Fuori dall'impronta: cambia ogni secondo.
    if (zigbee::pairingLeft()) doc_["pairingLeft"] = zigbee::pairingLeft();
  }

 private:
  String id_;
  JsonDocument doc_;
};

void refuse(const String &id, const String &error) {
  log_w("Richiesta del portale non eseguita: %s", error.c_str());
  Reply reply(id);
  reply.doc()["ok"] = false;
  reply.doc()["error"] = error;
  reply.send(true);
}

// ------------------------------------------------------------------ richieste

void get(const String &id, JsonObjectConst request) {
  const auto wants = [&request](const char *part) {
    for (JsonVariantConst item : request["want"].as<JsonArrayConst>()) {
      if (item == part) return true;
    }
    return false;
  };
  // Una parte per messaggio: attraverso un DR154 fra l'una e l'altra passano i comandi.
  Reply first(id);
  first.doc()["ok"] = true;
  if (wants("info")) fillInfo(first.doc()["info"].to<JsonObject>());
  std::vector<Reply> others;
  const auto part = [&](const char *name, void (*fill)(JsonObject)) {
    Reply reply(id);
    if (reply.add(name, fill, request["have"][name] | "")) {
      others.push_back(std::move(reply));
    } else {
      first.doc()["same"].add(name);
    }
  };
  if (wants("config")) part("config", fillConfig);
  if (SHELTR_HAS_ZIGBEE && wants("zigbee")) part("zigbee", zigbee::summaryJson);
  first.send(others.empty());
  for (size_t i = 0; i < others.size(); i++) others[i].send(i + 1 == others.size());
}

void set(const String &id, JsonObjectConst request) {
  JsonDocument patch(&SpiRamAllocator::instance());
  patch.set(request["config"]);
  if (!patch.is<JsonObject>()) {
    refuse(id, F("Niente da cambiare"));
    return;
  }
  sanitize(patch.as<JsonObject>(), cloudlink::viaModule() && SHELTR_USR_ON_BUS);

  const bool network = patch["network"].is<JsonObject>();
  // Una prova gia' in corso torna comunque alle ultime che funzionavano.
  if (network && !cfg::hasBackup() && !cfg::keepBackup()) {
    refuse(id, F("Memoria del gateway piena: impostazioni di rete non cambiate"));
    return;
  }
  const cfg::NetworkCfg before = cfg::config().network;
  const char *ssid = patch["network"]["wifiSsid"];
  // Un'altra rete senza password e' aperta: quella vecchia non c'entra.
  if (ssid != nullptr && before.wifiSsid != ssid && !strlen(patch["network"]["wifiPassword"] | "")) cfg::config().network.wifiPassword = "";
  const gateway::Applied applied = gateway::apply(patch.as<JsonObjectConst>());
  const cfg::NetworkCfg &now = cfg::config().network;
  const bool restart = applied.ok() && (applied.restart || before.wifiSsid != now.wifiSsid || before.wifiPassword != now.wifiPassword);
  if (network && !restart && g_trialUntil == 0) cfg::dropBackup();
  if (!applied.ok()) {
    cfg::config().network.wifiPassword = before.wifiPassword;
    refuse(id, applied.error);
    return;
  }
  log_i("Impostazioni cambiate dal portale%s", restart ? ", riavvio" : "");
  Reply reply(id);
  reply.doc()["ok"] = true;
  if (restart) reply.doc()["restart"] = true;
  reply.add("config", fillConfig);
  reply.send(true);
  if (restart) askRestart(false);
}

void fillNetworks(JsonArray out) {
  JsonDocument doc(&SpiRamAllocator::instance());
  net::scanNetworks(doc.to<JsonArray>());
  // La stessa rete arriva da piu' ripetitori: si tiene il segnale migliore.
  std::vector<JsonObjectConst> best;
  for (JsonObjectConst item : doc.as<JsonArrayConst>()) {
    if (!strlen(item["ssid"] | "")) continue;
    const auto same = std::find_if(best.begin(), best.end(), [&item](JsonObjectConst other) { return other["ssid"] == item["ssid"]; });
    if (same == best.end()) best.push_back(item);
    else if (same->operator[]("rssi").as<int>() < item["rssi"].as<int>()) *same = item;
  }
  std::sort(best.begin(), best.end(), [](JsonObjectConst a, JsonObjectConst b) { return a["rssi"].as<int>() > b["rssi"].as<int>(); });
  for (size_t i = 0; i < best.size() && i < MAX_NETWORKS; i++) {
    JsonObject item = out.add<JsonObject>();
    item["ssid"] = best[i]["ssid"];
    item["rssi"] = best[i]["rssi"];
    if (!best[i]["secure"].as<bool>()) item["open"] = true;
  }
}

// Azioni sui dispositivi Zigbee: la risposta e' come sono adesso.
bool zigbeeAction(const String &what, JsonObjectConst request, String &error) {
  const String ieee = request["ieee"] | "";
  if (what == "pair") return zigbee::pair(static_cast<uint16_t>(constrain(request["sec"] | 180, 0, 600)), error);
  if (what == "device") return zigbee::configure(ieee, request, error);
  if (what == "retry") return zigbee::retry(ieee, error);
  if (what == "remove") return zigbee::remove(ieee, error);
  if (what == "antenna") return zigbee::setAntenna(request["antenna"] | "", error);
  if (what == "reset") return zigbee::reset(error);
  error = F("Azione non conosciuta: aggiorna il firmware del gateway");
  return false;
}

void act(const String &id, JsonObjectConst request) {
  const String what = request["do"] | "";
  String error;
  Reply reply(id);
  bool ok = true;
  bool config = false;
  if (what == "restart") {
    askRestart(true);
    reply.doc()["restart"] = true;
  } else if (what == "wifi.scan") {
    fillNetworks(reply.doc()["networks"].to<JsonArray>());
  } else if (what == "email.test") {
    ok = gateway::testEmail("", error);
  } else if (what == "clock.set") {
    ok = rtc::setDateTime(request["time"] | "", error);
  } else if (what.startsWith("zigbee.")) {
    ok = zigbeeAction(what.substring(7), request, error);
    // Togliendo un dispositivo cambiano anche le pagine del display.
    config = what == "zigbee.remove" || what == "zigbee.reset";
  } else {
    ok = false;
    error = F("Azione non conosciuta: aggiorna il firmware del gateway");
  }
  if (!ok) {
    refuse(id, error);
    return;
  }
  reply.doc()["ok"] = true;
  if (what.startsWith("zigbee.")) {
    reply.addZigbee();
    watchZigbee();
  }
  if (config) reply.add("config", fillConfig);
  reply.send(true);
}

void watch() {
  if (g_watchUntil == 0 || !past(g_nextWatch)) return;
  if (past(g_watchUntil) || !mqtt::cloudConnected()) {
    g_watchUntil = 0;
    return;
  }
  g_nextWatch = millis() + WATCH_INTERVAL_MS;
  const String told = g_watchNews;
  Reply reply("");
  reply.addZigbee();
  if (g_watchNews != told) reply.send(false);
}

void trial() {
  if (g_trialUntil == 0) return;
  if (mqtt::cloudConnected()) {
    log_i("Impostazioni nuove confermate: il portale risponde");
    settle();
    return;
  }
  if (!past(g_trialUntil)) return;
  Serial.println(F("Con le impostazioni nuove il portale non risponde: tornano quelle di prima"));
  g_trialUntil = 0;
  if (cfg::restoreBackup()) {
    delay(200);
    ESP.restart();
  }
}

}  // namespace

void begin() {
  g_restartAsked = g_watchUntil = 0;
  g_trialUntil = cfg::hasBackup() ? (millis() + TRIAL_MS) | 1 : 0;
}

void settle() {
  g_trialUntil = 0;
  cfg::dropBackup();
}

void handle(JsonObjectConst request) {
  const String action = request["action"] | "";
  const String id = request["r"] | "";
  if (g_restartAsked != 0) {
    refuse(id, F("Il gateway si sta riavviando"));
    return;
  }
  if (action == "esp.get") get(id, request);
  else if (action == "esp.set") set(id, request);
  else if (action == "esp.do") act(id, request);
}

void loop() {
  watch();
  trial();
  if (g_restartAsked == 0) return;
  const int32_t waited = static_cast<int32_t>(millis() - g_restartAsked);
  if (waited < RESTART_MIN_MS || (waited < RESTART_MAX_MS && !cloudlink::idle())) return;
  log_w("Riavvio chiesto dal portale");
  if (g_restartAll) {
    zigbee::restart();
    delay(200);
  }
  ESP.restart();
}

}  // namespace remote
