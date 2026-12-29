#include "settings.h"

#include <LittleFS.h>

#include <algorithm>

#include "board_pins.h"
#include "json_utils.h"

namespace cfg {

const char *ROOM_PALETTE[10] = {
    "#f9d5d3",  // rosa corallo
    "#fde2c8",  // pesca
    "#faf3c0",  // giallo crema
    "#d9efd3",  // verde menta
    "#c9e9e3",  // acqua
    "#d4e5f7",  // azzurro polvere
    "#dcd6f7",  // lilla
    "#f3d9ec",  // rosa orchidea
    "#ece0d1",  // sabbia
    "#e3e7ee",  // grigio perla
};

namespace {

constexpr const char *CONFIG_PATH = "/config.json";
constexpr const char *BACKUP_PATH = "/config-prima.json";
constexpr const char *RESTORED_PATH = "/config-tornata";
Config g_config;
bool g_fsMounted = false;
bool g_backup = false;  // c'e' una configurazione messa da parte
bool g_restored = false;  // l'ultima messa da parte e' stata rimessa

int toInt(JsonVariantConst value, int fallback) {
  if (value.is<int>() || value.is<float>()) return value.as<int>();
  if (value.is<const char *>()) {
    const char *text = value.as<const char *>();
    if (text == nullptr || *text == '\0') return fallback;
    return atoi(text);
  }
  if (value.is<bool>()) return value.as<bool>() ? 1 : 0;
  return fallback;
}

float toFloat(JsonVariantConst value, float fallback) {
  if (value.is<float>() || value.is<int>()) return value.as<float>();
  if (value.is<const char *>()) {
    String text = value.as<const char *>();
    text.replace(',', '.');
    if (!text.length()) return fallback;
    return text.toFloat();
  }
  return fallback;
}

bool toBool(JsonVariantConst value, bool fallback) {
  if (value.is<bool>()) return value.as<bool>();
  if (value.is<int>()) return value.as<int>() != 0;
  if (value.is<const char *>()) {
    String text = value.as<const char *>();
    text.toLowerCase();
    if (text == "1" || text == "true" || text == "on" || text == "yes") return true;
    if (text == "0" || text == "false" || text == "off" || text == "no") return false;
  }
  return fallback;
}

String toText(JsonVariantConst value, const String &fallback) {
  if (value.is<const char *>()) {
    String text = value.as<const char *>();
    text.trim();
    return text.length() ? text : fallback;
  }
  if (value.is<int>() || value.is<float>()) return String(value.as<float>(), 0);
  return fallback;
}

String normalizeTime(const String &value, const String &fallback) {
  int colon = value.indexOf(':');
  if (colon <= 0) return fallback;
  int hours = value.substring(0, colon).toInt();
  int minutes = value.substring(colon + 1).toInt();
  if (hours < 0 || hours > 23 || minutes < 0 || minutes > 59) return fallback;
  char buffer[6];
  snprintf(buffer, sizeof(buffer), "%02d:%02d", hours, minutes);
  return String(buffer);
}

uint8_t normalizeDays(JsonVariantConst value) {
  if (value.is<JsonArrayConst>()) {
    uint8_t mask = 0;
    for (JsonVariantConst item : value.as<JsonArrayConst>()) {
      const int day = toInt(item, 0);
      if (day >= 1 && day <= 7) mask |= (1 << (day - 1));
    }
    return mask ? mask : 0x7F;
  }
  if (value.is<int>()) {
    const uint8_t mask = static_cast<uint8_t>(value.as<int>()) & 0x7F;
    return mask ? mask : 0x7F;
  }
  return 0x7F;
}

void daysToJson(uint8_t mask, JsonArray out) {
  for (uint8_t day = 1; day <= 7; day++) {
    if (mask & (1 << (day - 1))) out.add(day);
  }
}

void defaultInputs(std::vector<InputCfg> &inputs) {
  const int8_t pins[INPUT_COUNT] = SHELTR_INPUT_PINS_DEFAULT;
  const char *names[INPUT_COUNT] = SHELTR_INPUT_NAMES_DEFAULT;
  inputs.assign(INPUT_COUNT, InputCfg());
  for (size_t i = 0; i < INPUT_COUNT; i++) {
    inputs[i].gpio = pins[i];
    inputs[i].name = names[i];
  }
}

// Dove i collegamenti sono sullo stampato valgono quelli della scheda, qualunque cosa dica la
// configurazione (per esempio un backup preso da un altro modello).
void applyFixedPins(Config &target) {
#if SHELTR_FIXED_PINS
  target.bus.tx = SHELTR_BUS_TX_DEFAULT;
  target.bus.rx = SHELTR_BUS_RX_DEFAULT;
  target.bus.de = SHELTR_BUS_DE_DEFAULT;
  target.rtc.enabled = SHELTR_RTC_ENABLED_DEFAULT;
  target.rtc.sda = SHELTR_RTC_SDA_DEFAULT;
  target.rtc.scl = SHELTR_RTC_SCL_DEFAULT;
  target.rtc.address = RtcCfg().address;
  const int8_t pins[INPUT_COUNT] = SHELTR_INPUT_PINS_DEFAULT;
  for (size_t i = 0; i < target.inputs.size() && i < INPUT_COUNT; i++) {
    target.inputs[i].gpio = pins[i];
    target.inputs[i].pullup = true;
    target.inputs[i].activeLow = true;
    if (pins[i] < 0) target.inputs[i].enabled = false;
  }
#else
  (void)target;
#endif
}

void applyDefaults(Config &target, bool keepNetwork) {
  NetworkCfg network = target.network;
  const String deviceId = target.device.id;  // l'UUID sopravvive al ripristino
  target = Config();
  target.device.id = deviceId.length() ? deviceId : newUuid();
  target.device.name = SHELTR_PRODUCT_NAME;
  target.bus.tx = SHELTR_BUS_TX_DEFAULT;
  target.bus.rx = SHELTR_BUS_RX_DEFAULT;
  target.bus.de = SHELTR_BUS_DE_DEFAULT;
  target.cloud.instanceName = target.device.name;
  target.mqtt.clientId = String("cerebro-") + target.device.id.substring(0, 8);
  if (keepNetwork) {
    target.network = network;
  } else {
    target.network.hostname = "cerebro";
  }
  // Nessuna scheda predefinita: l'impianto si configura dall'interfaccia.
  target.boards.clear();
  target.sequences.clear();

  // Gli 8 ingressi digitali esistono sempre, disattivati e sui GPIO previsti dalla scheda.
  defaultInputs(target.inputs);
}

void parseProfile(JsonVariantConst raw, const String &kind, Profile &profile) {
  profile.enabled = false;
  profile.entries.clear();
  if (!raw.is<JsonObjectConst>()) return;
  JsonObjectConst input = raw.as<JsonObjectConst>();
  profile.enabled = toBool(input["enabled"], false);
  JsonArrayConst entries = input["entries"].as<JsonArrayConst>();
  if (entries.isNull()) return;
  for (JsonVariantConst item : entries) {
    if (!item.is<JsonObjectConst>()) continue;
    JsonObjectConst entry = item.as<JsonObjectConst>();
    ProfileEntry parsed;
    parsed.days = normalizeDays(entry["days"]);
    if (kind == "thermostat") {
      parsed.from = normalizeTime(toText(entry["from"], "00:00"), "00:00");
      parsed.to = normalizeTime(toText(entry["to"], "23:59"), "23:59");
      parsed.setpoint = constrain(toFloat(entry["setpoint"], 21.0f), 5.0f, 30.0f);
      String mode = toText(entry["mode"], "winter");
      mode.toLowerCase();
      parsed.mode = (mode == "summer" || mode == "estate") ? "summer" : "winter";
    } else {
      parsed.time = normalizeTime(toText(entry["time"], "00:00"), "00:00");
      String action = toText(entry["action"], kind == "shutter" ? "down" : "off");
      action.toLowerCase();
      if (kind == "shutter") {
        parsed.action = (action == "up") ? "up" : "down";
      } else {
        parsed.action = (action == "on") ? "on" : "off";
      }
    }
    profile.entries.push_back(parsed);
    if (profile.entries.size() >= 24) break;
  }
}

void profileToJson(const Profile &profile, const String &kind, JsonObject out) {
  out["enabled"] = profile.enabled;
  JsonArray entries = out["entries"].to<JsonArray>();
  for (const ProfileEntry &entry : profile.entries) {
    JsonObject item = entries.add<JsonObject>();
    if (kind == "thermostat") {
      item["from"] = entry.from;
      item["to"] = entry.to;
      item["setpoint"] = entry.setpoint;
      item["mode"] = entry.mode;
    } else {
      item["time"] = entry.time;
      item["action"] = entry.action;
    }
    daysToJson(entry.days, item["days"].to<JsonArray>());
  }
}

bool isProbe(const Board &board) { return board.onboard == "probe"; }

// Come si presenta un termostato: stagione fissa, temperatura nascosta, temperatura fissa.
void parseFixed(JsonObjectConst item, Board &board) {
  board.fixedMode = "";
  board.hideSetpoint = false;
  board.fixedSetpoint = 0.0f;
  if (board.kind != "thermostat" || isProbe(board)) return;
  const String mode = toText(item["fixedMode"], "");
  if (mode == "winter" || mode == "summer") board.fixedMode = mode;
  board.hideSetpoint = toBool(item["hideSetpoint"], false);
  const float fixed = toFloat(item["fixedSetpoint"], 0.0f);
  if (board.hideSetpoint && fixed > 0.0f) board.fixedSetpoint = constrain(roundf(fixed * 2.0f) / 2.0f, 5.0f, 30.0f);
}

void fixedToJson(const Board &board, JsonObject item) {
  if (board.kind != "thermostat" || isProbe(board)) return;
  if (board.fixedMode.length()) item["fixedMode"] = board.fixedMode;
  else item["fixedMode"] = nullptr;
  item["hideSetpoint"] = board.hideSetpoint;
  if (board.fixedSetpoint > 0.0f) item["fixedSetpoint"] = board.fixedSetpoint;
  else item["fixedSetpoint"] = nullptr;
}

String relayMode(const String &value) {
  return value == "switch" || value == "thermostat" ? value : String("off");
}

// Indirizzo libero per una scheda a bordo: in fondo, lontano dal bus e dai dispositivi Zigbee
// (dal 200 in su).
uint8_t onboardAddress(const std::vector<Board> &boards, uint8_t preferred) {
  auto taken = [&boards](uint8_t address) {
    for (const Board &board : boards) {
      if (board.address == address) return true;
    }
    return false;
  };
  if (!taken(preferred)) return preferred;
  for (uint8_t address = 250; address > 0; address--) {
    if (!taken(address)) return address;
  }
  return preferred;
}

// Rele' e sonda in uso hanno una scheda, gli altri no. Nome, stanza e programmi restano quelli
// scelti; cambiando funzione a un rele' i programmi si azzerano, perche' sono di un altro tipo.
void syncOnboard(Config &target) {
  struct Item {
    const char *key;
    const char *kind;
    const char *name;
    uint8_t address;
  };
  std::vector<Item> wanted;
#if SHELTR_HAS_RELAYS
  const char *const keys[RELAY_COUNT] = {"relay1", "relay2"};
  const char *const names[RELAY_COUNT] = {"Relè 1", "Relè 2"};
  for (size_t i = 0; i < RELAY_COUNT; i++) {
    if (target.onboard.relays[i] == "off") continue;
    wanted.push_back({keys[i], target.onboard.relays[i] == "switch" ? "light" : "thermostat", names[i], static_cast<uint8_t>(251 + i)});
  }
  if (target.onboard.probe) wanted.push_back({"probe", "thermostat", "Sonda", 253});
#endif
  std::vector<Board> &boards = target.boards;
  for (size_t i = boards.size(); i-- > 0;) {
    if (!boards[i].onboard.length()) continue;
    bool keep = false;
    for (const Item &item : wanted) keep = keep || boards[i].onboard == item.key;
    for (size_t j = 0; j < i; j++) keep = keep && boards[j].onboard != boards[i].onboard;
    if (!keep) boards.erase(boards.begin() + i);
  }
  for (const Item &item : wanted) {
    size_t at = 0;
    while (at < boards.size() && boards[at].onboard != item.key) at++;
    if (at == boards.size()) {
      if (boards.size() >= MAX_BOARDS) break;
      Board created;
      created.id = newUuid();
      created.name = item.name;
      created.kind = item.kind;
      created.onboard = item.key;
      created.address = onboardAddress(boards, item.address);
      boards.push_back(created);
    }
    Board &board = boards[at];
    if (board.kind != item.kind) {
      board.kind = item.kind;
      for (Channel &channel : board.channels) channel.profile = Profile();
      parseFixed(JsonObjectConst(), board);
    }
    // Una scheda vera aggiunta allo stesso indirizzo ha la precedenza.
    for (size_t i = 0; i < boards.size(); i++) {
      if (i == at || boards[i].address != board.address) continue;
      board.address = onboardAddress(boards, item.address);
      break;
    }
    board.zigbee = "";
    board.channelStart = 1;
    board.channelEnd = 1;
    if (board.channels.empty()) {
      Channel channel;
      channel.name = board.name;
      board.channels.push_back(channel);
    }
    board.channels.resize(1);
    board.channels[0].channel = 1;
  }
}

// Un modulo; `index` serve ai valori predefiniti di quelli incompleti.
Board parseBoard(JsonObjectConst item, size_t index) {
  Board board;
  board.kind = toText(item["kind"], "light");
  board.kind.toLowerCase();
  if (board.kind != "light" && board.kind != "shutter" && board.kind != "dimmer" &&
      board.kind != "thermostat") {
    board.kind = "light";
  }
  const uint8_t maxChannels = maxChannelsForKind(board.kind);
  // L'id è un UUID generato alla creazione della scheda: qui viene solo preservato
  // (gli impianti già configurati mantengono il loro id storico) o creato se manca.
  const String incomingId = cleanText(toText(item["id"], ""), "");
  board.id = incomingId.length() ? slugify(incomingId, newUuid()) : newUuid();
  board.name = toText(item["name"], String("Scheda ") + index);
  board.address = constrain(toInt(item["address"], index), 0, 254);
  board.channelStart = constrain(toInt(item["channelStart"], 1), 1, maxChannels);
  board.channelEnd = constrain(toInt(item["channelEnd"], maxChannels), board.channelStart,
                               maxChannels);
  board.zigbee = toText(item["zigbee"], "");
  board.onboard = toText(item["onboard"], "");
  if (board.onboard != "relay1" && board.onboard != "relay2" && board.onboard != "probe") board.onboard = "";
  parseFixed(item, board);

  std::map<uint8_t, JsonObjectConst> saved;
  JsonArrayConst channels = item["channels"].as<JsonArrayConst>();
  if (!channels.isNull()) {
    for (JsonVariantConst channelRaw : channels) {
      if (!channelRaw.is<JsonObjectConst>()) continue;
      JsonObjectConst channelItem = channelRaw.as<JsonObjectConst>();
      const int number = toInt(channelItem["channel"], -1);
      if (number >= 1 && number <= maxChannels) saved[static_cast<uint8_t>(number)] = channelItem;
    }
  }

  for (uint8_t number = board.channelStart; number <= board.channelEnd; number++) {
    Channel channel;
    channel.channel = number;
    auto found = saved.find(number);
    if (found != saved.end()) {
      channel.name = toText(found->second["name"], defaultChannelName(board.kind, number));
      channel.room = toText(found->second["room"], "Senza stanza");
      channel.favorite = toBool(found->second["favorite"], false);
      channel.notifyOnChange = toBool(found->second["notifyOnChange"], false);
      parseProfile(found->second["profile"], board.kind, channel.profile);
    } else {
      channel.name = defaultChannelName(board.kind, number);
      channel.room = "Senza stanza";
    }
    board.channels.push_back(channel);
  }
  return board;
}

void parseBoards(JsonArrayConst input, std::vector<Board> &boards) {
  boards.clear();
  if (input.isNull()) return;
  size_t index = 0;
  for (JsonVariantConst raw : input) {
    if (!raw.is<JsonObjectConst>()) continue;
    JsonObjectConst item = raw.as<JsonObjectConst>();
    index++;
    Board board = parseBoard(item, index);
    for (const Board &existing : boards) {
      if (existing.id == board.id) board.id = newUuid();  // niente id duplicati sul bus
    }
    boards.push_back(board);
    if (boards.size() >= MAX_BOARDS) break;
  }
}

void parseSequences(JsonArrayConst input, std::vector<Sequence> &sequences) {
  sequences.clear();
  if (input.isNull()) return;
  size_t index = 0;
  for (JsonVariantConst raw : input) {
    if (!raw.is<JsonObjectConst>()) continue;
    JsonObjectConst item = raw.as<JsonObjectConst>();
    index++;
    Sequence sequence;
    sequence.id = slugify(toText(item["id"], ""), String("seq-") + index);
    sequence.name = toText(item["name"], sequence.id);
    sequence.room = toText(item["room"], "Senza stanza");
    sequence.favorite = toBool(item["favorite"], false);
    sequence.busTrigger = constrain(toInt(item["busTrigger"], 0), 0, 255);
    parseProfile(item["schedule"], "light", sequence.schedule);  // orari di avvio

    JsonArrayConst steps = item["steps"].as<JsonArrayConst>();
    if (!steps.isNull()) {
      for (JsonVariantConst stepRaw : steps) {
        if (!stepRaw.is<JsonObjectConst>()) continue;
        JsonObjectConst stepItem = stepRaw.as<JsonObjectConst>();
        SequenceStep step;
        step.channelId = toText(stepItem["channelId"], "");
        step.action = toText(stepItem["action"], "");
        step.action.toLowerCase();
        if (stepItem["value"].is<float>() || stepItem["value"].is<int>()) {
          step.value = toFloat(stepItem["value"], 0.0f);
          step.hasValue = true;
        }
        String mode = toText(stepItem["mode"], "");
        mode.toLowerCase();
        if (mode == "summer" || mode == "winter") step.mode = mode;
        step.delaySec = constrain(toInt(stepItem["delaySec"], 0), 0, 3600);
        if (!step.channelId.length() && !step.delaySec) continue;
        sequence.steps.push_back(step);
        if (sequence.steps.size() >= 32) break;
      }
    }
    sequences.push_back(sequence);
    if (sequences.size() >= 16) break;
  }
}

void sequenceToJson(const Sequence &sequence, JsonObject out) {
  out["id"] = sequence.id;
  out["name"] = sequence.name;
  out["room"] = sequence.room;
  out["favorite"] = sequence.favorite;
  out["busTrigger"] = sequence.busTrigger;
  JsonObject schedule = out["schedule"].to<JsonObject>();
  schedule["enabled"] = sequence.schedule.enabled;
  JsonArray entries = schedule["entries"].to<JsonArray>();
  for (const ProfileEntry &entry : sequence.schedule.entries) {
    JsonObject item = entries.add<JsonObject>();
    item["time"] = entry.time;
    daysToJson(entry.days, item["days"].to<JsonArray>());
  }
  JsonArray steps = out["steps"].to<JsonArray>();
  for (const SequenceStep &step : sequence.steps) {
    JsonObject item = steps.add<JsonObject>();
    item["channelId"] = step.channelId;
    item["action"] = step.action;
    if (step.hasValue) item["value"] = step.value;
    if (step.mode.length()) item["mode"] = step.mode;
    item["delaySec"] = step.delaySec;
  }
}

void parseInputs(JsonArrayConst input, std::vector<InputCfg> &inputs) {
  // Gli 8 ingressi esistono sempre: il JSON aggiorna solo quelli presenti.
  if (inputs.size() != INPUT_COUNT) defaultInputs(inputs);
  if (input.isNull()) return;

  size_t index = 0;
  for (JsonVariantConst raw : input) {
    if (index >= INPUT_COUNT) break;
    if (!raw.is<JsonObjectConst>()) {
      index++;
      continue;
    }
    JsonObjectConst item = raw.as<JsonObjectConst>();
    InputCfg &target = inputs[index];
    target.enabled = toBool(item["enabled"], target.enabled);
    target.gpio = constrain(toInt(item["gpio"], target.gpio), -1, 48);
    target.pullup = toBool(item["pullup"], target.pullup);
    target.activeLow = toBool(item["activeLow"], target.activeLow);
    target.debounceMs = constrain(toInt(item["debounceMs"], target.debounceMs), 5, 2000);
    target.name = toText(item["name"], target.name.length() ? target.name
                                                            : String("Ingresso ") + (index + 1));
    target.room = toText(item["room"], target.room.length() ? target.room : String("Senza stanza"));
    target.favorite = toBool(item["favorite"], target.favorite);
    target.notifyOnChange = toBool(item["notifyOnChange"], target.notifyOnChange);
    if (item["notifyText"].is<const char *>()) {
      target.notifyText = toText(item["notifyText"], "");
    }
    if (item["sequenceId"].is<const char *>()) {
      target.sequenceId = toText(item["sequenceId"], "");
    }
    index++;
  }
}

}  // namespace

Config &config() { return g_config; }

bool filesystemMounted() { return g_fsMounted; }

String cleanText(const String &value, const String &fallback) {
  String text = value;
  text.trim();
  return text.length() ? text : fallback;
}

String slugify(const String &value, const String &fallback) {
  String out;
  bool lastDash = false;
  for (size_t i = 0; i < value.length(); i++) {
    const char c = value[i];
    if (isalnum(static_cast<unsigned char>(c))) {
      out += static_cast<char>(tolower(c));
      lastDash = false;
    } else if (!lastDash && out.length()) {
      out += '-';
      lastDash = true;
    }
  }
  while (out.endsWith("-")) out.remove(out.length() - 1);
  return out.length() ? out : fallback;
}

uint8_t maxChannelsForKind(const String &kind) {
  if (kind == "shutter") return 4;
  if (kind == "dimmer") return 1;
  if (kind == "thermostat") return 1;
  return 8;
}

String defaultChannelName(const String &kind, uint8_t channel) {
  if (kind == "shutter") return String("Tapparella ") + channel;
  if (kind == "dimmer") return String("Dimmer ") + channel;
  if (kind == "thermostat") return String("Termostato ") + channel;
  return String("Luce ") + channel;
}

String kindLabel(const String &kind) {
  if (kind == "shutter") return "Tapparelle";
  if (kind == "dimmer") return "Dimmer";
  if (kind == "thermostat") return "Termostati";
  return "Luci";
}

String entityId(const String &boardId, uint8_t channel) {
  return boardId + "-c" + String(channel);
}

String roomColor(const String &room) {
  auto found = g_config.roomColors.find(room);
  if (found != g_config.roomColors.end()) return found->second;
  // Colore stabile derivato dal nome, come nel portale.
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < room.length(); i++) {
    hash ^= static_cast<uint8_t>(room[i]);
    hash *= 16777619u;
  }
  return ROOM_PALETTE[hash % ROOM_PALETTE_SIZE];
}

