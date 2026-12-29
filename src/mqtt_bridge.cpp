#include "mqtt_bridge.h"

#include <PubSubClient.h>
#include <WiFi.h>

#include <array>
#include <map>

#include "cloud_orders.h"
#include "devices.h"
#include "inputs.h"
#include "json_utils.h"
#include "net_manager.h"
#include "onboard.h"
#include "power.h"
#include "protocol.h"
#include "remote_admin.h"
#include "sequences.h"
#include "settings.h"
#include "cloud_link.h"
#include "updater.h"
#include "zigbee_link.h"

namespace mqtt {

namespace {

WiFiClient g_localSocket;
PubSubClient g_local(g_localSocket);

uint32_t g_nextLocalAttempt = 0;
// Presentazione al portale: per quale connessione l'abbiamo gia' fatta, e quando
// ripeterla se il portale non risponde.
uint32_t g_helloSession = 0;
uint32_t g_nextHello = 0;
uint32_t g_helloIntervalMs = 0;
uint32_t g_nextPing = 0;
// Il portale ci ha riconosciuti come gateway di una casa (in questa connessione).
bool g_paired = false;
// In attesa di essere aggiunti a una casa dal portale.
bool g_pending = false;
uint32_t g_nextStatePublish = 0;
uint32_t g_publishedRevision = 0;
// Stato pubblicato verso il portale: revisione già inviata, prossimo heartbeat e
// pausa minima fra due invii dovuti a cambi di stato ravvicinati.
uint32_t g_cloudPublishedRevision = 0;
// Ogni quanto si rimanda comunque lo stato delle schede: il portale considera fuori linea
// un gateway muto da una decina di minuti.
constexpr uint32_t CLOUD_HEARTBEAT_MS = 300000;
uint32_t g_nextCloudHeartbeat = 0;
uint32_t g_nextCloudStatePublish = 0;
// Ultimo stato mandato al portale per ogni indirizzo: se non cambia non si rimanda.
std::map<uint8_t, orders::Frame> g_cloudSent;
bool g_discoveryPublished = false;
bool g_cloudConfigPublished = false;
bool g_cloudConfigPartial = false;  // mandata prima che il coordinatore elencasse i termostati
uint32_t g_cloudConfigDue = 0;      // da rimandare a quest'ora: i dispositivi si presentano uno alla volta
uint32_t g_localFailures = 0;
String g_localError;
String g_cloudError;
// Ricerca dei moduli chiesta dal portale: un indirizzo a ogni giro, 0 = nessuna in corso.
uint8_t g_scanNext = 0;
uint8_t g_scanLast = 0;

String boardSlug(const cfg::Board &board) { return cfg::slugify(board.id, "board"); }

String topicPrefix(const cfg::Board &board) {
  return cfg::config().mqtt.baseTopic + "/" + boardSlug(board);
}

String availabilityTopic(const cfg::Board &board) { return topicPrefix(board) + "/availability"; }

String bridgeStatusTopic() { return cfg::config().mqtt.baseTopic + "/bridge/status"; }

// Il portale si raggiunge col gateway TCP, direttamente (rete propria) o attraverso
// il modulo USR DR154 sulla seriale: in entrambi i casi si ragiona per sotto-topic
// (cmd, pub, config, settings, action, bridge/status) incapsulati da link_codec.
// Si parla col portale solo dopo che ci ha riconosciuti come gateway di una casa.
bool cloudReady() { return g_paired && cloudlink::open(); }

// Trame per il portale, a gruppi che stanno in un messaggio di una riga sola.
void publishFramesToCloud(const std::vector<orders::Frame> &frames) {
  if (!cloudReady()) return;
  constexpr size_t GROUP = 4;
  String payload;
  for (size_t i = 0; i < frames.size(); i++) {
    const orders::Frame &frame = frames[i];
    if (frame[2] == protocol::CMD_POLL) g_cloudSent[frame[1]] = frame;
    payload += protocol::formatPayload(frame.data());
    if (i + 1 < frames.size() && (i + 1) % GROUP != 0) continue;
    cloudlink::send("pub", payload);
    payload = "";
  }
}

void publishFrameToCloud(const uint8_t *raw) {
  orders::Frame frame;
  std::copy(raw, raw + frame.size(), frame.begin());
  publishFramesToCloud({frame});
}

void publishLocal(const String &topic, const String &payload, bool retain) {
  if (!g_local.connected()) return;
  if (!g_local.publish(topic.c_str(), reinterpret_cast<const uint8_t *>(payload.c_str()),
                       payload.length(), retain)) {
    log_w("Publish MQTT fallita: %s (%u byte)", topic.c_str(),
          static_cast<unsigned>(payload.length()));
  }
}

void deviceJson(const cfg::Board &board, JsonObject device) {
  JsonArray identifiers = device["identifiers"].to<JsonArray>();
  identifiers.add(String("sheltr_") + boardSlug(board));
  device["name"] = board.name;
  device["manufacturer"] = "Smart Domo Cerebro";
  device["model"] = String("board-") + board.kind;
  device["sw_version"] = SHELTR_FW_VERSION;
  // Il gateway è il dispositivo padre logico di tutte le schede.
  device["via_device"] = String("sheltr_") + cfg::slugify(cfg::config().device.id, "sheltr-esp");
}

void bridgeDeviceJson(JsonObject device) {
  JsonArray identifiers = device["identifiers"].to<JsonArray>();
  identifiers.add(String("sheltr_") + cfg::slugify(cfg::config().device.id, "sheltr-esp"));
  device["name"] = cfg::config().device.name;
  device["manufacturer"] = "Smart Domo Cerebro";
  device["model"] = SHELTR_BOARD_NAME;
  device["sw_version"] = SHELTR_FW_VERSION;
  device["configuration_url"] = String("http://") + cfg::config().network.hostname + ".local";
}

void publishDiscoveryPayload(const String &topic, JsonDocument &doc) {
  String payload;
  serializeJson(doc, payload);
  publishLocal(topic, payload, true);
}

void publishDiscovery() {
  const cfg::Config &current = cfg::config();
  if (!current.mqtt.discovery) return;
  const String prefix = current.mqtt.discoveryPrefix;
  uint16_t count = 0;

  for (const cfg::Board &board : current.boards) {
    const String slug = boardSlug(board);
    const String base = topicPrefix(board);
    const String availability = availabilityTopic(board);

    {
      JsonDocument doc(&SpiRamAllocator::instance());
      const String uniqueId = String("sheltr_") + slug + "_poll";
      doc["name"] = board.name + " Polling";
      doc["unique_id"] = uniqueId;
      doc["command_topic"] = base + "/poll/set";
      doc["payload_press"] = "POLL";
      doc["availability_topic"] = availability;
      deviceJson(board, doc["device"].to<JsonObject>());
      publishDiscoveryPayload(prefix + "/button/" + uniqueId + "/config", doc);
      count++;
    }

    for (const cfg::Channel &channel : board.channels) {
      const String uniqueId = String("sheltr_") + slug + "_ch" + channel.channel;
      const String channelBase = base + "/ch" + channel.channel;
      JsonDocument doc(&SpiRamAllocator::instance());
      doc["name"] = channel.name;
      doc["unique_id"] = uniqueId;
      doc["availability_topic"] = availability;
      String component;

      if (board.kind == "light") {
        component = "light";
        doc["command_topic"] = channelBase + "/set";
        doc["state_topic"] = channelBase + "/state";
        doc["payload_on"] = "ON";
        doc["payload_off"] = "OFF";
      } else if (board.kind == "dimmer") {
        component = "light";
        doc["command_topic"] = channelBase + "/set";
        doc["state_topic"] = channelBase + "/state";
        doc["brightness_command_topic"] = channelBase + "/brightness/set";
        doc["brightness_state_topic"] = channelBase + "/brightness/state";
        doc["brightness_scale"] = 255;
        doc["payload_on"] = "ON";
        doc["payload_off"] = "OFF";
      } else if (board.kind == "shutter") {
        component = "cover";
        doc["command_topic"] = channelBase + "/set";
        doc["state_topic"] = channelBase + "/state";
        doc["payload_open"] = "OPEN";
        doc["payload_close"] = "CLOSE";
        doc["payload_stop"] = "STOP";
        doc["state_open"] = "OPEN";
        doc["state_opening"] = "OPENING";
        doc["state_closed"] = "CLOSED";
        doc["state_closing"] = "CLOSING";
        doc["assumed_state"] = true;
        doc["optimistic"] = true;
      } else if (devices::isProbe(board)) {
        component = "sensor";
        doc["state_topic"] = channelBase + "/temperature/state";
        doc["device_class"] = "temperature";
        doc["state_class"] = "measurement";
        doc["unit_of_measurement"] = "°C";
      } else {
        component = "climate";
        doc["mode_command_topic"] = channelBase + "/mode/set";
        doc["mode_state_topic"] = channelBase + "/mode/state";
        doc["temperature_command_topic"] = channelBase + "/temperature/set";
        doc["temperature_state_topic"] = channelBase + "/setpoint/state";
        doc["current_temperature_topic"] = channelBase + "/temperature/state";
        doc["action_topic"] = channelBase + "/action/state";
        JsonArray modes = doc["modes"].to<JsonArray>();
        modes.add("off");
        if (board.fixedMode != "summer") modes.add("heat");
        if (board.fixedMode != "winter" && !zigbee::isHeatingOnly(board.zigbee)) modes.add("cool");
        doc["min_temp"] = 5;
        doc["max_temp"] = 30;
        doc["temp_step"] = 0.5;
        doc["temperature_unit"] = "C";
        doc["precision"] = 0.5;
      }

      JsonObject device = doc["device"].to<JsonObject>();
      deviceJson(board, device);
      doc["json_attributes_topic"] = channelBase + "/attributes";
      publishDiscoveryPayload(prefix + "/" + component + "/" + uniqueId + "/config", doc);
      if (board.onboard.length() || devices::isProbe(board)) {
        // Prima poteva essere un altro tipo (rele' passato a termostato): si toglie quello vecchio.
        for (const char *other : {"light", "climate", "sensor"}) {
          if (component != other) publishLocal(prefix + "/" + other + "/" + uniqueId + "/config", "", true);
        }
      }

      JsonDocument attributes(&SpiRamAllocator::instance());
      attributes["board_id"] = board.id;
      attributes["address"] = board.address;
      attributes["channel"] = channel.channel;
      attributes["room"] = channel.room;
      attributes["kind"] = board.kind;
      String attributesPayload;
      serializeJson(attributes, attributesPayload);
      publishLocal(channelBase + "/attributes", attributesPayload, true);
      count++;
    }
  }

  // Sequenze: un pulsante Home Assistant per ogni scena configurata.
  for (const cfg::Sequence &sequence : current.sequences) {
    JsonDocument doc(&SpiRamAllocator::instance());
    const String uniqueId = String("sheltr_seq_") + cfg::slugify(sequence.id, "seq");
    doc["name"] = sequence.name;
    doc["unique_id"] = uniqueId;
    doc["command_topic"] = current.mqtt.baseTopic + "/sequence/" + sequence.id + "/set";
    doc["payload_press"] = "RUN";
    doc["availability_topic"] = bridgeStatusTopic();
    doc["icon"] = "mdi:play-box-multiple";
    bridgeDeviceJson(doc["device"].to<JsonObject>());
    publishDiscoveryPayload(prefix + "/button/" + uniqueId + "/config", doc);
    count++;
  }

  // Pulsanti di servizio del gateway
  struct BridgeButton {
    const char *suffix;
    const char *name;
    const char *topic;
    const char *payload;
  };
  const BridgeButton buttons[] = {
      {"poll_all", "Polling tutte le schede", "/poll_all/set", "POLL"},
      {"restart", "Riavvia gateway", "/service/restart/set", "RESTART"},
  };
  for (const BridgeButton &button : buttons) {
    JsonDocument doc(&SpiRamAllocator::instance());
    const String uniqueId = String("sheltr_") + cfg::slugify(current.device.id, "gateway") + "_" +
                            button.suffix;
    doc["name"] = button.name;
    doc["unique_id"] = uniqueId;
    doc["command_topic"] = current.mqtt.baseTopic + button.topic;
    doc["payload_press"] = button.payload;
    doc["availability_topic"] = bridgeStatusTopic();
    bridgeDeviceJson(doc["device"].to<JsonObject>());
    publishDiscoveryPayload(prefix + "/button/" + uniqueId + "/config", doc);
    count++;
  }

  log_i("Discovery Home Assistant pubblicata: %u entità", count);
  g_discoveryPublished = true;
}

void publishBoardStates() {
  const cfg::Config &current = cfg::config();
  for (const cfg::Board &board : current.boards) {
    const String base = topicPrefix(board);
    publishLocal(availabilityTopic(board), devices::boardOnline(board.address) ? "online" : "offline",
                 true);
    for (const cfg::Channel &channel : board.channels) {
      const String id = cfg::entityId(board.id, channel.channel);
      const String channelBase = base + "/ch" + channel.channel;
      if (board.kind == "light") {
        const devices::LightState *state = devices::lightState(id);
        if (state == nullptr || state->isOn < 0) continue;
        publishLocal(channelBase + "/state", state->isOn == 1 ? "ON" : "OFF", true);
      } else if (board.kind == "dimmer") {
        const devices::DimmerState *state = devices::dimmerState(id);
        if (state == nullptr) continue;
        const int brightness = constrain((state->level * 255) / 9, 0, 255);
        publishLocal(channelBase + "/state", state->level > 0 ? "ON" : "OFF", true);
        publishLocal(channelBase + "/brightness/state", String(brightness), true);
      } else if (board.kind == "shutter") {
        const devices::ShutterState *state = devices::shutterState(id);
        if (state == nullptr) continue;
        String value = "STOP";
        if (state->action == "up") value = "OPENING";
        if (state->action == "down") value = "CLOSING";
        publishLocal(channelBase + "/state", value, true);
      } else {
        const devices::ThermostatState *state = devices::thermostatState(id);
        if (state == nullptr) continue;
        const bool isOn = state->isOn != 0;
        const bool summer = state->mode == "summer";
        String hvacMode = "off";
        String hvacAction = "off";
        if (isOn) {
          hvacMode = summer ? "cool" : "heat";
          hvacAction = state->isActive == 1 ? (summer ? "cooling" : "heating") : "idle";
        }
        if (state->hasTemperature) {
          publishLocal(channelBase + "/temperature/state",
                       String(roundf(state->temperature * 10.0f) / 10.0f, 1), true);
        }
        publishLocal(channelBase + "/setpoint/state", String(state->setpoint, 1), true);
        publishLocal(channelBase + "/mode/state", hvacMode, true);
        publishLocal(channelBase + "/action/state", hvacAction, true);
        publishLocal(channelBase + "/power/state", isOn ? "ON" : "OFF", true);
      }
    }
  }
}

void handleLocalCommand(const String &topic, const String &payload) {
  const cfg::Config &current = cfg::config();
  const String base = current.mqtt.baseTopic + "/";
  if (!topic.startsWith(base)) return;
  const String tail = topic.substring(base.length());
  String value = payload;
  value.trim();
  String upper = value;
  upper.toUpperCase();

  if (tail == "poll_all/set") {
    devices::pollAll();
    publishBoardStates();
    return;
  }
  if (tail == "service/restart/set") {
    log_w("Riavvio richiesto da MQTT");
    delay(200);
    ESP.restart();
    return;
  }
  if (tail.startsWith("sequence/") && tail.endsWith("/set")) {
    const String id = tail.substring(9, tail.length() - 4);
    String error;
    if (!sequences::start(id, F("MQTT"), error)) {
      log_w("Sequenza '%s' non avviata: %s", id.c_str(), error.c_str());
    }
    return;
  }

  const int firstSlash = tail.indexOf('/');
  if (firstSlash <= 0) return;
  const String slug = tail.substring(0, firstSlash);
  String rest = tail.substring(firstSlash + 1);

  cfg::Board *board = nullptr;
  for (cfg::Board &item : cfg::config().boards) {
    if (boardSlug(item) == slug) board = &item;
  }
  if (board == nullptr) return;

  if (rest == "poll/set") {
    String error;
    devices::pollAddress(board->address, error);
    publishBoardStates();
    return;
  }

  if (!rest.startsWith("ch")) return;
  const int slash = rest.indexOf('/');
  if (slash < 0) return;
  const uint8_t channel = rest.substring(2, slash).toInt();
  const String action = rest.substring(slash + 1);
  const String id = cfg::entityId(board->id, channel);

  if (board->kind == "light" && action == "set") {
    devices::commandLight(id, upper == "TOGGLE" ? "toggle" : (upper == "ON" ? "on" : "off"));
  } else if (board->kind == "shutter" && action == "set") {
    String command = "stop";
    if (upper == "OPEN" || upper == "UP") command = "up";
    if (upper == "CLOSE" || upper == "DOWN") command = "down";
    devices::commandShutter(id, command);
  } else if (board->kind == "dimmer") {
    if (action == "brightness/set") {
      const int raw = value.toInt();
      int level = raw;
      if (raw > 9 && raw <= 100) level = static_cast<int>(roundf(raw * 9.0f / 100.0f));
      if (raw > 100) level = static_cast<int>(roundf(raw * 9.0f / 255.0f));
      devices::commandDimmer(id, "set", constrain(level, 0, 9));
    } else if (action == "set") {
      if (upper == "ON" || upper == "OFF" || upper == "TOGGLE") {
        String command = upper;
        command.toLowerCase();
        devices::commandDimmer(id, command, -1);
      } else {
        devices::commandDimmer(id, "set", constrain(value.toInt(), 0, 9));
      }
    }
  } else if (board->kind == "thermostat") {
    if (action == "temperature/set" || action == "setpoint/set") {
      devices::commandThermostat(id, true, value.toFloat(), "", -1);
    } else if (action == "mode/set") {
      if (upper == "OFF") {
        devices::commandThermostat(id, false, 0, "", 0);
      } else {
        devices::commandThermostat(id, false, 0, upper == "COOL" ? "summer" : "winter", 1);
      }
    } else if (action == "power/set") {
      devices::commandThermostat(id, false, 0, "", upper == "ON" ? 1 : 0);
    }
  }

  publishBoardStates();
}

void cloudInstanceJson(JsonObject out) {
  const cfg::Config &current = cfg::config();
  out["id"] = current.cloud.instanceId;
  out["name"] = current.cloud.instanceName;
  out["deviceType"] = "sheltr_mini";
  JsonObject device = out["device"].to<JsonObject>();
  device["type"] = "sheltr_esp";
  device["board"] = SHELTR_BOARD_NAME;
  device["firmware"] = SHELTR_FW_VERSION;
  out["protocolVersion"] = "1.6";

  JsonArray boards = out["boards"].to<JsonArray>();
  for (const cfg::Board &board : current.boards) {
    JsonObject item = boards.add<JsonObject>();
    item["id"] = board.id;
    item["name"] = board.name;
    item["address"] = board.address;
    item["kind"] = board.kind;
    item["channelStart"] = board.channelStart;
    item["channelEnd"] = board.channelEnd;
    if (board.zigbee.length()) item["zigbee"] = true;
    // Rele' e sonda a bordo: nel portale non si tolgono e non si spostano.
    if (board.onboard.length()) item["onboard"] = board.onboard;
    if (board.kind == "thermostat") {
      if (board.zigbee.length() && !zigbee::isListed(board.zigbee)) {
        g_cloudConfigPartial = true;
      } else {
        const bool probe = devices::isProbe(board);
        item["probe"] = probe;
        // Cosa sa fare: la stagione da scegliere, acceso e spento. Delle schede sul bus non si sa.
        if (!probe && (board.zigbee.length() || board.onboard.length())) {
          item["heatingOnly"] = zigbee::isHeatingOnly(board.zigbee);
          item["onOff"] = board.onboard.length() > 0 || zigbee::hasOnOff(board.zigbee);
        }
      }
    }
    cfg::fixedJson(board, item);
    JsonArray channels = item["channels"].to<JsonArray>();
    for (const cfg::Channel &channel : board.channels) {
      JsonObject entry = channels.add<JsonObject>();
      entry["channel"] = channel.channel;
      entry["name"] = channel.name;
      entry["room"] = channel.room;
      entry["favorite"] = channel.favorite;
      entry["notifyOnChange"] = channel.notifyOnChange;
      // Il profilo viaggia anche verso il portale: così una modifica fatta qui in
      // locale si riflette sul cloud (sincronizzazione bidirezionale).
      cfg::profileJson(channel.profile, board.kind, entry["profile"].to<JsonObject>());
    }
  }

  // Sequenze e ingressi: il portale li mostra in sola lettura (restano gestiti qui).
  JsonArray sequences = out["sequences"].to<JsonArray>();
  for (const cfg::Sequence &sequence : current.sequences) {
    // Definizione completa (passi e orari): il portale la usa per l'editor.
    cfg::sequenceJson(sequence, sequences.add<JsonObject>());
  }
  inputs::cloudJson(out["inputs"].to<JsonArray>());

  // Colori stanze assegnati: il portale li rispecchia (per quelli non assegnati
  // entrambi derivano lo stesso colore dal nome).
  JsonObject roomColors = out["roomColors"].to<JsonObject>();
  for (const auto &entry : current.roomColors) {
    roomColors[entry.first] = entry.second;
  }

  // Batteria di riserva e avviso: si impostano qui o dal portale.
  if (power::available()) {
    out["power"]["battery"] = current.power.battery;
    out["power"]["notify"] = current.power.notify;
  }

  // Polling automatico delle schede: il portale lo mostra e lo puo' cambiare, il
  // valore resta uno solo fra dispositivo e cloud.
  out["pollIntervalSec"] = current.bus.pollIntervalSec;
  // Fin dove sono state applicate le impostazioni del portale: se e' indietro (modifiche
  // fatte nel portale mentre eravamo offline) il portale non importa i campi che
  // imposta lui, e ce li rimanda.
  out["settingsRevision"] = current.cloud.settingsRevision;

  out["updatedAt"] = devices::isoTimestamp();
}

void publishCloudConfig() {
  if (!cloudReady()) return;
  JsonDocument doc(&SpiRamAllocator::instance());
  JsonObject root = doc.to<JsonObject>();
  g_cloudConfigPartial = false;
  g_cloudConfigDue = 0;
  cloudInstanceJson(root);
  String payload;
  payload.reserve(measureJson(doc) + 1);
  serializeJson(doc, payload);
  const size_t length = payload.length();
  g_cloudConfigPublished = true;  // un messaggio che non puo' partire non si ritenta all'infinito
  if (!cloudlink::send("config", std::move(payload))) {
    log_w("Configurazione non inviata al portale (%u byte)", static_cast<unsigned>(length));
    return;
  }
  log_i("Configurazione per il portale: %u byte", static_cast<unsigned>(length));
}

// Una trama per una scheda, un rele' a bordo o un dispositivo Zigbee, con la risposta.
orders::Reply sendOrder(const orders::Frame &frame, bool again) {
  orders::Reply reply;
  const devices::CommandResult result = devices::sendRawFrame(frame.data(), again);
  reply.ok = result.ok;
  reply.error = result.error.c_str();
  reply.answered = result.ok && protocol::extractHex(result.responseHex.c_str(), result.responseHex.length(), reply.frame.data());
  return reply;
}

// Chi non ha eseguito un comando, o non risponde piu'. Fra qualche minuto non varrebbe piu':
// se il portale non c'e' non si tiene da parte.
void publishRefusal(const orders::Refusal &refusal) {
  log_w("Indirizzo %u, comando 0x%02X: %s", refusal.address, refusal.command, refusal.error.c_str());
  if (!refusal.reachable) g_cloudSent.erase(refusal.address);  // quando torna, il suo stato si rimanda
  JsonDocument doc;
  doc["type"] = "reply";
  doc["ok"] = false;
  doc["address"] = refusal.address;
  doc["command"] = refusal.command;
  doc["reachable"] = refusal.reachable;
  doc["error"] = refusal.error;
  String event;
  serializeJson(doc, event);
  cloudlink::send("event", event, false);
}

// Comandi del portale. Gli si manda com'e' andata, in un messaggio solo: il comando ripetuto da
// chi l'ha eseguito e il suo stato. Chi non l'ha eseguito viene detto subito, col motivo: il
// portale non deve scoprirlo aspettando.
void handleCloudCommand(const uint8_t *payload, unsigned int length) {
  const std::vector<orders::Frame> frames = orders::extract(payload, length);
  if (frames.empty()) {
    log_w("Payload cloud non valido (%u byte)", length);
    return;
  }
  const uint32_t before = devices::stateRevision();
  const orders::Outcome outcome = orders::run(frames, sendOrder);
  publishFramesToCloud(outcome.replies);
  // Lo stato di chi ha risposto il portale l'ha appena avuto: non serve rimandarglieli tutti.
  if (g_cloudPublishedRevision == before) g_cloudPublishedRevision = devices::stateRevision();
  for (const orders::Refusal &refusal : outcome.refusals) publishRefusal(refusal);
}

void onLocalMessage(char *topic, uint8_t *payload, unsigned int length) {
  String value;
  value.reserve(length + 1);
  for (unsigned int i = 0; i < length; i++) value += static_cast<char>(payload[i]);
  handleLocalCommand(String(topic), value);
}

// La configurazione e' cambiata dal portale: gliela si rimanda, cosi' sa che e' stata scritta.
void boardsChanged(bool readStates) {
  if (g_local.connected()) publishDiscovery();
  publishCloudConfig();
  if (readStates) g_nextCloudHeartbeat = millis() + 1000;  // lo stato dei moduli nuovi
}

// Impostazioni decise dal cloud: si applicano alla configurazione
// locale (che resta la fonte di verita' e li esegue anche a cloud irraggiungibile).
void handleCloudSettings(const uint8_t *payload, unsigned int length) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, payload, length);
  if (error) {
    log_w("Impostazioni cloud non valide: %s", error.c_str());
    return;
  }
  const size_t before = cfg::config().boards.size();
  const devices::FixedSnapshot fixedBefore;
  if (!cfg::applyCloudSettings(doc.as<JsonObjectConst>())) return;
  fixedBefore.sendChanged();
  if (!cfg::save()) {
    log_w("Salvataggio impostazioni dal cloud fallito");
    return;
  }
  onboard::configChanged();  // il portale puo' aver cambiato l'indirizzo di un rele'
  // I profili orari vengono riletti dalla configurazione a ogni giro di schedules::loop().
  log_i("Impostazioni applicate dal cloud");
  boardsChanged(cfg::config().boards.size() != before);
}

