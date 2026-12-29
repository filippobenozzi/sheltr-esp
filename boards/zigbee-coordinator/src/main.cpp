// Cerebro Remote - coordinatore Zigbee (U6, Seeed XIAO ESP32-C6).
//
// Tiene la rete Zigbee e presenta ogni dispositivo al gateway (U1) come una scheda
// AlgoDomo: U1 gli manda i soliti frame da 14 byte e riceve le stesse risposte che darebbe
// una scheda sul bus. I due micro si parlano sulla seriale con l'incapsulamento di
// link_codec (CRC e messaggi lunghi):
//
//   U1 -> U6   frame   14 byte                       comando per un dispositivo
//              hello   {avoid:[..]}                   chiede stato e elenco
//              pair    {sec, avoid:[..]}              apre (sec>0) o chiude la rete
//              set     {ieee, name?, address?, scenario?}
//              retry   {ieee}                         rifa' il riconoscimento
//              del     {ieee}
//              time    {utc, off}                     ora, per i dispositivi che la chiedono
//              radio   {antenna:"internal"|"external"}
//              reset   {}                             cancella rete e dispositivi
//   U6 -> U1   frame   14 byte                       risposta, stato spontaneo, scenario
//              err     {addr, cmd, error}
//              info    {fw, state, channel, pan, open, devices, up, antenna}
//              dev     {ieee, name, address, kind, ...}
//              gone    {ieee}
//              fail    {ieee, error}                  set/del/retry non riusciti
//              lost    {ieee}                         comando mai confermato, si torna allo stato vero
//              end     {}                             fine dell'elenco chiesto con hello

#include <Arduino.h>
#include <driver/gpio.h>
#include <ArduinoJson.h>
#include <LittleFS.h>

#include <set>

#include "coordinator.h"
#include "link_codec.h"
#include "menu.h"
#include "radio_esp.h"

#ifndef SHELTR_FW_VERSION
#define SHELTR_FW_VERSION "0.0.0"
#endif

SET_LOOP_TASK_STACK_SIZE(12288);