void setRoomColor(const String &room, const String &color) {
  if (!room.length()) return;
  g_config.roomColors[room] = color;
}

Board *findBoard(const String &boardId) {
  for (Board &board : g_config.boards) {
    if (board.id == boardId) return &board;
  }
  return nullptr;
}

Board *findBoardByAddress(uint8_t address) {
  for (Board &board : g_config.boards) {
    if (board.address == address) return &board;
  }
  return nullptr;
}

Board *findBoardByZigbee(const String &ieee) {
  if (!ieee.length()) return nullptr;
  for (Board &board : g_config.boards) {
    if (board.zigbee == ieee) return &board;
  }
  return nullptr;
}

Board *findBoardOnboard(const String &key) {
  for (Board &board : g_config.boards) {
    if (key.length() && board.onboard == key) return &board;
  }
  return nullptr;
}

bool isZigbeeAddress(uint8_t address) {
  const Board *board = findBoardByAddress(address);
  return board != nullptr && board->zigbee.length() > 0;
}

Sequence *findSequence(const String &sequenceId) {
  for (Sequence &sequence : g_config.sequences) {
    if (sequence.id == sequenceId) return &sequence;
  }
  return nullptr;
}

Sequence *findSequenceByBusTrigger(uint16_t trigger) {
  if (trigger == 0) return nullptr;
  for (Sequence &sequence : g_config.sequences) {
    if (sequence.busTrigger == trigger) return &sequence;
  }
  return nullptr;
}