// Azioni immediate richieste dal portale (avvio/stop sequenze): le esegue il gateway.
void handleCloudAction(const uint8_t *payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) {
    log_w("Azione cloud non valida");
    return;
  }
  const String action = doc["action"].is<const char *>() ? String(doc["action"].as<const char *>()) : String();
  if (action.startsWith("esp.")) {
    remote::handle(doc.as<JsonObjectConst>());
    return;
  }
  if (action == "sequence.run") {
    const String id = doc["id"].is<const char *>() ? String(doc["id"].as<const char *>()) : String();
    if (!id.length()) return;
    String error;
    if (!sequences::start(id, "cloud", error)) {
      log_w("Avvio sequenza '%s' dal cloud fallito: %s", id.c_str(), error.c_str());
      return;
    }
    log_i("Sequenza '%s' avviata dal cloud", id.c_str());
    return;
  }
  if (action == "sequence.stop") {
    sequences::stopAll();
    log_i("Sequenze interrotte dal cloud");
    return;
  }
  if (action == "board.remove") {
    const String id = doc["id"].is<const char *>() ? String(doc["id"].as<const char *>()) : String();
    if (!cfg::removeBoard(id)) return;
    cfg::save();
    log_i("Modulo '%s' tolto dal cloud", id.c_str());
    boardsChanged(false);
    return;
  }
  if (action == "bus.scan") {
    g_scanNext = static_cast<uint8_t>(constrain(doc["from"] | 1, 1, 254));
    g_scanLast = static_cast<uint8_t>(constrain(doc["to"] | 16, static_cast<int>(g_scanNext), 254));
    return;
  }
  if (action == "firmware.update") {
    log_i("Aggiornamento del firmware chiesto dal portale");
    updater::requestUpdate();
  }
}