namespace {

constexpr int PIN_LED = 0;  // D6 sulla scheda, acceso con livello alto
constexpr int PIN_TX = 16;
constexpr int PIN_RX = 17;
constexpr int PIN_RF_SWITCH = 3;  // basso = si puo' scegliere l'antenna
constexpr int PIN_ANTENNA = 14;   // alto = connettore esterno, basso = quella sulla scheda
constexpr uint32_t BAUD = 115200;
constexpr const char *STORE = "/devices.json";
constexpr const char *STORE_TMP = "/devices.tmp";
constexpr const char *SETTINGS = "/radio.json";  // resta anche rifacendo la rete
constexpr const char *SETTINGS_TMP = "/radio.tmp";
constexpr uint32_t SAVE_DELAY_MS = 1500;
constexpr uint32_t SAVE_FIRST_READINGS_MS = 20000;
constexpr uint32_t SAVE_READINGS_MS = 15UL * 60UL * 1000UL;  // letture: la flash si consuma
constexpr uint32_t INFO_INTERVAL_MS = 10000;
constexpr uint32_t DEVICE_INTERVAL_MS = 200;

HardwareSerial g_link(1);
zb::EspRadio g_radio;
uint16_t g_messageId = 0;
bool g_savePending = false;
bool g_saveLater = false;
bool g_readingsSaved = false;
uint32_t g_saveLaterAt = 0;
uint32_t g_saveAt = 0;
uint32_t g_infoAt = 0;
uint32_t g_devicesAt = 0;
bool g_restored = false;
bool g_storageReady = false;
bool g_externalAntenna = false;
uint32_t g_gatewayAt = 0;  // ultimo messaggio di U1
extern zb::Menu g_menu;
std::set<zb::Ieee> g_dirty;  // dispositivi da raccontare a U1

void writeLink(const char *frame, size_t length, void *) {
  g_link.write(reinterpret_cast<const uint8_t *>(frame), length);
}

void sendRaw(const char *sub, const uint8_t *data, size_t length) {
  linkcodec::encode(sub, data, length, ++g_messageId, writeLink, nullptr);
}

void sendJson(const char *sub, const JsonDocument &doc) {
  std::string text;
  serializeJson(doc, text);
  sendRaw(sub, reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

class LinkHost : public zb::Host {
 public:
  void sendFrame(const zb::Frame &frame) override { sendRaw("frame", frame.data(), frame.size()); }
  void sendError(uint8_t address, uint8_t command, const std::string &reason) override {
    JsonDocument doc;
    doc["addr"] = address;
    doc["cmd"] = command;
    doc["error"] = reason;
    sendJson("err", doc);
  }
  void deviceChanged(const zb::Device &device) override { g_dirty.insert(device.ieee); }
  void deviceRemoved(const zb::Ieee &ieee) override {
    g_dirty.erase(ieee);
    JsonDocument doc;
    doc["ieee"] = zb::ieeeText(ieee);
    sendJson("gone", doc);
  }
  void pairingChanged(uint16_t) override { g_infoAt = millis(); }
  void save() override {
    g_savePending = true;
    g_saveAt = millis() + SAVE_DELAY_MS;
  }
  void saveLater() override {
    if (g_savePending || g_saveLater) return;
    g_saveLater = true;
    // La prima volta presto: dopo un aggiornamento o un pairing non c'e' ancora niente da parte.
    g_saveLaterAt = millis() + (g_readingsSaved ? SAVE_READINGS_MS : SAVE_FIRST_READINGS_MS);
  }
  void commandLost(const zb::Ieee &ieee) override {
    JsonDocument doc;
    doc["ieee"] = zb::ieeeText(ieee);
    sendJson("lost", doc);
  }
  void trace(const std::string &line) override {
    if (!g_menu.live()) return;  // non in mezzo al menu
    const uint32_t now = millis();
    Serial.printf("[%lu.%03lu] %s\n", static_cast<unsigned long>(now / 1000),
                  static_cast<unsigned long>(now % 1000), line.c_str());
  }
};

LinkHost g_host;
zb::Coordinator g_coordinator(g_radio, g_host);

void sendInfo() {
  JsonDocument doc;
  doc["fw"] = SHELTR_FW_VERSION;
  const auto state = g_radio.network();
  doc["state"] = state == zb::EspRadio::Network::Ready    ? "ready"
                 : state == zb::EspRadio::Network::Failed ? "failed"
                                                          : "starting";
  doc["channel"] = g_radio.channel();
  char pan[8];
  snprintf(pan, sizeof(pan), "%04X", g_radio.panId());
  doc["pan"] = pan;
  doc["open"] = g_coordinator.pairingLeft();
  doc["devices"] = g_coordinator.devices().size();
  doc["up"] = millis() / 1000;
  doc["lost"] = g_radio.lostEvents();
  doc["antenna"] = g_externalAntenna ? "external" : "internal";
  sendJson("info", doc);
  g_infoAt = millis() + INFO_INTERVAL_MS;
}

void sendDevice(const zb::Device &device) {
  JsonDocument doc;
  const zb::State &state = device.state;
  doc["ieee"] = zb::ieeeText(device.ieee);
  doc["name"] = device.name;
  doc["address"] = device.address;
  doc["kind"] = zb::kindName(device.kind);
  if (device.plug) doc["plug"] = true;
  doc["channels"] = device.channels.size();
  doc["manufacturer"] = device.manufacturer;
  doc["model"] = device.model;
  doc["scenario"] = device.scenario;
  doc["stage"] = g_coordinator.stage(device);
  doc["online"] = device.online;
  doc["battery_powered"] = device.sleepy();
  doc["summer"] = device.summer;
  doc["lqi"] = device.lqi;
  doc["seen"] = (millis() - device.lastSeen) / 1000;
  doc["inputs"] = state.inputs;
  if (state.battery >= 0) doc["battery"] = state.battery;
  if (state.humidity >= 0) doc["humidity"] = state.humidity / 100.0f;
  if (state.hasTemperature) doc["temperature"] = state.temperature / 100.0f;
  if (device.kind == zb::Kind::Thermostat) {
    doc["heating_only"] = device.heatingOnly();
    doc["on_off"] = device.tuyaMap == nullptr || device.tuyaMap->power != 0;
    // Da spento il frame di polling dice 0: cosi' il gateway sa a quanto riaccenderlo.
    if (device.setpoint() > 0) doc["setpoint"] = device.setpoint() / 100.0f;
  }
  if (state.position >= 0) doc["position"] = state.position;
  if (state.hasPower) doc["power"] = state.powerW;
  // Tuya fuori tabella: quello che racconta basta di solito per aggiungerlo.
  if (!device.ready && device.tuyaEndpoint() != 0) doc["datapoints"] = tuya::describe(device.datapoints);
  sendJson("dev", doc);
}

// ------------------------------------------------------------------ salvataggio

void saveDevices() {
  if (!g_storageReady) return;
  JsonDocument doc;
  doc["version"] = 1;
  JsonArray list = doc["devices"].to<JsonArray>();
  for (const zb::Device &device : g_coordinator.devices()) {
    JsonObject item = list.add<JsonObject>();
    item["ieee"] = zb::ieeeText(device.ieee);
    item["short"] = device.shortAddress;
    item["cap"] = device.capability;
    item["address"] = device.address;
    item["name"] = device.name;
    item["manufacturer"] = device.manufacturer;
    item["model"] = device.model;
    item["scenario"] = device.scenario;
    item["summer"] = device.summer;
    item["ready"] = device.ready;
    // Ultime letture dei termostati a batteria: dopo un'interruzione di corrente passa un po'
    // prima che si rifacciano vivi. Anche "in funzione", finche' non lo ridicono loro.
    if (device.tuyaMap != nullptr && device.sleepy()) {
      const tuya::Thermostat &map = *device.tuyaMap;
      for (const tuya::Datapoint &point : device.datapoints) {
        if (point.id != map.power && point.id != map.setpoint && point.id != map.temperature &&
            point.id != map.program && point.id != map.season && point.id != map.battery &&
            point.id != map.heating) {
          continue;
        }
        JsonArray entry = item["last"].add<JsonArray>();
        entry.add(point.id);
        entry.add(point.type);
        entry.add(point.value);
      }
    } else if (device.kind == zb::Kind::Thermostat && device.sleepy()) {
      JsonObject climate = item["climate"].to<JsonObject>();
      if (device.state.hasTemperature) climate["temperature"] = device.state.temperature;
      climate["heat"] = device.state.heatSetpoint;
      climate["cool"] = device.state.coolSetpoint;
      climate["mode"] = device.state.systemMode;
      climate["heating"] = device.state.heating;
    }
    JsonArray endpoints = item["endpoints"].to<JsonArray>();
    for (const zb::Endpoint &endpoint : device.endpoints) {
      JsonObject entry = endpoints.add<JsonObject>();
      entry["id"] = endpoint.id;
      entry["profile"] = endpoint.profile;
      entry["device"] = endpoint.deviceId;
      for (uint16_t cluster : endpoint.in) entry["in"].add(cluster);
      for (uint16_t cluster : endpoint.out) entry["out"].add(cluster);
    }
  }
  for (const zb::Coordinator::Dismissed &gone : g_coordinator.dismissed()) {
    JsonObject item = doc["dismissed"].add<JsonObject>();
    item["ieee"] = zb::ieeeText(gone.ieee);
    item["short"] = gone.shortAddress;
  }
  // Prima il file nuovo, poi lo scambio: un'interruzione di corrente non perde l'elenco.
  File file = LittleFS.open(STORE_TMP, "w");
  if (!file) return;
  const size_t written = serializeJson(doc, file);
  file.close();
  if (written == 0 || !LittleFS.rename(STORE_TMP, STORE)) log_e("Elenco dispositivi non salvato");
}

std::vector<zb::Device> loadDevices() {
  std::vector<zb::Device> out;
  if (!g_storageReady) return out;
  File file = LittleFS.open(STORE, "r");
  if (!file) return out;
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, file);
  file.close();
  if (error) {
    log_e("Elenco dispositivi illeggibile: %s", error.c_str());
    return out;
  }
  std::vector<zb::Coordinator::Dismissed> dismissed;
  for (JsonObjectConst item : doc["dismissed"].as<JsonArrayConst>()) {
    zb::Coordinator::Dismissed gone;
    if (!zb::parseIeee(item["ieee"] | "", gone.ieee)) continue;
    gone.shortAddress = item["short"] | 0xFFFF;
    dismissed.push_back(gone);
    if (dismissed.size() >= zb::MAX_DISMISSED) break;
  }
  g_coordinator.restoreDismissed(std::move(dismissed));
  for (JsonObjectConst item : doc["devices"].as<JsonArrayConst>()) {
    zb::Device device;
    if (!zb::parseIeee(item["ieee"] | "", device.ieee)) continue;
    device.shortAddress = item["short"] | 0xFFFF;
    device.capability = item["cap"] | 0;
    device.address = item["address"] | 0;
    device.name = item["name"] | "";
    device.manufacturer = item["manufacturer"] | "";
    device.model = item["model"] | "";
    device.scenario = item["scenario"] | 0;
    device.summer = item["summer"] | false;
    for (JsonObjectConst entry : item["endpoints"].as<JsonArrayConst>()) {
      zb::Endpoint endpoint;
      endpoint.id = entry["id"] | 0;
      endpoint.profile = entry["profile"] | 0;
      endpoint.deviceId = entry["device"] | 0;
      for (JsonVariantConst cluster : entry["in"].as<JsonArrayConst>()) endpoint.in.push_back(cluster | 0);
      for (JsonVariantConst cluster : entry["out"].as<JsonArrayConst>()) endpoint.out.push_back(cluster | 0);
      device.endpoints.push_back(endpoint);
    }
    zb::classify(device);
    device.ready = (item["ready"] | false) && device.kind != zb::Kind::Unknown;
    std::vector<tuya::Datapoint> last;
    for (JsonArrayConst entry : item["last"].as<JsonArrayConst>()) {
      tuya::Datapoint point;
      point.id = entry[0] | 0;
      point.type = entry[1] | 0;
      point.value = entry[2] | 0;
      point.length = point.type == tuya::T_VALUE ? 4 : 1;
      if (point.id != 0) last.push_back(point);
    }
    if (!last.empty() && device.tuyaMap != nullptr) zb::applyDatapoints(device, last);
    const JsonObjectConst climate = item["climate"].as<JsonObjectConst>();
    if (!climate.isNull() && device.kind == zb::Kind::Thermostat && device.tuyaMap == nullptr) {
      device.state.hasTemperature = climate["temperature"].is<int>();
      device.state.temperature = climate["temperature"] | 0;
      device.state.heatSetpoint = climate["heat"] | 0;
      device.state.coolSetpoint = climate["cool"] | 0;
      device.state.systemMode = climate["mode"] | 0xFF;
      device.state.heating = climate["heating"] | false;
    }
    out.push_back(device);
    if (out.size() >= zb::MAX_DEVICES) break;
  }
  return out;
}

// --------------------------------------------------------------------- antenna

void applyAntenna() {
  pinMode(PIN_RF_SWITCH, OUTPUT);
  digitalWrite(PIN_RF_SWITCH, LOW);
  pinMode(PIN_ANTENNA, OUTPUT);
  digitalWrite(PIN_ANTENNA, g_externalAntenna ? HIGH : LOW);
}

void loadAntenna() {
  if (g_storageReady) {
    File file = LittleFS.open(SETTINGS, "r");
    JsonDocument doc;
    if (file && !deserializeJson(doc, file)) g_externalAntenna = doc["antenna"] == "external";
  }
  applyAntenna();
}

// Vale subito, senza riavviare la rete.
void setAntenna(bool external) {
  if (external != g_externalAntenna) {
    g_externalAntenna = external;
    applyAntenna();
    if (g_storageReady) {
      JsonDocument doc;
      doc["antenna"] = external ? "external" : "internal";
      File file = LittleFS.open(SETTINGS_TMP, "w");
      const size_t written = file ? serializeJson(doc, file) : 0;
      if (file) file.close();
      if (written == 0 || !LittleFS.rename(SETTINGS_TMP, SETTINGS)) log_e("Scelta dell'antenna non salvata");
    }
  }
  sendInfo();
}

void restartBoard() {
  if (g_savePending || g_saveLater) saveDevices();
  delay(50);
  ESP.restart();
}

void resetNetwork() {
  if (g_storageReady) LittleFS.remove(STORE);
  g_radio.factoryReset();
}

// --------------------------------------------------------------------- console

class UsbConsole : public zb::Console {
 public:
  void print(const std::string &text) override { Serial.write(reinterpret_cast<const uint8_t *>(text.data()), text.size()); }
  std::string version() override { return SHELTR_FW_VERSION; }
  std::string network() override {
    char out[96];
    const auto state = g_radio.network();
    if (state != zb::EspRadio::Network::Ready) {
      return state == zb::EspRadio::Network::Failed ? "Rete non avviata" : "Rete in avvio";
    }
    snprintf(out, sizeof(out), "Rete attiva, canale %u, PAN %04X. ", g_radio.channel(), g_radio.panId());
    if (g_gatewayAt == 0) return std::string(out) + "Il gateway non si e' ancora fatto sentire";
    return std::string(out) + "Gateway sentito " + std::to_string((millis() - g_gatewayAt) / 1000) + " s fa";
  }
  bool ready() override { return g_restored; }
  bool externalAntenna() override { return g_externalAntenna; }
  void setExternalAntenna(bool external) override { setAntenna(external); }
  void restart() override { restartBoard(); }
  void resetNetwork() override { ::resetNetwork(); }
};

UsbConsole g_console;
zb::Menu g_menu(g_coordinator, g_console);

// --------------------------------------------------------------- messaggi da U1

void fail(const char *ieee, const std::string &error) {
  JsonDocument doc;
  doc["ieee"] = ieee;
  doc["error"] = error;
  sendJson("fail", doc);
}

std::vector<uint8_t> addresses(JsonVariantConst list) {
  std::vector<uint8_t> out;
  for (JsonVariantConst item : list.as<JsonArrayConst>()) {
    const int value = item | 0;
    if (value > 0 && value < 255) out.push_back(static_cast<uint8_t>(value));
  }
  return out;
}

void onLinkMessage(const char *sub, const uint8_t *payload, size_t length, uint16_t, void *) {
  g_gatewayAt = millis() | 1;
  if (strcmp(sub, "frame") == 0) {
    if (length != zb::FRAME_LEN || !g_restored) return;
    zb::Frame frame;
    std::copy(payload, payload + length, frame.begin());
    g_coordinator.onFrame(frame);
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) return;
  if (strcmp(sub, "hello") == 0) {
    if (g_menu.live()) Serial.println("Il gateway si e' presentato");
    g_coordinator.setBusyAddresses(addresses(doc["avoid"]));
    sendInfo();
    if (!g_restored) return;  // l'elenco parte appena la rete e' pronta
    for (const zb::Device &device : g_coordinator.devices()) {
      sendDevice(device);
      if (device.ready && device.online) g_host.sendFrame(zb::pollFrame(device));
    }
    g_dirty.clear();
    JsonDocument end;
    end["devices"] = g_coordinator.devices().size();
    sendJson("end", end);
    return;
  }
  if (strcmp(sub, "pair") == 0) {
    if (doc["avoid"].is<JsonArrayConst>()) g_coordinator.setBusyAddresses(addresses(doc["avoid"]));
    const int seconds = doc["sec"] | 0;
    if (g_menu.live()) Serial.printf("Pairing: %d s\n", seconds);
    g_coordinator.pair(static_cast<uint16_t>(constrain(seconds, 0, 900)), {});
    return;
  }
  if (strcmp(sub, "time") == 0) {
    g_coordinator.setClock(doc["utc"] | 0UL, doc["off"] | 0L);
    return;
  }
  if (strcmp(sub, "restart") == 0) {
    Serial.println("Riavvio chiesto dal gateway");
    restartBoard();
  }
  if (strcmp(sub, "reset") == 0) resetNetwork();
  if (strcmp(sub, "radio") == 0) {
    const std::string antenna = doc["antenna"] | "";
    if (antenna == "internal" || antenna == "external") setAntenna(antenna == "external");
    return;
  }

  const char *text = doc["ieee"] | "";
  zb::Ieee ieee;
  if (!zb::parseIeee(text, ieee)) return;
  std::string error;
  if (strcmp(sub, "set") == 0) {
    const std::string name = doc["name"] | "";
    if (!g_coordinator.configure(ieee, doc["name"].is<const char *>() ? &name : nullptr,
                                 doc["address"] | -1, doc["scenario"] | -1, error)) {
      fail(text, error);
    }
  } else if (strcmp(sub, "retry") == 0) {
    if (!g_coordinator.interviewAgain(ieee, error)) fail(text, error);
  } else if (strcmp(sub, "del") == 0) {
    g_coordinator.remove(ieee);
  }
}

linkcodec::Decoder g_decoder(onLinkMessage, nullptr);

void updateLed(uint32_t now) {
  bool on = false;
  if (g_coordinator.pairingLeft() > 0) on = (now / 150) % 2 == 0;                      // pairing
  else if (g_radio.network() == zb::EspRadio::Network::Ready) on = (now % 3000) < 60;  // tutto bene
  else if (g_radio.network() == zb::EspRadio::Network::Failed) on = true;
  else on = (now / 500) % 2 == 0;  // rete in avvio
  digitalWrite(PIN_LED, on ? HIGH : LOW);
}

}  // namespace

void setup() {
  pinMode(PIN_LED, OUTPUT);
  Serial.setTxBufferSize(4096);  // l'elenco dei dispositivi deve starci intero
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // senza nessuno in ascolto sulla USB non si aspetta
  Serial.printf("\nCerebro Remote - coordinatore Zigbee %s\n", SHELTR_FW_VERSION);

  g_storageReady = LittleFS.begin(true, "/littlefs", 6, "littlefs");
  if (!g_storageReady) Serial.println("Memoria dei dispositivi non disponibile");
  loadAntenna();  // prima di accendere la radio
  Serial.printf("Antenna %s. Premi un tasto per il menu\n", g_externalAntenna ? "esterna" : "interna");

  // A riposo la linea di un gateway acceso sta alta: se cede al pull-down non c'e' nessuno.
  pinMode(PIN_RX, INPUT_PULLDOWN);
  delay(5);
  Serial.printf("Linea dal gateway: %s\n",
                digitalRead(PIN_RX) == HIGH ? "presente" : "assente (gateway spento o scollegato)");
  g_link.setRxBufferSize(4096);
  g_link.setTxBufferSize(4096);
  g_link.begin(BAUD, SERIAL_8N1, PIN_RX, PIN_TX);
  // A U1 spento la linea non deve ballare. Non con pinMode(): staccherebbe il pin dalla seriale.
  gpio_pullup_en(static_cast<gpio_num_t>(PIN_RX));

  g_radio.begin();
  sendInfo();
}

void loop() {
  const uint32_t now = millis();

  if (!g_restored && g_radio.network() == zb::EspRadio::Network::Ready) {
    g_restored = true;
    g_coordinator.restore(loadDevices(), now);
    Serial.printf("Rete pronta: canale %u, PAN %04X, %u dispositivi\n", g_radio.channel(),
                  g_radio.panId(), static_cast<unsigned>(g_coordinator.devices().size()));
    for (const zb::Device &device : g_coordinator.devices()) {
      g_dirty.insert(device.ieee);
      Serial.printf("- %s \"%s\" %s %s: indirizzo %u, capability %02X, %s\n",
                    zb::ieeeText(device.ieee).c_str(), device.name.c_str(), device.manufacturer.c_str(),
                    device.model.c_str(), device.address, device.capability,
                    device.sleepy() ? "a batteria" : "alimentato");
      if (!device.datapoints.empty()) {
        Serial.printf("  ultime letture: %s\n", tuya::describe(device.datapoints).c_str());
      }
    }
    g_infoAt = now;
  }

  uint8_t buffer[256];
  size_t available = 0;
  while ((available = g_link.available()) > 0) {
    const size_t read = g_link.read(buffer, std::min(available, sizeof(buffer)));
    if (read == 0) break;
    g_decoder.feed(buffer, read);
  }

  if (g_restored) {
    g_coordinator.tick(now);
    g_radio.poll(g_coordinator);
  }

  while (Serial.available() > 0) g_menu.key(static_cast<char>(Serial.read()), now);
  g_menu.tick(now);

  if (!g_dirty.empty() && static_cast<int32_t>(now - g_devicesAt) >= 0) {
    g_devicesAt = now + DEVICE_INTERVAL_MS;
    const zb::Ieee ieee = *g_dirty.begin();
    g_dirty.erase(g_dirty.begin());
    if (const zb::Device *device = g_coordinator.find(ieee)) sendDevice(*device);
  }
  if (static_cast<int32_t>(now - g_infoAt) >= 0) sendInfo();
  if (g_saveLater && static_cast<int32_t>(now - g_saveLaterAt) >= 0) {
    g_saveLater = false;
    g_readingsSaved = true;
    g_host.save();
  }
  if (g_savePending && static_cast<int32_t>(now - g_saveAt) >= 0) {
    g_savePending = g_saveLater = false;
    saveDevices();
  }
  updateLed(now);
  delay(2);
}