String newUuid() {
  // UUID v4 costruito su esp_random() (alimentato dall'hardware RNG).
  uint8_t bytes[16];
  for (size_t i = 0; i < sizeof(bytes); i += 4) {
    const uint32_t value = esp_random();
    memcpy(bytes + i, &value, 4);
  }
  bytes[6] = (bytes[6] & 0x0F) | 0x40;  // versione 4
  bytes[8] = (bytes[8] & 0x3F) | 0x80;  // variante RFC 4122
  char buffer[37];
  snprintf(buffer, sizeof(buffer),
           "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", bytes[0],
           bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8], bytes[9],
           bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
  return String(buffer);
}

String deviceUid() {
  // MAC di fabbrica (eFuse): c'e' sempre, con o senza WiFi acceso.
  uint64_t mac = ESP.getEfuseMac();
#if CONFIG_SOC_IEEE802154_SUPPORTED
  // I chip con la radio Zigbee (C6) lo danno di 8 byte, con FF:FE in mezzo: senza toglierli
  // si perderebbero gli ultimi due, cioe' proprio quelli che distinguono una scheda dall'altra.
  mac = (mac & 0xFFFFFFULL) | ((mac >> 16) & 0xFFFFFF000000ULL);
#endif
  char text[13];
  snprintf(text, sizeof(text), "%02X%02X%02X%02X%02X%02X", static_cast<uint8_t>(mac), static_cast<uint8_t>(mac >> 8),
           static_cast<uint8_t>(mac >> 16), static_cast<uint8_t>(mac >> 24), static_cast<uint8_t>(mac >> 32),
           static_cast<uint8_t>(mac >> 40));
  return String(text);
}

