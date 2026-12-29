#include "zigbee_link.h"

#include "board_pins.h"

#if SHELTR_HAS_ZIGBEE

#include <driver/gpio.h>
#include <time.h>
#include <algorithm>
#include <deque>
#include <string>
#include <vector>

#include "devices.h"
#include "json_utils.h"
#include "link_codec.h"
#include "mqtt_bridge.h"
#include "panel.h"
#include "schedules.h"
#include "sequences.h"
#include "settings.h"

namespace zigbee {

namespace {

constexpr uint32_t BAUD = 115200;
constexpr uint32_t COMMAND_TIMEOUT_MS = 3500;  // il coordinatore risponde entro 2,5 s
constexpr uint32_t POLL_TIMEOUT_MS = 1000;     // lo va a chiedere al dispositivo, per 0,4 s al massimo
constexpr uint32_t HELLO_INTERVAL_MS = 3000;
constexpr uint32_t SILENCE_MS = 30000;  // il coordinatore si fa sentire ogni 10 s
constexpr uint32_t SAVE_DELAY_MS = 2000;
constexpr uint32_t CLOCK_INTERVAL_MS = 3600000;  // l'ora al coordinatore, per i termostati Tuya
constexpr uint32_t CLOCK_RETRY_MS = 10000;       // finche' non la sappiamo nemmeno noi
constexpr size_t MAX_BOARDS = 32;
constexpr size_t MAX_REMOVED = 32;
constexpr uint32_t REMOVE_RETRY_MS = 5000;

struct Device {
  String ieee;
  String name;
  String kind;  // light | dimmer | shutter | thermostat | probe | input | unknown
  String manufacturer;
  String model;
  String stage;  // ready | interview | failed
  String datapoints;  // Tuya fuori tabella: che cosa racconta
  uint8_t address = 0;
  uint8_t channels = 0;
  uint8_t scenario = 0;
  uint8_t lqi = 0;
  uint8_t inputs = 0;
  bool plug = false;  // luce che in realta' e' una presa
  bool online = false;
  bool batteryPowered = false;
  bool summer = false;
  bool heatingOnly = false;
  bool onOff = true;  // un coordinatore vecchio non lo dice, ma i suoi termostati si spengono tutti
  int battery = -1;
  int position = -1;
  bool hasTemperature = false;
  float temperature = 0;
  bool hasHumidity = false;
  float humidity = 0;
  bool hasPower = false;
  int power = 0;
  uint32_t seenAt = 0;
  bool listed = false;  // visto nell'ultimo elenco completo
};

struct Message {
  std::string sub;
  std::string payload;
};

struct Info {
  String firmware;
  String state = "offline";  // offline | starting | ready | failed
  uint8_t channel = 0;
  String pan;
  uint32_t uptime = 0;
  String antenna;  // internal | external; vuoto = coordinatore fino alla 0.9.4, non si sceglie
};

// Risposta attesa durante una transazione.
struct Expected {
  bool active = false;
  bool done = false;
  uint8_t address = 0;
  uint8_t command = 0;
  protocol::Frame frame;
  String error;
};

HardwareSerial *g_serial = nullptr;
std::deque<Message> g_queue;
std::vector<Device> g_devices;
Info g_info;
Expected g_expected;
uint16_t g_messageId = 0;
uint32_t g_lastMessageAt = 0;
uint32_t g_nextHelloAt = 0;
uint32_t g_nextClockAt = 0;
uint32_t g_pairingUntil = 0;
bool g_pairing = false;
String g_lastJoined;
uint32_t g_joinedAt = 0;
String g_lastError;
bool g_savePending = false;
uint32_t g_saveAt = 0;

// Tolti da qui: se il coordinatore li ha ancora, o li riaccoglie, li si toglie di nuovo. Uno
// che dormiva puo' non aver sentito l'ordine di uscire.
struct Removed {
  String ieee;
  uint32_t askedAt = 0;
};
std::vector<Removed> g_removed;

void writeSerial(const char *frame, size_t length, void *) {
  g_serial->write(reinterpret_cast<const uint8_t *>(frame), length);
}

void sendRaw(const char *sub, const uint8_t *data, size_t length) {
  if (g_serial == nullptr) return;
  linkcodec::encode(sub, data, length, ++g_messageId, writeSerial, nullptr);
}

void sendJson(const char *sub, JsonDocument &doc) {
  String text;
  serializeJson(doc, text);
  sendRaw(sub, reinterpret_cast<const uint8_t *>(text.c_str()), text.length());
}

void onMessage(const char *sub, const uint8_t *payload, size_t length, uint16_t, void *) {
  g_lastMessageAt = millis();
  if (g_expected.active && !g_expected.done) {
    if (strcmp(sub, "frame") == 0 && length == protocol::FRAME_LEN) {
      protocol::Frame frame;
      if (protocol::parse(payload, frame) && frame.address == g_expected.address &&
          frame.command == g_expected.command) {
        g_expected.frame = frame;
        g_expected.done = true;
        return;
      }
    } else if (strcmp(sub, "err") == 0) {
      JsonDocument doc;
      if (!deserializeJson(doc, payload, length) && doc["addr"] == g_expected.address &&
          doc["cmd"] == g_expected.command) {
        g_expected.error = doc["error"] | "comando rifiutato";
        g_expected.done = true;
        return;
      }
    }
  }
  // Il resto si elabora nel loop: qui si puo' essere nel mezzo di un comando.
  if (g_queue.size() < 128) {
    g_queue.push_back({sub, std::string(reinterpret_cast<const char *>(payload), length)});
  }
}

linkcodec::Decoder g_decoder(onMessage, nullptr);

void readSerial() {
  uint8_t buffer[128];
  size_t available = 0;
  while ((available = g_serial->available()) > 0) {
    const size_t read = g_serial->read(buffer, std::min(available, sizeof(buffer)));
    if (read == 0) return;
    g_decoder.feed(buffer, read);
  }
}

Device *find(const String &ieee) {
  for (Device &device : g_devices) {
    if (device.ieee == ieee) return &device;
  }
  return nullptr;
}

void addBusyAddresses(JsonDocument &doc) {
  JsonArray avoid = doc["avoid"].to<JsonArray>();
  for (const cfg::Board &board : cfg::config().boards) {
    if (!board.zigbee.length()) avoid.add(board.address);
  }
}

void sendHello() {
  // La risposta e' l'elenco completo: chi non c'e' piu' si toglie alla fine.
  for (Device &device : g_devices) device.listed = false;
  JsonDocument doc;
  addBusyAddresses(doc);
  sendJson("hello", doc);
}

void sendClock() {
  const time_t now = time(nullptr);
  if (now < 1700000000) {
    g_nextClockAt = millis() + CLOCK_RETRY_MS;
    return;
  }
  struct tm local;
  struct tm utc;
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);
  utc.tm_isdst = local.tm_isdst;  // cosi' mktime toglie anche l'ora legale
  JsonDocument doc;
  doc["utc"] = static_cast<uint32_t>(now);
  doc["off"] = static_cast<int32_t>(now - mktime(&utc));
  sendJson("time", doc);
  g_nextClockAt = millis() + CLOCK_INTERVAL_MS;
}

void sendName(const String &ieee, const String &name) {
  JsonDocument doc;
  doc["ieee"] = ieee;
  doc["name"] = name;
  sendJson("set", doc);
}

void scheduleSave() {
  g_savePending = true;
  g_saveAt = millis() + SAVE_DELAY_MS;
}

// ------------------------------------------------------- schede in configurazione

// Tipo di scheda che rappresenta il dispositivo; vuoto se non ne ha una (tasti, sensori).
String boardKind(const Device &device) {
  if (device.kind == "probe") return "thermostat";
  if (device.kind == "light" || device.kind == "dimmer" || device.kind == "shutter" ||
      device.kind == "thermostat") {
    return device.kind;
  }
  return String();
}

String channelName(const Device &device, uint8_t channel) {
  if (device.channels <= 1 || device.kind == "probe") return device.name;
  return device.name + " " + channel;
}

// Allinea la scheda al dispositivo. Stanze, nomi e profili restano quelli scelti
// dall'utente; indirizzo, tipo e numero di canali li decide il dispositivo.
void syncBoard(const Device &device) {
  if (device.stage != "ready" || device.address == 0) return;
  const String kind = boardKind(device);
  if (!kind.length()) return;
  const uint8_t channels =
      constrain(device.kind == "probe" ? 1 : device.channels, 1, cfg::maxChannelsForKind(kind));

  std::vector<cfg::Board> &boards = cfg::config().boards;
  cfg::Board *board = cfg::findBoardByZigbee(device.ieee);
  bool changed = false;
  if (board == nullptr) {
    if (boards.size() >= MAX_BOARDS) {
      g_lastError = F("Troppe schede: il dispositivo Zigbee non e' stato aggiunto");
      return;
    }
    cfg::Board created;
    created.id = cfg::newUuid();
    created.name = device.name;
    created.zigbee = device.ieee;
    created.channelStart = 1;
    created.channelEnd = 0;
    boards.push_back(created);
    board = &boards.back();
    changed = true;
  }
  if (board->address != device.address) {
    board->address = device.address;
    changed = true;
  }
  if (board->kind != kind) {
    board->kind = kind;
    board->channels.clear();
    changed = true;
  }
  if (board->channels.size() != channels || board->channelEnd != channels) {
    while (board->channels.size() > channels) board->channels.pop_back();
    while (board->channels.size() < channels) {
      cfg::Channel channel;
      channel.channel = static_cast<uint8_t>(board->channels.size() + 1);
      channel.name = channelName(device, channel.channel);
      board->channels.push_back(channel);
    }
    board->channelStart = 1;
    board->channelEnd = channels;
    changed = true;
  }
  if (!changed) {
    // Il coordinatore tiene al massimo 48 caratteri.
    const String name = board->name.substring(0, 48);
    if (name != device.name) sendName(device.ieee, name);
    return;
  }
  scheduleSave();
}

// Una scheda che se ne va: chi la usava non deve restare a comandare qualcosa che non c'e'.
void dropLinks(const String &boardId) {
  for (const String &sequence : cfg::dropBoardLinks(boardId)) sequences::stop(sequence);
}

void removeBoard(const String &ieee) {
  std::vector<cfg::Board> &boards = cfg::config().boards;
  for (size_t i = 0; i < boards.size(); i++) {
    if (boards[i].zigbee != ieee) continue;
    devices::setBoardOnline(boards[i].address, false, F("Dispositivo Zigbee rimosso"));
    dropLinks(boards[i].id);
    boards.erase(boards.begin() + i);
    panel::reconfigure();
    scheduleSave();
    return;
  }
}

Removed *removed(const String &ieee) {
  for (Removed &item : g_removed) {
    if (item.ieee == ieee) return &item;
  }
  return nullptr;
}

void askRemoval(const String &ieee) {
  Removed *item = removed(ieee);
  if (item == nullptr) {
    if (g_removed.size() >= MAX_REMOVED) g_removed.erase(g_removed.begin());
    g_removed.push_back({ieee, 0});
    item = &g_removed.back();
  }
  item->askedAt = millis();
  JsonDocument doc;
  doc["ieee"] = ieee;
  sendJson("del", doc);
}

// ------------------------------------------------------- messaggi del coordinatore

void handleInfo(JsonDocument &doc) {
  const uint32_t uptime = doc["up"] | 0;
  const String state = doc["state"] | "starting";
  const bool restarted = uptime < g_info.uptime;
  const bool becameReady = state == "ready" && g_info.state != "ready";
  g_info.firmware = doc["fw"] | "";
  g_info.state = state;
  g_info.channel = doc["channel"] | 0;
  g_info.pan = doc["pan"] | "";
  g_info.antenna = doc["antenna"] | "";
  g_info.uptime = uptime;
  const uint16_t open = doc["open"] | 0;
  g_pairing = open > 0;
  g_pairingUntil = millis() + open * 1000UL;
  // Appena entra in rete (o dopo un suo riavvio) si chiede l'elenco completo.
  if (becameReady || restarted) {
    sendHello();
    g_nextClockAt = millis();
  }
}

void handleDevice(JsonDocument &doc) {
  const String ieee = doc["ieee"] | "";
  if (ieee.length() != 16) return;
  if (const Removed *gone = removed(ieee)) {
    if (millis() - gone->askedAt >= REMOVE_RETRY_MS) askRemoval(ieee);
    return;
  }
  Device *device = find(ieee);
  const bool isNew = device == nullptr;
  if (isNew) {
    g_devices.emplace_back();
    device = &g_devices.back();
    device->ieee = ieee;
  }
  const uint8_t previousAddress = device->address;
  const String previousStage = device->stage;
  const bool wasOnline = device->online;
  device->name = doc["name"] | "";
  device->kind = doc["kind"] | "unknown";
  device->plug = doc["plug"] | false;
  device->manufacturer = doc["manufacturer"] | "";
  device->model = doc["model"] | "";
  device->stage = doc["stage"] | "interview";
  device->datapoints = doc["datapoints"] | "";
  device->address = doc["address"] | 0;
  device->channels = doc["channels"] | 0;
  device->scenario = doc["scenario"] | 0;
  device->lqi = doc["lqi"] | 0;
  device->inputs = doc["inputs"] | 0;
  device->online = doc["online"] | false;
  device->batteryPowered = doc["battery_powered"] | false;
  device->summer = doc["summer"] | false;
  const bool heatingOnly = doc["heating_only"] | false;
  const bool modesChanged = device->heatingOnly != heatingOnly;
  device->heatingOnly = heatingOnly;
  const bool onOff = doc["on_off"] | true;
  const bool optionsChanged = device->listed && (modesChanged || device->onOff != onOff);
  device->onOff = onOff;
  device->battery = doc["battery"] | -1;
  device->position = doc["position"] | -1;
  device->hasTemperature = doc["temperature"].is<float>();
  device->temperature = doc["temperature"] | 0.0f;
  device->hasHumidity = doc["humidity"].is<float>();
  device->humidity = doc["humidity"] | 0.0f;
  device->hasPower = doc["power"].is<int>();
  device->power = doc["power"] | 0;
  device->seenAt = millis() - (doc["seen"] | 0) * 1000UL;
  device->listed = true;
  // Uno gia' conosciuto e rimesso in abbinamento ritrova il suo indirizzo: vale come trovato.
  const bool back = !isNew && ((!wasOnline && device->online) ||
                               (previousStage != device->stage && device->stage == "interview"));
  if (g_pairing && (isNew || back)) {
    g_lastJoined = ieee;
    g_joinedAt = millis() | 1;
  } else if (g_lastJoined == ieee && previousStage != device->stage) {
    g_joinedAt = millis() | 1;
  }

  syncBoard(*device);
  if (cfg::findBoardByZigbee(ieee) == nullptr) return;
  if (previousAddress != 0 && previousAddress != device->address) {
    devices::setBoardOnline(previousAddress, false, "");
  }
  devices::setBoardOnline(device->address, device->online,
                          device->online ? "" : "Dispositivo Zigbee non raggiungibile");
  if (device->kind == "thermostat") {
    devices::setThermostatSeason(device->address, device->summer);
    devices::setIdleSetpoint(device->address, doc["setpoint"] | 0.0f);
    if (modesChanged) mqtt::refreshDiscovery();  // Home Assistant: con o senza "cool"
    mqtt::thermostatKnown(optionsChanged);
  }
}

void handleFrame(const std::string &payload) {
  protocol::Frame frame;
  if (payload.size() != protocol::FRAME_LEN ||
      !protocol::parse(reinterpret_cast<const uint8_t *>(payload.data()), frame)) {
    return;
  }
  if (frame.command == protocol::CMD_POLL) {
    if (!cfg::isZigbeeAddress(frame.address)) return;
    const uint32_t before = devices::stateRevision();
    if (devices::applyPollFrame(frame)) mqtt::publishPolled(frame, before);
  } else if (frame.command == 0xAA) {
    // Un tasto o un sensore Zigbee ha attivato uno scenario: vale come se arrivasse dal
    // bus, e lo si ripete sul bus per le schede che hanno quella lista.
    Bus.sendRaw(frame.raw, false);
    Bus.fireTrigger(frame.g[0]);
  }
}

void handleMessage(const Message &message) {
  if (message.sub == "frame") {
    handleFrame(message.payload);
    return;
  }
  JsonDocument doc(&SpiRamAllocator::instance());
  if (deserializeJson(doc, message.payload)) return;
  if (message.sub == "info") {
    handleInfo(doc);
  } else if (message.sub == "dev") {
    handleDevice(doc);
  } else if (message.sub == "gone") {
    const String ieee = doc["ieee"] | "";
    for (size_t i = 0; i < g_devices.size(); i++) {
      if (g_devices[i].ieee == ieee) {
        g_devices.erase(g_devices.begin() + i);
        break;
      }
    }
    removeBoard(ieee);
  } else if (message.sub == "fail") {
    // "Non trovato" per uno gia' tolto non e' un errore.
    if (removed(doc["ieee"] | "") == nullptr) g_lastError = doc["error"] | "";
  } else if (message.sub == "lost") {
    const Device *device = find(doc["ieee"] | "");
    if (device != nullptr) schedules::commandLost(device->address);
  } else if (message.sub == "end") {
    // Elenco completo: chi non c'e' piu' sul coordinatore sparisce anche qui. La sua
    // scheda resta (con stanze e profili) finche' non la si elimina a mano.
    for (size_t i = g_devices.size(); i-- > 0;) {
      if (!g_devices[i].listed) g_devices.erase(g_devices.begin() + i);
    }
    for (const cfg::Board &board : cfg::config().boards) {
      if (board.zigbee.length() && find(board.zigbee) == nullptr) {
        devices::setBoardOnline(board.address, false, F("Dispositivo non presente nella rete Zigbee"));
      }
    }
  }
}

bool requireReady(String &error) {
  if (g_info.state == "ready") return true;
  error = g_info.state == "offline" ? F("Il coordinatore Zigbee non risponde")
                                    : F("La rete Zigbee si sta avviando");
  return false;
}

}  // namespace