// Lo stato vero di una scheda (polling 0x40) al portale: e' quello che aggiorna le card, tiene
// il dispositivo "online" e fa partire le notifiche. `onlyChanged`: se e' come l'ultimo
// mandato non lo si ripete.
void pollToCloud(uint8_t address, bool onlyChanged, std::vector<orders::Frame> &out) {
  orders::Frame frame;
  const uint8_t g[1] = {0};
  protocol::build(address, protocol::CMD_POLL, g, 0, frame.data());
  const auto sent = g_cloudSent.find(address);
  const bool known = sent != g_cloudSent.end();
  const orders::Reply reply = sendOrder(frame, known);
  if (!reply.answered) {
    // Fino a poco fa rispondeva: il portale lo deve sapere, una volta.
    if (known) publishRefusal({address, protocol::CMD_POLL, false, reply.error});
    return;
  }
  if (onlyChanged && known && sent->second == reply.frame) return;
  out.push_back(reply.frame);
}

void publishCloudBoardStates(bool onlyChanged) {
  if (!cloudReady()) return;
  std::vector<orders::Frame> frames;
  for (uint8_t address : cfg::allAddresses()) pollToCloud(address, onlyChanged, frames);
  publishFramesToCloud(frames);
}

// Ricerca dei moduli dal portale: un indirizzo muto ferma il bus per piu' di un secondo, quindi se
// ne prova uno a giro. Quelli gia' configurati il portale li conosce.
void scanStep() {
  if (g_scanNext == 0) return;
  const uint8_t address = g_scanNext;
  g_scanNext = address >= g_scanLast ? 0 : address + 1;
  for (uint8_t known : cfg::allAddresses()) {
    if (known == address) return;
  }
  std::vector<orders::Frame> found;
  pollToCloud(address, false, found);
  publishFramesToCloud(found);
}