String deviceCode() { return String("ESP-") + deviceUid().substring(6); }

void parsePortalAddress(const String &value, String &host, uint16_t &port) {
  String text = value;
  text.trim();
  const int scheme = text.indexOf("://");
  if (scheme >= 0) text = text.substring(scheme + 3);
  const int slash = text.indexOf('/');
  if (slash >= 0) text = text.substring(0, slash);
  const int colon = text.lastIndexOf(':');
  if (colon > 0) {
    const long parsed = text.substring(colon + 1).toInt();
    if (parsed > 0 && parsed <= 65535) port = static_cast<uint16_t>(parsed);
    text = text.substring(0, colon);
  }
  text.toLowerCase();
  host = text;
}

Channel *findChannel(const String &id, Board **boardOut) {
  for (Board &board : g_config.boards) {
    for (Channel &channel : board.channels) {
      if (entityId(board.id, channel.channel) == id) {
        if (boardOut != nullptr) *boardOut = &board;
        return &channel;
      }
    }
  }
  return nullptr;
}

std::vector<uint8_t> allAddresses() {
  std::vector<uint8_t> addresses;
  for (const Board &board : g_config.boards) {
    bool present = false;
    for (uint8_t value : addresses) {
      if (value == board.address) present = true;
    }
    if (!present) addresses.push_back(board.address);
  }
  return addresses;
}

void resetDefaults(bool keepNetwork) {
  applyDefaults(g_config, keepNetwork);
  g_config.revision++;
}

void profileJson(const Profile &profile, const String &kind, JsonObject out) {
  profileToJson(profile, kind, out);
}

void sequenceJson(const Sequence &sequence, JsonObject out) { sequenceToJson(sequence, out); }

void fixedJson(const Board &board, JsonObject out) { fixedToJson(board, out); }

namespace {

template <typename T>
bool assign(T &target, const T &value) {
  if (target == value) return false;
  target = value;
  return true;
}

// Cio' che il portale decide per un canale: si cambia solo quello che c'e' nel messaggio.
bool applyChannel(JsonObjectConst entry, const String &kind, Channel &channel) {
  bool changed = false;
  if (entry["name"].is<const char *>()) {
    changed |= assign(channel.name, cleanText(toText(entry["name"], ""), channel.name.c_str()));
  }
  if (entry["favorite"].is<bool>()) changed |= assign(channel.favorite, entry["favorite"].as<bool>());
  if (entry["notifyOnChange"].is<bool>()) changed |= assign(channel.notifyOnChange, entry["notifyOnChange"].as<bool>());
  // Stanza assegnata dal portale: la adottiamo, cosi' le due interfacce mostrano la stessa
  // organizzazione.
  if (entry["room"].is<const char *>()) {
    changed |= assign(channel.room, cleanText(toText(entry["room"], ""), "Senza stanza"));
  }
  if (entry["profile"].is<JsonObjectConst>()) {
    parseProfile(entry["profile"], kind, channel.profile);
    changed = true;
  }
  return changed;
}

Board *boardForPortal(JsonObjectConst item, uint8_t address, const String &kind) {
  const String id = toText(item["id"], "");
  for (Board &board : g_config.boards) {
    if (id.length() && board.id == id) return &board;
  }
  for (Board &board : g_config.boards) {
    if (board.address == address) return board.kind == kind ? &board : nullptr;
  }
  return nullptr;
}

bool addressFree(uint8_t address) {
  for (const Board &board : g_config.boards) {
    if (board.address == address) return false;
  }
  return true;
}

// Moduli scritti dal portale: si aggiungono quelli che mancano e si aggiornano gli altri. Da qui
// non se ne toglie nessuno, un elenco incompleto non deve cancellare l'impianto: per quello c'e'
// l'azione "board.remove".
bool applyCloudBoards(JsonArrayConst entries) {
  bool changed = false;
  for (JsonVariantConst raw : entries) {
    if (!raw.is<JsonObjectConst>()) continue;
    JsonObjectConst item = raw.as<JsonObjectConst>();
    Board incoming = parseBoard(item, 1);
    Board *board = boardForPortal(item, incoming.address, incoming.kind);
    if (board == nullptr) {
      // Un dispositivo Zigbee si aggiunge solo abbinandolo, rele' e sonda a bordo solo da qui.
      if (toBool(item["zigbee"], false) || toText(item["onboard"], "").length() || incoming.address == 0 || !addressFree(incoming.address)) continue;
      if (g_config.boards.size() >= MAX_BOARDS) break;
      incoming.zigbee = "";
      g_config.boards.push_back(incoming);
      changed = true;
      continue;
    }
    changed |= assign(board->name, incoming.name);
    if (!board->zigbee.length() && board->address != incoming.address && incoming.address != 0 &&
        addressFree(incoming.address)) {
      board->address = incoming.address;
      changed = true;
    }
    // Un portale che non conosce queste impostazioni non le nomina.
    if (item["hideSetpoint"].is<bool>() && board->kind == "thermostat") {
      Board fixed;
      fixed.kind = board->kind;
      fixed.onboard = board->onboard;
      parseFixed(item, fixed);
      changed |= assign(board->fixedMode, fixed.fixedMode);
      changed |= assign(board->hideSetpoint, fixed.hideSetpoint);
      changed |= assign(board->fixedSetpoint, fixed.fixedSetpoint);
    }
    JsonArrayConst channels = item["channels"].as<JsonArrayConst>();
    if (channels.isNull()) continue;
    // Canali che qui mancano: si aggiungono, mai il contrario.
    for (const Channel &channel : incoming.channels) {
      const bool missing = channel.channel < board->channelStart || channel.channel > board->channelEnd;
      if (missing) board->channels.push_back(channel);
      changed |= missing;
    }
    std::sort(board->channels.begin(), board->channels.end(),
              [](const Channel &a, const Channel &b) { return a.channel < b.channel; });
    board->channelStart = min(board->channelStart, incoming.channelStart);
    board->channelEnd = max(board->channelEnd, incoming.channelEnd);
    for (JsonVariantConst channelRaw : channels) {
      JsonObjectConst entry = channelRaw.as<JsonObjectConst>();
      const int number = toInt(entry["channel"], 0);
      if (number < 1 || number > maxChannelsForKind(board->kind)) continue;
      Channel *target = nullptr;
      for (Channel &channel : board->channels) {
        if (channel.channel == number) target = &channel;
      }
      if (target != nullptr) changed |= applyChannel(entry, board->kind, *target);
    }
  }
  return changed;
}

}  // namespace