void begin() {
  g_serial = new HardwareSerial(0);
  g_serial->setRxBufferSize(4096);
  g_serial->setTxBufferSize(1024);
  g_serial->begin(BAUD, SERIAL_8N1, PIN_U6_RX, PIN_U6_TX);
  // Con il coordinatore spento la linea resta ferma. Non con pinMode(): nel core 3 stacca il
  // pin dalla seriale appena aperta.
  gpio_pullup_en(static_cast<gpio_num_t>(PIN_U6_RX));
}

void loop() {
  if (g_serial == nullptr) return;
  readSerial();

  const uint32_t now = millis();
  // Pochi messaggi per giro: ognuno puo' muovere il bus o la configurazione.
  for (int i = 0; i < 8 && !g_queue.empty(); i++) {
    const Message message = g_queue.front();
    g_queue.pop_front();
    handleMessage(message);
  }

  if (g_info.state != "offline" && now - g_lastMessageAt > SILENCE_MS) {
    log_w("Il coordinatore Zigbee non risponde piu'");
    g_info = Info();
    g_pairing = false;
    for (Device &device : g_devices) {
      device.online = false;
      devices::setBoardOnline(device.address, false, F("Il coordinatore Zigbee non risponde"));
    }
  }
  if (g_info.state == "offline" && static_cast<int32_t>(now - g_nextHelloAt) >= 0) {
    g_nextHelloAt = now + HELLO_INTERVAL_MS;
    sendHello();
  }
  if (g_info.state == "ready" && static_cast<int32_t>(now - g_nextClockAt) >= 0) sendClock();
  static String reported = "offline";
  if (g_info.state != reported) {
    reported = g_info.state;
    if (reported == "offline") {
      Serial.println(F("Coordinatore Zigbee: non risponde"));
    } else {
      Serial.printf("Coordinatore Zigbee: %s, firmware %s, canale %u, PAN %s\n", reported.c_str(),
                    g_info.firmware.c_str(), g_info.channel, g_info.pan.c_str());
    }
  }
  if (g_pairing && static_cast<int32_t>(now - g_pairingUntil) >= 0) g_pairing = false;

  if (g_savePending && static_cast<int32_t>(now - g_saveAt) >= 0) {
    g_savePending = false;
    cfg::config().revision++;
    cfg::save();
    mqtt::refreshDiscovery();
    mqtt::publishConfig();
  }
}