// --- Presentazione al portale ------------------------------------------------

// Ci si presenta al gateway del portale: identificativo hardware, chiave (se gia'
// abbinati) e firmware. Il portale risponde con "claimed": abbinato a una casa,
// in attesa di esserlo, oppure rifiutato.
void sendHello() {
  const cfg::CloudCfg &settings = cfg::config().cloud;
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  root["uid"] = cfg::deviceUid();
  root["key"] = settings.key;
  root["firmware"] = SHELTR_FW_VERSION;
  root["board"] = SHELTR_BOARD_NAME;
  root["product"] = SHELTR_PRODUCT_NAME;
  root["name"] = cfg::config().device.name;
  // Confermiamo i messaggi: dietro un DR154 il portale puo' ripetere quelli persi.
  root["acks"] = true;
  // Fin dove ha gia' scritto il portale: 0, o un'altra casa, vuol dire che non ci conosce ancora.
  root["instanceId"] = settings.instanceId;
  root["settingsRevision"] = settings.settingsRevision;
  // Cosa si puo' fare da la': scrivere e cercare i moduli, impostare la batteria.
  JsonArray features = root["features"].to<JsonArray>();
  features.add("boards");
  features.add("update");
  // Piu' trame in un messaggio, e l'esito di ognuna (evento "reply" per chi non ha eseguito).
  features.add("outcome");
  // La sezione ESP: impostazioni, dispositivi Zigbee e statistiche (vedi remote_admin).
  features.add("esp");
  if (power::available()) features.add("power");
  // Il DR154 sta sul bus delle schede: i testi non devono somigliare alle loro trame.
  if (cloudlink::viaModule() && SHELTR_USR_ON_BUS) root["sharedBus"] = true;
  String payload;
  serializeJson(doc, payload);
  cloudlink::send("hello", payload);
}