bool removeBoard(const String &id) {
  for (auto board = g_config.boards.begin(); board != g_config.boards.end(); ++board) {
    if (board->id != id) continue;
    // Dalla rete Zigbee, o dalla configurazione dei rele' a bordo: non da qui.
    if (board->zigbee.length() || board->onboard.length()) return false;
    g_config.boards.erase(board);
    g_config.revision++;
    return true;
  }
  return false;
}

std::vector<String> dropBoardLinks(const String &boardId) {
  const auto mine = [&boardId](const String &channelId) {
    for (uint8_t channel = 1; channelId.length() && channel <= 8; channel++) {
      if (entityId(boardId, channel) == channelId) return true;
    }
    return false;
  };
  std::vector<String> &shown = g_config.display.pages;
  const size_t before = shown.size();
  shown.erase(std::remove_if(shown.begin(), shown.end(), mine), shown.end());
  if (shown.empty() && before > 0) g_config.display.showPages = false;
  std::vector<String> touched;
  for (Sequence &sequence : g_config.sequences) {
    bool changed = false;
    bool acts = false;
    std::vector<SequenceStep> steps;
    for (const SequenceStep &step : sequence.steps) {
      if (!mine(step.channelId)) {
        acts |= step.channelId.length() > 0;
        steps.push_back(step);
        continue;
      }
      changed = true;
      if (step.delaySec == 0) continue;
      SequenceStep wait;
      wait.delaySec = step.delaySec;
      steps.push_back(wait);
    }
    if (!changed) continue;
    if (!acts) steps.clear();
    sequence.steps = steps;
    touched.push_back(sequence.id);
  }
  return touched;
}

bool applyCloudSettings(JsonObjectConst input) {
  if (input.isNull()) return false;

  // Guardia di revisione: i messaggi retained possono essere piu' vecchi di quanto
  // gia' applicato (o di una modifica fatta a mano sul dispositivo).
  const uint32_t revision = static_cast<uint32_t>(input["revision"] | 0);
  if (revision != 0 && revision <= g_config.cloud.settingsRevision) return false;

  JsonArrayConst channels = input["channels"].as<JsonArrayConst>();
  JsonArrayConst boardEntries = input["boards"].as<JsonArrayConst>();
  if (channels.isNull() && boardEntries.isNull()) return false;

  bool changed = !boardEntries.isNull() && applyCloudBoards(boardEntries);

  // Batteria di riserva e avviso di corrente mancante: si impostano qui o dal portale.
  if (input["power"].is<JsonObjectConst>()) {
    JsonObjectConst power = input["power"];
    changed |= assign(g_config.power.battery, toBool(power["battery"], g_config.power.battery));
    changed |= assign(g_config.power.notify, toBool(power["notify"], g_config.power.notify));
  }

  for (JsonVariantConst item : channels) {
    if (!item.is<JsonObjectConst>()) continue;
    JsonObjectConst entry = item.as<JsonObjectConst>();
    String id = toText(entry["id"], "");
    if (!id.length()) {
      const String boardId = toText(entry["boardId"], "");
      const uint8_t channel = static_cast<uint8_t>(constrain(toInt(entry["channel"], 0), 0, 8));
      if (!boardId.length() || channel == 0) continue;
      id = entityId(boardId, channel);
    }
    Board *board = nullptr;
    Channel *channel = findChannel(id, &board);
    if (channel == nullptr || board == nullptr) continue;

    if (applyChannel(entry, board->kind, *channel)) changed = true;
  }

  // Ingressi: il portale può impostare notifica e testo personalizzato.
  JsonArrayConst inputEntries = input["inputs"].as<JsonArrayConst>();
  if (!inputEntries.isNull()) {
    for (JsonVariantConst item : inputEntries) {
      if (!item.is<JsonObjectConst>()) continue;
      JsonObjectConst entry = item.as<JsonObjectConst>();
      const int index = toInt(entry["index"], -1);
      if (index < 0 || static_cast<size_t>(index) >= g_config.inputs.size()) continue;
      InputCfg &target = g_config.inputs[index];
      if (entry["favorite"].is<bool>()) {
        const bool favorite = entry["favorite"].as<bool>();
        if (target.favorite != favorite) {
          target.favorite = favorite;
          changed = true;
        }
      }
      if (entry["notifyOnChange"].is<bool>()) {
        const bool notify = entry["notifyOnChange"].as<bool>();
        if (target.notifyOnChange != notify) {
          target.notifyOnChange = notify;
          changed = true;
        }
      }
      if (entry["notifyText"].is<const char *>()) {
        const String text = toText(entry["notifyText"], "");
        if (target.notifyText != text) {
          target.notifyText = text;
          changed = true;
        }
      }
      if (entry["room"].is<const char *>()) {
        const String room = cleanText(toText(entry["room"], ""), "Senza stanza");
        if (target.room != room) {
          target.room = room;
          changed = true;
        }
      }
    }
  }

  // Polling automatico delle schede: si imposta indifferentemente da qui
  // (Sistema -> Bus) o dal portale, e il valore resta uno solo.
  if (input["pollIntervalSec"].is<int>() || input["pollIntervalSec"].is<unsigned int>()) {
    const uint16_t interval =
        static_cast<uint16_t>(constrain(toInt(input["pollIntervalSec"], g_config.bus.pollIntervalSec), 0, 3600));
    if (g_config.bus.pollIntervalSec != interval) {
      g_config.bus.pollIntervalSec = interval;
      changed = true;
    }
  }

  // Colori stanze assegnati dal portale.
  JsonObjectConst colors = input["roomColors"].as<JsonObjectConst>();
  if (!colors.isNull()) {
    for (JsonPairConst pair : colors) {
      const String room = String(pair.key().c_str());
      const String color = toText(pair.value(), "");
      if (!room.length()) continue;
      auto found = g_config.roomColors.find(room);
      const bool present = found != g_config.roomColors.end();
      if (!color.length()) {
        if (present) {  // colore rimosso: torna al fallback derivato dal nome
          g_config.roomColors.erase(found);
          changed = true;
        }
        continue;
      }
      if (!present || found->second != color) {
        g_config.roomColors[room] = color;
        changed = true;
      }
    }
  }

  // Sequenze create/modificate dal portale: sostituiscono l'elenco locale.
  // Il portale invia sempre la lista completa (l'ha importata da qui poco prima).
  JsonArrayConst sequenceEntries = input["sequences"].as<JsonArrayConst>();
  if (!sequenceEntries.isNull()) {
    std::vector<Sequence> parsed;
    parseSequences(sequenceEntries, parsed);
    JsonDocument before;
    JsonDocument after;
    JsonArray beforeArr = before.to<JsonArray>();
    JsonArray afterArr = after.to<JsonArray>();
    for (const Sequence &item : g_config.sequences) sequenceToJson(item, beforeArr.add<JsonObject>());
    for (const Sequence &item : parsed) sequenceToJson(item, afterArr.add<JsonObject>());
    String beforeText;
    String afterText;
    serializeJson(before, beforeText);
    serializeJson(after, afterText);
    if (beforeText != afterText) {
      g_config.sequences = parsed;
      changed = true;
    }
  }

  if (revision != 0 && revision != g_config.cloud.settingsRevision) {
    g_config.cloud.settingsRevision = revision;
    changed = true;
  }
  if (changed) g_config.revision++;
  return changed;
}