bool ready() { return g_info.state == "ready"; }

String state() { return g_info.state; }

uint16_t pairingLeft() {
  if (!g_pairing) return 0;
  const int32_t left = static_cast<int32_t>(g_pairingUntil - millis());
  return left > 0 ? static_cast<uint16_t>((left + 999) / 1000) : 0;
}

size_t deviceCount() {
  size_t count = 0;
  for (const Device &device : g_devices) {
    if (device.stage == "ready") count++;
  }
  return count;
}

size_t missingCount() {
  return std::count_if(g_devices.begin(), g_devices.end(),
                       [](const Device &device) { return device.stage == "ready" && !device.online; });
}

bool joined(Joined &out) {
  const Device *device = g_lastJoined.length() ? find(g_lastJoined) : nullptr;
  if (device == nullptr) return false;
  out.name = device->name;
  out.kind = device->kind;
  out.stage = device->stage;
  out.model = device->model;
  // Tasti e sensori non rispondono a un indirizzo: mandano uno scenario.
  out.address = device->stage == "ready" && device->kind != "input" ? device->address : 0;
  return true;
}

uint32_t joinedAt() { return g_lastJoined.length() ? g_joinedAt : 0; }

bool handles(uint8_t address) {
  if (address == 0) return false;
  for (const Device &device : g_devices) {
    if (device.address == address) return true;
  }
  // Anche a coordinatore spento: il comando non deve finire sul bus.
  return cfg::isZigbeeAddress(address);
}