// Risposta del portale alla presentazione.
void handleClaimResult(const uint8_t *payload, size_t length) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) {
    log_w("Risposta del portale non leggibile");
    return;
  }
  cfg::Config &current = cfg::config();
  if (doc["ok"].as<bool>()) {
    bool changed = false;
    const String instanceId = doc["instanceId"].is<const char *>() ? String(doc["instanceId"].as<const char *>()) : String();
    if (instanceId.length() && instanceId != current.cloud.instanceId) {
      current.cloud.instanceId = instanceId;
      current.cloud.settingsRevision = 0;  // le impostazioni di un altro abbinamento non contano
      changed = true;
    }
    if (doc["instanceName"].is<const char *>() && current.cloud.instanceName != doc["instanceName"].as<const char *>()) {
      current.cloud.instanceName = String(doc["instanceName"].as<const char *>());
      changed = true;
    }
    // La chiave arriva una volta sola, all'abbinamento.
    if (doc["key"].is<const char *>() && current.cloud.key != doc["key"].as<const char *>()) {
      current.cloud.key = String(doc["key"].as<const char *>());
      changed = true;
    }
    // Appena abbinato vale il nostro intervallo: il portale lo impara dalla configurazione.
    if (current.cloud.settingsRevision != 0 && doc["pollIntervalSec"].is<int>()) {
      const uint16_t poll = static_cast<uint16_t>(constrain(doc["pollIntervalSec"].as<int>(), 0, 3600));
      if (poll != current.bus.pollIntervalSec) {
        current.bus.pollIntervalSec = poll;
        changed = true;
      }
    }
    if (changed) cfg::save();
    const bool first = !g_paired;
    g_paired = true;
    g_pending = false;
    g_cloudError = "";
    g_helloIntervalMs = 0;
    cloudlink::setAccess(cloudlink::Access::Paired);
    // Presenza a ogni conferma: arriva solo dopo una presentazione, cioe' a connessione
    // nuova o dopo un silenzio (es. il DR154 si e' ricollegato). Il portale riallinea
    // lo stato in silenzio, senza notifiche.
    cloudlink::send("bridge/status", "online");
    g_cloudSent.clear();
    // Subito, non al prossimo giro: chi guarda il portale vedrebbe lo stato di prima.
    g_nextCloudHeartbeat = millis() + (first ? 5000 : 1500);
    // Finche' il portale non ha scritto niente qui, aspetta la nostra configurazione.
    if (!first && current.cloud.settingsRevision == 0) publishCloudConfig();
    if (first) {
      Serial.printf("Portale: collegato a %s\n", current.cloud.instanceName.c_str());
      g_cloudConfigPublished = false;
      publishCloudConfig();
      power::publishState();
    }
    return;
  }
  g_paired = false;
  if (doc["pending"].as<bool>()) {
    // Non (piu') in una casa: si dimentica l'abbinamento vecchio e si aspetta.
    if (current.cloud.instanceId.length() || current.cloud.key.length()) {
      current.cloud.instanceId = "";
      current.cloud.key = "";
      current.cloud.settingsRevision = 0;
      cfg::save();
    }
    g_pending = true;
    g_cloudError = "";
    cloudlink::setAccess(cloudlink::Access::Pending);
    Serial.printf("Portale: in attesa di essere aggiunto, codice %s\n", cfg::deviceCode().c_str());
    return;
  }
  g_pending = false;
  g_cloudError = doc["error"].is<const char *>() ? String(doc["error"].as<const char *>()) : String(F("rifiutato dal portale"));
  cloudlink::setAccess(cloudlink::Access::Denied);
  log_w("Portale: %s", g_cloudError.c_str());
}