bool applyJson(JsonObjectConst input, String &error) {
  if (input.isNull()) {
    error = F("payload non valido");
    return false;
  }

  Config next = g_config;

  if (input["device"].is<JsonObjectConst>()) {
    JsonObjectConst device = input["device"];
    // `device.id` è l'UUID del dispositivo: si genera al primo avvio e non si tocca.
    next.device.name = toText(device["name"], next.device.name);
  }

  if (input["auth"].is<JsonObjectConst>()) {
    JsonObjectConst auth = input["auth"];
    next.auth.enabled = toBool(auth["enabled"], next.auth.enabled);
    next.auth.username = toText(auth["username"], next.auth.username);
    const String password = toText(auth["password"], "");
    if (password.length() && password != "********") next.auth.password = password;
    const String systemPassword = toText(auth["systemPassword"], "");
    if (systemPassword.length() && systemPassword != "********") {
      next.auth.systemPassword = systemPassword;
    }
  }

  if (input["bus"].is<JsonObjectConst>()) {
    JsonObjectConst bus = input["bus"];
    next.bus.tx = constrain(toInt(bus["tx"], next.bus.tx), -1, 48);
    next.bus.rx = constrain(toInt(bus["rx"], next.bus.rx), -1, 48);
    next.bus.de = constrain(toInt(bus["de"], next.bus.de), -1, 48);
    next.bus.baud = constrain(toInt(bus["baud"], next.bus.baud), 1200, 115200);
    next.bus.timeoutMs = constrain(toInt(bus["timeoutMs"], next.bus.timeoutMs), 100, 8000);
    next.bus.retries = constrain(toInt(bus["retries"], next.bus.retries), 0, 5);
    next.bus.pollIntervalSec = constrain(toInt(bus["pollIntervalSec"], next.bus.pollIntervalSec), 0,
                                         3600);
  }

  if (input["network"].is<JsonObjectConst>()) {
    JsonObjectConst network = input["network"];
    next.network.hostname = slugify(toText(network["hostname"], next.network.hostname), "cerebro");
    next.network.wifiSsid = toText(network["wifiSsid"], next.network.wifiSsid);
    const String wifiPassword = toText(network["wifiPassword"], "");
    if (wifiPassword.length() && wifiPassword != "********") {
      next.network.wifiPassword = wifiPassword;
    }
    if (network["wifiSsid"].is<const char *>() && !toText(network["wifiSsid"], "").length()) {
      next.network.wifiSsid = "";
      next.network.wifiPassword = "";
    }
    next.network.apSsid = toText(network["apSsid"], next.network.apSsid);
    const String apPassword = toText(network["apPassword"], "");
    if (apPassword.length() && apPassword != "********") next.network.apPassword = apPassword;
    next.network.apFallback = toBool(network["apFallback"], next.network.apFallback);
    next.network.ethEnabled = toBool(network["ethEnabled"], next.network.ethEnabled);
    next.network.dhcp = toBool(network["dhcp"], next.network.dhcp);
    next.network.ip = toText(network["ip"], next.network.ip);
    next.network.gateway = toText(network["gateway"], next.network.gateway);
    next.network.subnet = toText(network["subnet"], next.network.subnet);
    next.network.dns1 = toText(network["dns1"], next.network.dns1);
    next.network.dns2 = toText(network["dns2"], next.network.dns2);
  }

  if (input["ntp"].is<JsonObjectConst>()) {
    JsonObjectConst ntp = input["ntp"];
    next.ntp.enabled = toBool(ntp["enabled"], next.ntp.enabled);
    next.ntp.server = toText(ntp["server"], next.ntp.server);
    next.ntp.tz = toText(ntp["tz"], next.ntp.tz);
  }

  if (input["update"].is<JsonObjectConst>()) {
    JsonObjectConst update = input["update"];
    next.update.enabled = toBool(update["enabled"], next.update.enabled);
    next.update.server = toText(update["server"], next.update.server);
    next.update.checkIntervalHours =
        constrain(toInt(update["checkIntervalHours"], next.update.checkIntervalHours), 0, 720);
  }

  if (input["rtc"].is<JsonObjectConst>()) {
    JsonObjectConst rtc = input["rtc"];
    next.rtc.enabled = toBool(rtc["enabled"], next.rtc.enabled);
    next.rtc.sda = constrain(toInt(rtc["sda"], next.rtc.sda), -1, 48);
    next.rtc.scl = constrain(toInt(rtc["scl"], next.rtc.scl), -1, 48);
    next.rtc.address = constrain(toInt(rtc["address"], next.rtc.address), 8, 119);
  }

  if (input["mqtt"].is<JsonObjectConst>()) {
    JsonObjectConst mqtt = input["mqtt"];
    next.mqtt.enabled = toBool(mqtt["enabled"], next.mqtt.enabled);
    next.mqtt.host = toText(mqtt["host"], next.mqtt.host);
    next.mqtt.port = constrain(toInt(mqtt["port"], next.mqtt.port), 1, 65535);
    next.mqtt.username = toText(mqtt["username"], next.mqtt.username);
    const String password = toText(mqtt["password"], "");
    if (password.length() && password != "********") next.mqtt.password = password;
    if (mqtt["password"].is<const char *>() && !toText(mqtt["password"], "").length()) {
      next.mqtt.password = "";
    }
    next.mqtt.clientId = toText(mqtt["clientId"], next.mqtt.clientId);
    next.mqtt.baseTopic = cleanText(toText(mqtt["baseTopic"], next.mqtt.baseTopic), "cerebro");
    next.mqtt.discovery = toBool(mqtt["discovery"], next.mqtt.discovery);
    next.mqtt.discoveryPrefix =
        cleanText(toText(mqtt["discoveryPrefix"], next.mqtt.discoveryPrefix), "homeassistant");
    next.mqtt.retain = toBool(mqtt["retain"], next.mqtt.retain);
    next.mqtt.qos = constrain(toInt(mqtt["qos"], next.mqtt.qos), 0, 1);
    next.mqtt.stateIntervalSec =
        constrain(toInt(mqtt["stateIntervalSec"], next.mqtt.stateIntervalSec), 5, 3600);
  }

  if (input["cloud"].is<JsonObjectConst>()) {
    JsonObjectConst cloud = input["cloud"];
    next.cloud.enabled = toBool(cloud["enabled"], next.cloud.enabled);
    if (cloud["host"].is<const char *>()) {
      parsePortalAddress(toText(cloud["host"], ""), next.cloud.host, next.cloud.port);
    }
    next.cloud.port = constrain(toInt(cloud["port"], next.cloud.port), 1, 65535);
    // Identita' assegnata dal portale: si ripristina solo da un backup completo.
    if (cloud["instanceId"].is<const char *>()) next.cloud.instanceId = toText(cloud["instanceId"], "");
    next.cloud.instanceName = toText(cloud["instanceName"], next.cloud.instanceName);
    const String key = toText(cloud["key"], "");
    if (key.length() && key != "********") next.cloud.key = key;
    next.cloud.settingsRevision =
        static_cast<uint32_t>(cloud["settingsRevision"] | next.cloud.settingsRevision);
    // Trasporto: rete propria oppure modulo USR DR154 sulla seriale.
    // ("mqtt" e' il nome che aveva la rete propria nelle versioni precedenti.)
    const String transport = toText(cloud["transport"], next.cloud.transport == CloudTransport::Usr ? "usr" : "tcp");
    next.cloud.transport = (transport == "usr") ? CloudTransport::Usr : CloudTransport::Tcp;
    if (cloud["usr"].is<JsonObjectConst>()) {
      JsonObjectConst usr = cloud["usr"].as<JsonObjectConst>();
      next.cloud.usr.tx = static_cast<int8_t>(constrain(toInt(usr["tx"], next.cloud.usr.tx), -1, 48));
      next.cloud.usr.rx = static_cast<int8_t>(constrain(toInt(usr["rx"], next.cloud.usr.rx), -1, 48));
      next.cloud.usr.de = static_cast<int8_t>(constrain(toInt(usr["de"], next.cloud.usr.de), -1, 48));
      next.cloud.usr.baud =
          static_cast<uint32_t>(constrain(toInt(usr["baud"], next.cloud.usr.baud), 1200, 921600));
    }
  }

  if (input["email"].is<JsonObjectConst>()) {
    JsonObjectConst email = input["email"].as<JsonObjectConst>();
    next.email.enabled = toBool(email["enabled"], next.email.enabled);
    next.email.host = toText(email["host"], next.email.host);
    next.email.port = constrain(toInt(email["port"], next.email.port), 1, 65535);
    // Il dispositivo sa fare SSL/TLS diretto (di solito porta 465) oppure niente
    // cifratura: STARTTLS richiederebbe di promuovere una connessione gia' aperta,
    // cosa che la libreria TLS dell'ESP32 non permette.
    const String security = toText(email["security"], next.email.security);
    next.email.security = (security == "none") ? security : "ssl";
    next.email.username = toText(email["username"], next.email.username);
    // Password vuota = si tiene quella salvata (l'interfaccia non la rilegge mai).
    if (email["password"].is<const char *>()) {
      const String password = toText(email["password"], "");
      if (password.length()) next.email.password = password;
    }
    next.email.from = toText(email["from"], next.email.from);
    next.email.fromName = toText(email["fromName"], next.email.fromName);
    next.email.recipients = toText(email["recipients"], next.email.recipients);
  }

  if (input["ui"].is<JsonObjectConst>()) {
    const String theme = toText(input["ui"]["theme"], next.ui.theme);
    next.ui.theme = (theme == "light" || theme == "dark") ? theme : String("auto");
  }

  if (input["power"].is<JsonObjectConst>()) {
    JsonObjectConst power = input["power"];
    next.power.battery = toBool(power["battery"], next.power.battery);
    next.power.notify = toBool(power["notify"], next.power.notify);
  }

  if (input["display"].is<JsonObjectConst>()) {
    JsonObjectConst display = input["display"];
    // Fino alla 0.9.5 c'erano solo i termostati, con altri nomi.
    next.display.showPages = toBool(display["showPages"], toBool(display["showThermostat"], next.display.showPages));
    std::vector<String> &shown = next.display.pages;
    const auto show = [&shown](const String &id) {
      if (id.length() && shown.size() < 16 && std::find(shown.begin(), shown.end(), id) == shown.end()) shown.push_back(id);
    };
    const char *list = display["pages"].is<JsonArrayConst>() ? "pages" : "thermostats";
    if (display[list].is<JsonArrayConst>()) {
      shown.clear();
      for (JsonVariantConst id : display[list].as<JsonArrayConst>()) show(toText(id, ""));
    } else if (display["thermostat"].is<const char *>()) {  // fino alla 0.9.2 era uno solo
      shown.clear();
      show(toText(display["thermostat"], ""));
    }
  }

  if (input["onboard"].is<JsonObjectConst>()) {
    JsonObjectConst onboard = input["onboard"];
    next.onboard.relays[0] = relayMode(toText(onboard["relay1"], next.onboard.relays[0]));
    next.onboard.relays[1] = relayMode(toText(onboard["relay2"], next.onboard.relays[1]));
    const char *const rememberKeys[RELAY_COUNT] = {"relay1Remember", "relay2Remember"};
    for (size_t i = 0; i < RELAY_COUNT; i++) {
      int8_t &remember = next.onboard.remember[i];
      if (next.onboard.relays[i] == "off") remember = -1;
      else if (!onboard[rememberKeys[i]].isNull()) remember = toBool(onboard[rememberKeys[i]], remember == 1) ? 1 : 0;
      // Fino alla 0.9.7 non si sceglieva: i termostati riprendevano, gli on/off restavano spenti.
      else if (remember < 0) remember = next.onboard.relays[i] == "thermostat" ? 1 : 0;
    }
    next.onboard.probe = toBool(onboard["probe"], next.onboard.probe);
    next.onboard.probeOffset = constrain(toFloat(onboard["probeOffset"], next.onboard.probeOffset), -10.0f, 10.0f);
    next.onboard.differential = constrain(toFloat(onboard["differential"], next.onboard.differential), 0.1f, 3.0f);
  }

  if (input["roomColors"].is<JsonObjectConst>()) {
    next.roomColors.clear();
    for (JsonPairConst pair : input["roomColors"].as<JsonObjectConst>()) {
      const String color = toText(pair.value(), "");
      if (color.startsWith("#") && (color.length() == 7 || color.length() == 4)) {
        next.roomColors[String(pair.key().c_str())] = color;
      }
    }
  }

  if (input["boards"].is<JsonArrayConst>()) {
    parseBoards(input["boards"].as<JsonArrayConst>(), next.boards);
  }
  syncOnboard(next);

  if (input["sequences"].is<JsonArrayConst>()) {
    parseSequences(input["sequences"].as<JsonArrayConst>(), next.sequences);
  }

  parseInputs(input["inputs"].as<JsonArrayConst>(), next.inputs);
  applyFixedPins(next);

  next.revision = g_config.revision + 1;
  g_config = next;
  return true;
}