SheltrBus::Result transact(const uint8_t *raw, bool waitResponse) {
  SheltrBus::Result result;
  result.requestHex = protocol::toHex(raw);
  result.retryable = false;  // ripetere e' gia' compito della rete Zigbee
  if (g_serial == nullptr || g_info.state == "offline") {
    result.error = F("Il coordinatore Zigbee non risponde");
    return result;
  }
  readSerial();
  g_expected = Expected();
  g_expected.address = raw[1];
  g_expected.command = raw[2];
  g_expected.active = true;
  sendRaw("frame", raw, protocol::FRAME_LEN);

  bool silent = !waitResponse;
  for (uint8_t relay : protocol::RELAY_COMMANDS) {
    if (raw[2] == relay && raw[3] == 0x54) silent = true;  // toggle senza risposta
  }
  if (silent) {
    g_expected.active = false;
    result.ok = true;
    return result;
  }
  const uint32_t startedAt = millis();
  const uint32_t timeout = raw[2] == protocol::CMD_POLL ? POLL_TIMEOUT_MS : COMMAND_TIMEOUT_MS;
  while (!g_expected.done && millis() - startedAt < timeout) {
    readSerial();
    if (!g_expected.done) delay(2);
  }
  g_expected.active = false;
  if (!g_expected.done) {
    result.error = F("Nessuna risposta dal coordinatore Zigbee");
  } else if (g_expected.error.length()) {
    result.error = g_expected.error;
  } else {
    result.ok = true;
    result.hasFrame = true;
    result.frame = g_expected.frame;
    result.responseHex = protocol::toHex(g_expected.frame.raw);
  }
  return result;
}