// Messaggi dal portale: stessi sotto-topic qualunque sia la strada.
void onLinkMessage(const String &sub, const uint8_t *payload, size_t length) {
  if (sub == "claimed") {
    handleClaimResult(payload, length);
    return;
  }
  if (sub == "who") {
    sendHello();
    return;
  }
  if (!g_paired) return;  // finche' non siamo in una casa non si eseguono comandi
  if (sub == "cmd") {
    handleCloudCommand(payload, static_cast<unsigned int>(length));
    return;
  }
  if (sub == "settings") {
    handleCloudSettings(payload, static_cast<unsigned int>(length));
    return;
  }
  if (sub == "action") {
    handleCloudAction(payload, static_cast<unsigned int>(length));
    return;
  }
  // "ack": serve solo a sapere che il portale c'e', se ne occupa cloudlink.
}

void connectLocal() {
  const cfg::MqttCfg &settings = cfg::config().mqtt;
  g_local.setServer(settings.host.c_str(), settings.port);
  g_local.setBufferSize(1024);
  g_local.setKeepAlive(30);
  g_local.setCallback(onLocalMessage);

  const String clientId =
      settings.clientId.length() ? settings.clientId : cfg::config().device.id;
  const String willTopic = bridgeStatusTopic();
  const bool connected =
      settings.username.length()
          ? g_local.connect(clientId.c_str(), settings.username.c_str(), settings.password.c_str(),
                            willTopic.c_str(), 0, true, "offline")
          : g_local.connect(clientId.c_str(), willTopic.c_str(), 0, true, "offline");

  if (!connected) {
    g_localFailures++;
    g_localError = String(F("connessione fallita, stato ")) + g_local.state();
    log_w("MQTT locale: %s", g_localError.c_str());
    return;
  }

  g_localError = "";
  log_i("MQTT locale connesso a %s:%u", settings.host.c_str(), settings.port);
  publishLocal(willTopic, "online", true);

  const String base = settings.baseTopic;
  g_local.subscribe((base + "/poll_all/set").c_str());
  g_local.subscribe((base + "/service/restart/set").c_str());
  g_local.subscribe((base + "/sequence/+/set").c_str());
  g_local.subscribe((base + "/+/+/set").c_str());
  g_local.subscribe((base + "/+/+/+/set").c_str());

  publishDiscovery();
  devices::pollAll();
  publishBoardStates();
}

}  // namespace