void toJson(JsonObject out, bool includeSecrets) {
  const Config &current = g_config;
  out["revision"] = current.revision;

  JsonObject device = out["device"].to<JsonObject>();
  device["id"] = current.device.id;
  device["name"] = current.device.name;

  JsonObject auth = out["auth"].to<JsonObject>();
  auth["enabled"] = current.auth.enabled;
  auth["username"] = current.auth.username;
  auth["password"] = includeSecrets ? current.auth.password : String("********");
  auth["systemPassword"] = includeSecrets ? current.auth.systemPassword : String("********");

  JsonObject bus = out["bus"].to<JsonObject>();
  bus["tx"] = current.bus.tx;
  bus["rx"] = current.bus.rx;
  bus["de"] = current.bus.de;
  bus["baud"] = current.bus.baud;
  bus["timeoutMs"] = current.bus.timeoutMs;
  bus["retries"] = current.bus.retries;
  bus["pollIntervalSec"] = current.bus.pollIntervalSec;

  JsonObject network = out["network"].to<JsonObject>();
  network["hostname"] = current.network.hostname;
  network["wifiSsid"] = current.network.wifiSsid;
  network["wifiPassword"] =
      includeSecrets ? current.network.wifiPassword
                     : String(current.network.wifiPassword.length() ? "********" : "");
  network["apSsid"] = current.network.apSsid;
  network["apPassword"] = includeSecrets ? current.network.apPassword : String("********");
  network["apFallback"] = current.network.apFallback;
  network["ethEnabled"] = current.network.ethEnabled;
  network["dhcp"] = current.network.dhcp;
  network["ip"] = current.network.ip;
  network["gateway"] = current.network.gateway;
  network["subnet"] = current.network.subnet;
  network["dns1"] = current.network.dns1;
  network["dns2"] = current.network.dns2;

  JsonObject ntp = out["ntp"].to<JsonObject>();
  ntp["enabled"] = current.ntp.enabled;
  ntp["server"] = current.ntp.server;
  ntp["tz"] = current.ntp.tz;

  JsonObject update = out["update"].to<JsonObject>();
  update["enabled"] = current.update.enabled;
  update["server"] = current.update.server;
  update["checkIntervalHours"] = current.update.checkIntervalHours;

  JsonObject rtc = out["rtc"].to<JsonObject>();
  rtc["enabled"] = current.rtc.enabled;
  rtc["sda"] = current.rtc.sda;
  rtc["scl"] = current.rtc.scl;
  rtc["address"] = current.rtc.address;

  JsonArray inputs = out["inputs"].to<JsonArray>();
  for (size_t i = 0; i < current.inputs.size(); i++) {
    const InputCfg &item = current.inputs[i];
    JsonObject entry = inputs.add<JsonObject>();
    entry["index"] = static_cast<uint32_t>(i);
    entry["enabled"] = item.enabled;
    entry["gpio"] = item.gpio;
    entry["pullup"] = item.pullup;
    entry["activeLow"] = item.activeLow;
    entry["debounceMs"] = item.debounceMs;
    entry["name"] = item.name;
    entry["room"] = item.room;
    entry["favorite"] = item.favorite;
    entry["notifyOnChange"] = item.notifyOnChange;
    entry["notifyText"] = item.notifyText;
    entry["sequenceId"] = item.sequenceId;
  }

  JsonObject mqtt = out["mqtt"].to<JsonObject>();
  mqtt["enabled"] = current.mqtt.enabled;
  mqtt["host"] = current.mqtt.host;
  mqtt["port"] = current.mqtt.port;
  mqtt["username"] = current.mqtt.username;
  mqtt["password"] =
      includeSecrets ? current.mqtt.password : String(current.mqtt.password.length() ? "********" : "");
  mqtt["clientId"] = current.mqtt.clientId;
  mqtt["baseTopic"] = current.mqtt.baseTopic;
  mqtt["discovery"] = current.mqtt.discovery;
  mqtt["discoveryPrefix"] = current.mqtt.discoveryPrefix;
  mqtt["retain"] = current.mqtt.retain;
  mqtt["qos"] = current.mqtt.qos;
  mqtt["stateIntervalSec"] = current.mqtt.stateIntervalSec;

  JsonObject cloud = out["cloud"].to<JsonObject>();
  cloud["enabled"] = current.cloud.enabled;
  cloud["transport"] = current.cloud.transport == CloudTransport::Usr ? "usr" : "tcp";
  cloud["host"] = current.cloud.host;
  cloud["port"] = current.cloud.port;
  cloud["instanceId"] = current.cloud.instanceId;
  cloud["instanceName"] = current.cloud.instanceName;
  cloud["key"] = includeSecrets ? current.cloud.key : String(current.cloud.key.length() ? "********" : "");
  cloud["code"] = deviceCode();
  cloud["settingsRevision"] = current.cloud.settingsRevision;
  JsonObject usr = cloud["usr"].to<JsonObject>();
  usr["tx"] = current.cloud.usr.tx;
  usr["rx"] = current.cloud.usr.rx;
  usr["de"] = current.cloud.usr.de;
  usr["baud"] = current.cloud.usr.baud;

  JsonObject email = out["email"].to<JsonObject>();
  email["enabled"] = current.email.enabled;
  email["host"] = current.email.host;
  email["port"] = current.email.port;
  email["security"] = current.email.security;
  email["username"] = current.email.username;
  email["password"] = includeSecrets ? current.email.password
                                     : String(current.email.password.length() ? "********" : "");
  email["from"] = current.email.from;
  email["fromName"] = current.email.fromName;
  email["recipients"] = current.email.recipients;

  out["ui"]["theme"] = current.ui.theme;

  JsonObject power = out["power"].to<JsonObject>();
  power["battery"] = current.power.battery;
  power["notify"] = current.power.notify;

  JsonObject display = out["display"].to<JsonObject>();
  display["showPages"] = current.display.showPages;
  JsonArray shown = display["pages"].to<JsonArray>();
  for (const String &id : current.display.pages) shown.add(id);

  JsonObject onboard = out["onboard"].to<JsonObject>();
  onboard["relay1"] = current.onboard.relays[0];
  onboard["relay2"] = current.onboard.relays[1];
  if (current.onboard.remember[0] >= 0) onboard["relay1Remember"] = current.onboard.remember[0] == 1;
  if (current.onboard.remember[1] >= 0) onboard["relay2Remember"] = current.onboard.remember[1] == 1;
  onboard["probe"] = current.onboard.probe;
  onboard["probeOffset"] = roundf(current.onboard.probeOffset * 10.0f) / 10.0f;
  onboard["differential"] = roundf(current.onboard.differential * 10.0f) / 10.0f;

  JsonObject roomColors = out["roomColors"].to<JsonObject>();
  for (const auto &pair : current.roomColors) roomColors[pair.first] = pair.second;

  JsonArray palette = out["roomPalette"].to<JsonArray>();
  for (size_t i = 0; i < ROOM_PALETTE_SIZE; i++) palette.add(ROOM_PALETTE[i]);

  JsonArray boards = out["boards"].to<JsonArray>();
  for (const Board &board : current.boards) {
    JsonObject item = boards.add<JsonObject>();
    item["id"] = board.id;
    item["name"] = board.name;
    item["kind"] = board.kind;
    item["address"] = board.address;
    item["channelStart"] = board.channelStart;
    item["channelEnd"] = board.channelEnd;
    if (board.zigbee.length()) item["zigbee"] = board.zigbee;
    if (board.onboard.length()) item["onboard"] = board.onboard;
    fixedToJson(board, item);
    JsonArray channels = item["channels"].to<JsonArray>();
    for (const Channel &channel : board.channels) {
      JsonObject entry = channels.add<JsonObject>();
      entry["channel"] = channel.channel;
      entry["name"] = channel.name;
      entry["room"] = channel.room;
      entry["favorite"] = channel.favorite;
      entry["notifyOnChange"] = channel.notifyOnChange;
      profileToJson(channel.profile, board.kind, entry["profile"].to<JsonObject>());
    }
  }

  JsonArray sequences = out["sequences"].to<JsonArray>();
  for (const Sequence &sequence : current.sequences) {
    sequenceToJson(sequence, sequences.add<JsonObject>());
  }
}