bool isListed(const String &ieee) { return ieee.length() && find(ieee) != nullptr; }

bool isProbe(const String &ieee) {
  if (!ieee.length()) return false;
  const Device *device = find(ieee);
  return device != nullptr && device->kind == "probe";
}

bool isHeatingOnly(const String &ieee) {
  if (!ieee.length()) return false;
  const Device *device = find(ieee);
  return device != nullptr && device->heatingOnly;
}

bool hasOnOff(const String &ieee) {
  const Device *device = ieee.length() ? find(ieee) : nullptr;
  return device != nullptr && device->kind == "thermostat" && device->onOff;
}

bool pair(uint16_t seconds, String &error) {
  if (!requireReady(error)) return false;
  JsonDocument doc;
  doc["sec"] = seconds;
  addBusyAddresses(doc);
  sendJson("pair", doc);
  g_pairing = seconds > 0;
  g_pairingUntil = millis() + seconds * 1000UL;
  if (seconds > 0) {
    g_lastJoined = "";
    g_joinedAt = 0;
    g_removed.clear();  // adesso puo' rientrare chiunque
  }
  g_lastError = "";
  return true;
}

bool configure(const String &ieee, JsonObjectConst values, String &error) {
  if (!requireReady(error)) return false;
  Device *device = find(ieee);
  if (device == nullptr) {
    error = F("Dispositivo Zigbee non trovato");
    return false;
  }
  JsonDocument doc;
  doc["ieee"] = ieee;
  if (values["address"].is<int>()) {
    const int address = values["address"];
    if (address < 1 || address > 254) {
      error = F("Indirizzo non valido (1-254)");
      return false;
    }
    if (address != device->address) {
      for (const cfg::Board &board : cfg::config().boards) {
        if (board.address == address && board.zigbee != ieee) {
          error = String(F("Indirizzo gia' usato da ")) + board.name;
          return false;
        }
      }
      for (const Device &other : g_devices) {
        if (other.address == address) {
          error = String(F("Indirizzo gia' usato da ")) + other.name;
          return false;
        }
      }
    }
    doc["address"] = address;
  }
  if (values["scenario"].is<int>()) {
    const int scenario = values["scenario"];
    if (scenario < 0 || scenario > 255) {
      error = F("Numero di scenario non valido (0-255)");
      return false;
    }
    doc["scenario"] = scenario;
  }
  String name = values["name"] | "";
  name.trim();
  if (name.length()) {
    name = name.substring(0, 48);
    doc["name"] = name;
    cfg::Board *board = cfg::findBoardByZigbee(ieee);
    if (board != nullptr && board->name != name) {
      // Finche' i canali hanno il nome proposto dal dispositivo lo seguono.
      for (cfg::Channel &channel : board->channels) {
        if (channel.name == channelName(*device, channel.channel)) {
          channel.name = device->channels <= 1 || device->kind == "probe"
                             ? name
                             : name + " " + channel.channel;
        }
      }
      board->name = name;
      scheduleSave();
    }
    device->name = name;
  }
  sendJson("set", doc);
  // L'interfaccia rilegge subito: si mostra gia' il valore nuovo, il coordinatore
  // confermera' con il suo messaggio.
  if (doc["address"].is<int>()) device->address = doc["address"];
  if (doc["scenario"].is<int>()) device->scenario = doc["scenario"];
  syncBoard(*device);
  return true;
}