void begin() {
  g_nextLocalAttempt = millis() + 3000;
  cloudlink::begin(onLinkMessage);
}

void refreshDiscovery() {
  if (g_local.connected()) publishDiscovery();
}

void reloadLocal() {
  if (g_local.connected()) g_local.disconnect();
  g_discoveryPublished = false;
  g_nextLocalAttempt = millis() + 500;
}

void reloadCloud() {
  cloudlink::reload();
  g_paired = false;
  g_pending = false;
  g_cloudError = "";
  g_helloSession = 0;
  g_cloudConfigPublished = false;
  // Primo heartbeat poco dopo la riconnessione, così il portale vede subito lo stato.
  g_nextCloudHeartbeat = millis() + 5000;
  g_nextCloudStatePublish = 0;
}

void publishStates() {
  if (g_local.connected()) publishBoardStates();
  g_publishedRevision = devices::stateRevision();
}

void publishPolled(const protocol::Frame &frame, uint32_t before) {
  if (!cloudReady()) return;  // ci pensera' la pubblicazione completa, alla connessione
  publishFrameToCloud(frame.raw);
  if (g_cloudPublishedRevision == before) g_cloudPublishedRevision = devices::stateRevision();
}

void publishConfig() { publishCloudConfig(); }

void thermostatKnown(bool changed) {
  if (changed || g_cloudConfigPartial) g_cloudConfigDue = (millis() + 3000) | 1;
}

void publishEvent(const String &payload) { cloudlink::send("event", payload); }

void publishReply(const String &payload) { cloudlink::send("event", payload, false); }