bool save() {
  if (!g_fsMounted) {
    log_e("Filesystem non montato: configurazione non salvata");
    return false;
  }
  File file = LittleFS.open(CONFIG_PATH, "w");
  if (!file) {
    log_e("Impossibile aprire %s in scrittura", CONFIG_PATH);
    return false;
  }
  JsonDocument doc(&SpiRamAllocator::instance());
  JsonObject root = doc.to<JsonObject>();
  toJson(root, true);
  const size_t written = serializeJson(doc, file);
  file.close();
  log_i("Configurazione salvata (%u byte)", static_cast<unsigned>(written));
  return written > 0;
}

bool keepBackup() {
  if (!g_fsMounted) return false;
  File from = LittleFS.open(CONFIG_PATH, "r");
  File to = LittleFS.open(BACKUP_PATH, "w");
  bool ok = from && to;
  uint8_t buffer[256];
  while (ok) {
    const size_t got = from.readBytes(reinterpret_cast<char *>(buffer), sizeof(buffer));
    if (got == 0) break;
    ok = to.write(buffer, got) == got;
  }
  if (from) from.close();
  if (to) to.close();
  g_backup = ok;
  if (!ok) LittleFS.remove(BACKUP_PATH);
  if (g_restored) LittleFS.remove(RESTORED_PATH);
  g_restored = false;
  return ok;
}

bool hasBackup() { return g_backup; }

void dropBackup() {
  if (!g_backup) return;
  LittleFS.remove(BACKUP_PATH);
  g_backup = false;
}

bool restoreBackup() {
  if (!g_backup) return false;
  g_backup = false;
  if (!LittleFS.rename(BACKUP_PATH, CONFIG_PATH)) return false;
  // Dopo il riavvio lo si deve ancora sapere, per dirlo a chi aveva fatto la modifica.
  File mark = LittleFS.open(RESTORED_PATH, "w");
  if (mark) {
    mark.write('1');
    mark.close();
  }
  g_restored = true;
  return true;
}

bool backupRestored() { return g_restored; }

bool begin() {
  // La partizione dati si chiama "littlefs" nella nostra tabella, ma LittleFS.begin()
  // cerca di default l'etichetta "spiffs": senza il nome esplicito il mount fallisce
  // e ogni salvataggio viene perso al riavvio.
  g_fsMounted = LittleFS.begin(true, "/littlefs", 10, "littlefs");
  if (!g_fsMounted) {
    // Firmware installati con tabelle partizioni diverse (o precedenti) usano "spiffs".
    g_fsMounted = LittleFS.begin(true, "/littlefs", 10, "spiffs");
  }
  if (!g_fsMounted) {
    log_e("LittleFS non montato: la configurazione non verrà salvata");
    applyDefaults(g_config, false);
    return false;
  }

  g_backup = LittleFS.exists(BACKUP_PATH);
  g_restored = LittleFS.exists(RESTORED_PATH);
  applyDefaults(g_config, false);

  if (!LittleFS.exists(CONFIG_PATH)) {
    log_w("Nessuna configurazione salvata: uso i default");
    save();
    return true;
  }

  File file = LittleFS.open(CONFIG_PATH, "r");
  if (!file) {
    log_e("Impossibile leggere %s", CONFIG_PATH);
    return false;
  }
  JsonDocument doc(&SpiRamAllocator::instance());
  const DeserializationError error = deserializeJson(doc, file);
  file.close();
  if (error) {
    log_e("Configurazione non valida (%s): uso i default", error.c_str());
    return false;
  }

  String message;
  if (!applyJson(doc.as<JsonObjectConst>(), message)) {
    log_e("Configurazione rifiutata: %s", message.c_str());
    return false;
  }
  // applyJson() ignora l'UUID, perche' da fuori non si puo' cambiare: quello salvato si
  // riprende qui, altrimenti a ogni avvio il dispositivo avrebbe un'identita' nuova.
  const String savedId = toText(doc["device"]["id"], "");
  if (savedId.length()) g_config.device.id = savedId;

  // Il progetto si chiamava Sheltr: i nomi di fabbrica mai personalizzati seguono quello
  // nuovo, come ha gia' fatto il portale. Hostname, hotspot e password restano quelli
  // salvati: cambiarli renderebbe irraggiungibile un gateway gia' installato.
  for (String *name : {&g_config.device.name, &g_config.email.fromName}) {
    if (*name == "Sheltr ESP") *name = SHELTR_PRODUCT_NAME;
  }
  g_config.revision = 1;
  log_i("Configurazione caricata: %u schede", static_cast<unsigned>(g_config.boards.size()));
  return true;
}

}  // namespace cfg