bool retry(const String &ieee, String &error) {
  if (!requireReady(error)) return false;
  JsonDocument doc;
  doc["ieee"] = ieee;
  sendJson("retry", doc);
  return true;
}

bool remove(const String &ieee, String &error) {
  const Device *device = find(ieee);
  if (device == nullptr && cfg::findBoardByZigbee(ieee) == nullptr) {
    error = F("Dispositivo Zigbee non trovato");
    return false;
  }
  if (device != nullptr) {
    if (!requireReady(error)) return false;
    // Appena mandato via si rimette spesso in cerca di una rete: col pairing aperto rientrerebbe.
    if (g_pairing && !pair(0, error)) return false;
    g_devices.erase(g_devices.begin() + (device - g_devices.data()));
  }
  askRemoval(ieee);  // anche se era rimasta solo la scheda: il coordinatore potrebbe averlo ancora
  removeBoard(ieee);
  return true;
}

bool reset(String &error) {
  if (g_serial == nullptr || g_info.state == "offline") {
    error = F("Il coordinatore Zigbee non risponde");
    return false;
  }
  JsonDocument doc;
  doc["confirm"] = true;
  sendJson("reset", doc);
  g_devices.clear();
  g_removed.clear();
  g_pairing = false;
  std::vector<cfg::Board> &boards = cfg::config().boards;
  for (size_t i = boards.size(); i-- > 0;) {
    if (!boards[i].zigbee.length()) continue;
    dropLinks(boards[i].id);
    boards.erase(boards.begin() + i);
  }
  panel::reconfigure();
  scheduleSave();
  return true;
}