void loop() {
  const cfg::Config &current = cfg::config();
  const uint32_t now = millis();

  if (current.mqtt.enabled && current.mqtt.host.length() && net::online()) {
    if (g_local.connected()) {
      g_local.loop();
    } else if (static_cast<int32_t>(now - g_nextLocalAttempt) > 0) {
      g_nextLocalAttempt = now + 8000;
      connectLocal();
    }
  } else if (g_local.connected()) {
    g_local.disconnect();
  }

  // Collegamento col portale: connessione e trasmissione le fa il suo task, qui si
  // eseguono i messaggi arrivati e si decide quando presentarsi.
  cloudlink::loop();
  if (!cloudlink::open()) {
    g_paired = false;
    if (!current.cloud.enabled) g_pending = false;
  } else {
    // Nuova connessione: ci si presenta. Poi ci si ripresenta finche' il portale non
    // risponde, sempre piu' di rado: attraverso un DR154 e' l'unico modo per sapere che il
    // ponte funziona, ma ogni tentativo passa dalla SIM. In attesa di essere aggiunti a una
    // casa il portale avvisa da se': basta farsi vivi ogni tanto.
    const bool newSession = cloudlink::session() != g_helloSession;
    if (newSession) {
      g_helloSession = cloudlink::session();
      g_paired = false;
      g_helloIntervalMs = 0;
    }
    if (newSession || ((!g_paired || !cloudlink::alive()) && static_cast<int32_t>(now - g_nextHello) > 0)) {
      g_helloIntervalMs = g_pending ? cloudlink::pingIntervalMs()
                                    : constrain(g_helloIntervalMs * 2, 15000UL, cloudlink::pingIntervalMs());
      g_nextHello = now + g_helloIntervalMs;
      sendHello();
    }
  }

  if (cloudReady()) {
    const bool due = g_cloudConfigDue != 0 && static_cast<int32_t>(now - g_cloudConfigDue) >= 0;
    if (!g_cloudConfigPublished || due) publishCloudConfig();
    scanStep();

    // Qualcosa è cambiato in locale (comando dall'interfaccia, ingresso, sequenza,
    // profilo orario): avvisiamo il portale così si aggiorna e, se il canale ha la
    // notifica attiva, la invia. Con una pausa minima per non intasare il bus se
    // arrivano più cambi di fila.
    const bool cloudStateChanged = devices::stateRevision() != g_cloudPublishedRevision;
    if (cloudStateChanged && static_cast<int32_t>(now - g_nextCloudStatePublish) > 0) {
      g_nextCloudStatePublish = now + 3000;
      publishCloudBoardStates(true);
      // La revisione va allineata DOPO la pubblicazione: il polling che facciamo qui
      // aggiorna a sua volta lo stato interno e, se la leggessimo prima, il cambio si
      // ri-innescherebbe da solo a ogni giro (polling continuo sul bus).
      g_cloudPublishedRevision = devices::stateRevision();
    } else if (static_cast<int32_t>(now - g_nextCloudHeartbeat) > 0) {
      g_nextCloudHeartbeat = now + CLOUD_HEARTBEAT_MS;
      publishCloudBoardStates(false);
      g_cloudPublishedRevision = devices::stateRevision();
    }
  }
  // Un ping ogni tanto, cosi' il portale non chiude la connessione e noi sappiamo se c'e'
  // ancora.
  if (cloudlink::open() && static_cast<int32_t>(now - g_nextPing) > 0) {
    g_nextPing = now + cloudlink::pingIntervalMs();
    cloudlink::send("ping", "");
  }

  if (!g_local.connected()) return;

  const bool intervalElapsed = static_cast<int32_t>(now - g_nextStatePublish) > 0;
  const bool stateChanged = devices::stateRevision() != g_publishedRevision;
  if (intervalElapsed || stateChanged) {
    g_nextStatePublish = now + static_cast<uint32_t>(current.mqtt.stateIntervalSec) * 1000UL;
    g_publishedRevision = devices::stateRevision();
    publishBoardStates();
  }
}

bool localConnected() { return g_local.connected(); }
// "Connesso" vuol dire che siamo il gateway di una casa e il portale ci risponde.
bool cloudConnected() { return g_paired && cloudlink::alive(); }

const char *cloudState() {
  if (!cfg::config().cloud.enabled) return "off";
  if (g_paired) return "paired";
  if (g_pending) return "pending";
  return g_cloudError.length() ? "denied" : "connecting";
}

void statusJson(JsonObject out) {
  const cfg::Config &current = cfg::config();
  JsonObject local = out["local"].to<JsonObject>();
  local["enabled"] = current.mqtt.enabled;
  local["connected"] = g_local.connected();
  local["host"] = current.mqtt.host;
  local["port"] = current.mqtt.port;
  local["baseTopic"] = current.mqtt.baseTopic;
  local["discovery"] = current.mqtt.discovery;
  local["discoveryPrefix"] = current.mqtt.discoveryPrefix;
  local["discoveryPublished"] = g_discoveryPublished;
  local["failures"] = g_localFailures;
  local["lastError"] = g_localError;

  JsonObject cloud = out["cloud"].to<JsonObject>();
  cloud["enabled"] = current.cloud.enabled;
  cloud["connected"] = cloudConnected();
  cloud["state"] = cloudState();
  cloud["code"] = cfg::deviceCode();
  cloud["uid"] = cfg::deviceUid();
  cloud["transport"] = cloudlink::viaModule() ? "usr" : "tcp";
  cloud["host"] = current.cloud.host;
  cloud["port"] = current.cloud.port;
  cloud["instanceId"] = current.cloud.instanceId;
  cloud["instanceName"] = current.cloud.instanceName;
  cloud["configPublished"] = g_cloudConfigPublished;
  cloud["lastError"] = g_cloudError;
  cloudlink::statusJson(cloud["link"].to<JsonObject>());
}

}  // namespace mqtt