bool setAntenna(const String &antenna, String &error) {
  if (g_serial == nullptr || g_info.state == "offline") {
    error = F("Il coordinatore Zigbee non risponde");
    return false;
  }
  if (!g_info.antenna.length()) {
    error = F("Aggiorna prima il coordinatore Zigbee, dalla sua USB");
    return false;
  }
  if (antenna != "internal" && antenna != "external") {
    error = F("Antenna non valida (internal, external)");
    return false;
  }
  JsonDocument doc;
  doc["antenna"] = antenna;
  sendJson("radio", doc);
  g_info.antenna = antenna;  // lo confermera' il suo prossimo messaggio
  return true;
}

void restart() {
  if (g_serial == nullptr) return;
  JsonDocument doc;
  doc["confirm"] = true;
  sendJson("restart", doc);
  g_serial->flush();
}

bool checkBoards(JsonObjectConst config, String &error) {
  for (JsonObjectConst board : config["boards"].as<JsonArrayConst>()) {
    if (strlen(board["zigbee"] | "") > 0) continue;
    const int address = board["address"] | -1;
    for (const Device &device : g_devices) {
      if (device.address == 0 || device.address != address) continue;
      error = String(F("L'indirizzo ")) + address + F(" e' gia' del dispositivo Zigbee \"") +
              device.name + F("\"");
      return false;
    }
  }
  return true;
}

void configChanged() {
  for (const Device &device : g_devices) syncBoard(device);
  if (g_info.state == "ready") sendHello();  // nuovi indirizzi da evitare
}

void statusJson(JsonObject out) {
  out["available"] = true;
  out["state"] = g_info.state;
  out["firmware"] = g_info.firmware;
  out["channel"] = g_info.channel;
  out["pan"] = g_info.pan;
  out["uptime"] = g_info.uptime;
  if (g_info.antenna.length()) out["antenna"] = g_info.antenna;
  out["pairing"] = pairingLeft();
  out["lastJoined"] = g_lastJoined;
  out["crcErrors"] = g_decoder.crcErrors();
  if (g_lastError.length()) out["lastError"] = g_lastError;
  JsonArray list = out["devices"].to<JsonArray>();
  for (const Device &device : g_devices) {
    JsonObject item = list.add<JsonObject>();
    item["ieee"] = device.ieee;
    item["name"] = device.name;
    item["kind"] = device.kind;
    if (device.plug) item["plug"] = true;
    item["manufacturer"] = device.manufacturer;
    item["model"] = device.model;
    item["stage"] = device.stage;
    if (device.datapoints.length()) item["datapoints"] = device.datapoints;
    item["address"] = device.address;
    item["channels"] = device.channels;
    item["scenario"] = device.scenario;
    item["online"] = device.online;
    item["lqi"] = device.lqi;
    item["inputs"] = device.inputs;
    item["batteryPowered"] = device.batteryPowered;
    if (device.battery >= 0) item["battery"] = device.battery;
    if (device.position >= 0) item["position"] = device.position;
    if (device.hasTemperature) item["temperature"] = roundf(device.temperature * 10.0f) / 10.0f;
    if (device.hasHumidity) item["humidity"] = roundf(device.humidity);
    if (device.hasPower) item["power"] = device.power;
    item["seenSec"] = (millis() - device.seenAt) / 1000;
    const cfg::Board *board = cfg::findBoardByZigbee(device.ieee);
    if (board != nullptr) item["boardId"] = board->id;
  }
  // Schede il cui dispositivo non e' (piu') nella rete: si possono eliminare.
  JsonArray orphans = out["orphans"].to<JsonArray>();
  for (const cfg::Board &board : cfg::config().boards) {
    if (!board.zigbee.length() || find(board.zigbee) != nullptr) continue;
    JsonObject item = orphans.add<JsonObject>();
    item["ieee"] = board.zigbee;
    item["name"] = board.name;
    item["address"] = board.address;
  }
}

void summaryJson(JsonObject out) {
  out["state"] = g_info.state;
  if (g_info.firmware.length()) out["firmware"] = g_info.firmware;
  if (g_info.channel) out["channel"] = g_info.channel;
  if (g_info.antenna.length()) out["antenna"] = g_info.antenna;
  if (pairingLeft()) out["pairing"] = true;
  if (g_lastJoined.length()) out["joined"] = g_lastJoined;
  if (g_lastError.length()) out["error"] = g_lastError;
  JsonArray list = out["devices"].to<JsonArray>();
  for (const Device &device : g_devices) {
    JsonObject item = list.add<JsonObject>();
    item["ieee"] = device.ieee;
    item["name"] = device.name;
    item["kind"] = device.kind;
    if (device.plug) item["plug"] = true;
    item["model"] = device.manufacturer.length() ? device.manufacturer + " " + device.model : device.model;
    if (device.stage != "ready") item["stage"] = device.stage;
    if (device.stage == "failed" && device.datapoints.length()) item["datapoints"] = device.datapoints;
    if (device.address) item["address"] = device.address;
    if (device.channels > 1) item["channels"] = device.channels;
    if (device.kind == "input" || device.inputs) item["scenario"] = device.scenario;
    if (device.online) item["online"] = true;
    // A decine: un segnale che balla di un punto non deve sembrare una novita'.
    if (device.lqi) item["signal"] = (device.lqi * 10 + 127) / 255 * 10;
    if (device.battery >= 0) item["battery"] = device.battery;
  }
  for (const cfg::Board &board : cfg::config().boards) {
    if (!board.zigbee.length() || find(board.zigbee) != nullptr) continue;
    JsonObject item = out["orphans"].add<JsonObject>();
    item["ieee"] = board.zigbee;
    item["name"] = board.name;
    item["address"] = board.address;
  }
}

}  // namespace zigbee

#else

namespace zigbee {

namespace {
bool unavailable(String &error) {
  error = F("Questa scheda non ha la radio Zigbee");
  return false;
}
}  // namespace

void begin() {}
void loop() {}
bool ready() { return false; }
String state() { return "offline"; }
uint16_t pairingLeft() { return 0; }
size_t deviceCount() { return 0; }
size_t missingCount() { return 0; }
bool joined(Joined &) { return false; }
uint32_t joinedAt() { return 0; }
bool handles(uint8_t) { return false; }
SheltrBus::Result transact(const uint8_t *, bool) { return SheltrBus::Result(); }
bool isListed(const String &) { return false; }
bool isProbe(const String &) { return false; }
bool isHeatingOnly(const String &) { return false; }
bool hasOnOff(const String &) { return false; }
bool pair(uint16_t, String &error) { return unavailable(error); }
bool configure(const String &, JsonObjectConst, String &error) { return unavailable(error); }
bool retry(const String &, String &error) { return unavailable(error); }
bool remove(const String &, String &error) { return unavailable(error); }
bool reset(String &error) { return unavailable(error); }
bool setAntenna(const String &, String &error) { return unavailable(error); }
void restart() {}
bool checkBoards(JsonObjectConst, String &) { return true; }
void configChanged() {}
void statusJson(JsonObject out) { out["available"] = false; }
void summaryJson(JsonObject) {}

}  // namespace zigbee

#endif
