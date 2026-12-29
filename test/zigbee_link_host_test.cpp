// Verifica sull'host il collegamento fra il gateway e il coordinatore Zigbee (zigbee_link.cpp),
// con un coordinatore finto dall'altra parte della seriale. Il coordinatore si aggiorna solo
// dalla sua USB: quello finto si comporta anche come i firmware vecchi, che riaccolgono da soli
// un dispositivo appena tolto. Si lancia con scripts/test.sh.

#include <ArduinoJson.h>

#include "bus.h"
#include "devices.h"
#include "link_codec.h"
#include "mqtt_bridge.h"
#include "panel.h"
#include "sequences.h"
#include "settings.h"
#include "zigbee_link.h"

uint32_t g_millis = 1000;
std::string HardwareSerial::in;
int panel::reconfigured = 0;
std::vector<uint8_t> mqtt::published;
int mqtt::thermostatChanges = 0, mqtt::thermostatSightings = 0;
std::vector<String> sequences::stopped;
void devices::setBoardOnline(uint8_t, bool, const String &) {}

static int g_checks = 0;
static int g_errors = 0;
static void check(bool ok, const char *what) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("  ERRORE  %s\n", what);
}

namespace {

const char *LAMP = "00124bfffe000001";
const char *VALVE = "00124bfffe000002";

struct Sent {
  std::string sub;
  std::string body;
};
std::vector<Sent> g_sent;            // quello che il gateway ha chiesto
std::vector<std::string> g_devices;  // ieee che il coordinatore ha in elenco
uint32_t g_uptime = 5;
std::string g_antenna;  // vuota: coordinatore vecchio, che non la dice
bool g_deaf = false;  // il messaggio "gone" si perde

void reply(const char *sub, const std::string &body) {
  linkcodec::encode(sub, reinterpret_cast<const uint8_t *>(body.data()), body.size(), 1,
                    [](const char *frame, size_t length, void *) { HardwareSerial::in.append(frame, length); }, nullptr);
}

void replyDevice(const std::string &ieee) {
  const bool valve = ieee == VALVE;
  reply("dev", "{\"ieee\":\"" + ieee + "\",\"name\":\"" + (valve ? "Valvola" : "Lampada") + "\",\"kind\":\"" +
                   (valve ? "thermostat" : "light") + "\",\"stage\":\"ready\",\"channels\":1,\"online\":true,\"address\":" +
                   (valve ? "202" : "201") + "}");
}

void replyInfo() { reply("info", "{\"fw\":\"0.8.0\",\"state\":\"ready\",\"channel\":15,\"pan\":\"1A2B\",\"up\":" + std::to_string(g_uptime) + (g_antenna.empty() ? "" : ",\"antenna\":\"" + g_antenna + "\"") + "}"); }

void coordinator(const char *sub, const uint8_t *payload, size_t length, uint16_t, void *) {
  const std::string body(reinterpret_cast<const char *>(payload), length);
  g_sent.push_back({sub, body});
  if (strcmp(sub, "hello") == 0) {
    replyInfo();
    for (const std::string &ieee : g_devices) replyDevice(ieee);
    reply("end", "{}");
  }
  if (strcmp(sub, "radio") == 0) {
    JsonDocument doc;
    deserializeJson(doc, body);
    g_antenna = doc["antenna"] | "";
    replyInfo();
  }
  if (strcmp(sub, "del") == 0) {
    JsonDocument doc;
    deserializeJson(doc, body);
    const std::string ieee = doc["ieee"] | "";
    const auto known = std::find(g_devices.begin(), g_devices.end(), ieee);
    if (known == g_devices.end()) {
      reply("fail", "{\"ieee\":\"" + ieee + "\",\"error\":\"dispositivo non trovato\"}");
      return;
    }
    g_devices.erase(known);
    if (!g_deaf) reply("gone", "{\"ieee\":\"" + ieee + "\"}");
  }
}

linkcodec::Decoder g_decoder(coordinator, nullptr);

size_t count(const char *sub) {
  size_t out = 0;
  for (const Sent &item : g_sent) out += item.sub == sub;
  return out;
}

void run(uint32_t ms) {
  for (const uint32_t end = g_millis + ms; g_millis < end; g_millis += 50) {
    if (g_millis % 10000 < 50) replyInfo();
    zigbee::loop();
  }
}

bool shown(const char *ieee) {
  JsonDocument doc;
  zigbee::statusJson(doc.to<JsonObject>());
  for (JsonObjectConst item : doc["devices"].as<JsonArrayConst>()) {
    if (item["ieee"] == ieee) return true;
  }
  for (JsonObjectConst item : doc["orphans"].as<JsonArrayConst>()) {
    if (item["ieee"] == ieee) return true;
  }
  return false;
}

String lastError() {
  JsonDocument doc;
  zigbee::statusJson(doc.to<JsonObject>());
  return doc["lastError"] | "";
}

}  // namespace

void HardwareSerial::write(const uint8_t *data, size_t size) { g_decoder.feed(data, size); }

int main() {
  String error;
  g_devices = {LAMP, VALVE};
  zigbee::begin();
  check(!zigbee::remove(LAMP, error) && error.length(), "a coordinatore assente non si toglie niente");
  run(2000);
  check(zigbee::ready() && zigbee::deviceCount() == 2 && cfg::config().boards.size() == 2, "elenco e schede");

  // Il display e una sequenza usano la valvola.
  const String board = cfg::findBoardByZigbee(VALVE)->id;
  cfg::config().display.showPages = true;
  cfg::config().display.pages = {cfg::entityId(board, 1)};
  cfg::Sequence sequence;
  sequence.id = "notte";
  cfg::SequenceStep step;
  step.channelId = cfg::entityId(board, 1);
  sequence.steps.push_back(step);
  cfg::config().sequences.push_back(sequence);

  check(zigbee::pair(180, error), "pairing aperto");
  const uint32_t revision = cfg::config().revision;
  check(zigbee::remove(VALVE, error) && !shown(VALVE), "tolta: sparisce subito");
  check(cfg::findBoardByZigbee(VALVE) == nullptr && cfg::config().boards.size() == 1, "con la sua scheda");
  check(!cfg::config().display.showPages && cfg::config().sequences[0].steps.empty(), "e i suoi collegamenti");
  check(sequences::stopped.size() == 1 && panel::reconfigured == 1, "sequenza fermata, display avvisato");
  check(zigbee::pairingLeft() == 0 && g_sent[g_sent.size() - 2].body.find("\"sec\":0") != std::string::npos, "il pairing si chiude prima");
  run(3000);
  check(count("del") == 1 && !shown(VALVE) && cfg::config().revision == revision + 1, "salvata una volta");

  // Dormiva: si ripresenta, e un coordinatore vecchio la riprende.
  g_devices.push_back(VALVE);
  run(3000);
  replyDevice(VALVE);
  replyDevice(VALVE);
  run(1000);
  check(!shown(VALVE) && cfg::findBoardByZigbee(VALVE) == nullptr && count("del") == 2, "non torna, e la si toglie di nuovo");
  check(g_devices.size() == 1, "anche dal coordinatore");
  replyDevice(VALVE);  // un messaggio rimasto indietro, quando il coordinatore non l'ha piu'
  run(6000);
  replyDevice(VALVE);
  run(1000);
  check(!lastError().length(), "se non c'e' piu' non e' un errore");

  // Il coordinatore non risponde alla rimozione, e dopo un suo riavvio l'elenco e' quello vero.
  g_deaf = true;
  check(zigbee::remove(LAMP, error) && !shown(LAMP), "tolta anche se la conferma si perde");
  g_deaf = false;
  run(3000);
  check(!shown(LAMP), "e non ricompare");
  check(!zigbee::remove(LAMP, error), "gia' tolta");

  // Riabbinata: torna come nuova.
  check(zigbee::pair(180, error), "pairing");
  g_devices.push_back(LAMP);
  replyDevice(LAMP);
  run(3000);
  check(shown(LAMP) && cfg::findBoardByZigbee(LAMP) != nullptr, "riabbinata");

  // Quello che il display racconta durante il pairing.
  {
    const char *PLUG = "00124bfffe000003";
    const auto tell = [PLUG](const char *stage, const char *rest) {
      reply("dev", std::string("{\"ieee\":\"") + PLUG + "\",\"stage\":\"" + stage + "\",\"online\":true," + rest + "}");
      run(100);
    };
    zigbee::Joined joined;
    check(zigbee::pair(180, error) && !zigbee::joined(joined) && zigbee::joinedAt() == 0, "pairing appena aperto: nessuno");
    tell("interview", "\"kind\":\"unknown\"");
    const uint32_t seen = zigbee::joinedAt();
    check(zigbee::joined(joined) && joined.stage == "interview" && joined.address == 0 && seen != 0, "trovato, lo si sta riconoscendo");
    tell("ready", "\"kind\":\"light\",\"plug\":true,\"channels\":1,\"name\":\"Presa 0003\",\"address\":203");
    check(zigbee::joined(joined) && joined.stage == "ready" && joined.name == "Presa 0003" && joined.address == 203 &&
              zigbee::joinedAt() != seen, "riconosciuto: nome e indirizzo");
    const cfg::Board *plug = cfg::findBoardByZigbee(PLUG);
    check(plug != nullptr && plug->kind == "light" && plug->address == 203 && plug->channels.size() == 1, "la presa e' un on / off col suo indirizzo");
    JsonDocument doc;
    zigbee::statusJson(doc.to<JsonObject>());
    bool flagged = false;
    for (JsonObjectConst item : doc["devices"].as<JsonArrayConst>()) flagged = flagged || (item["ieee"] == PLUG && item["plug"] == true);
    check(flagged, "la pagina sa che e' una presa");
    const uint32_t after = zigbee::joinedAt();
    tell("ready", "\"kind\":\"light\",\"plug\":true,\"channels\":1,\"name\":\"Presa 0003\",\"address\":203,\"power\":12");
    check(zigbee::joinedAt() == after, "gli aggiornamenti di stato non sono una novita'");

    // Rimessa in abbinamento senza toglierla: si ritrova con lo stesso indirizzo.
    reply("dev", std::string("{\"ieee\":\"") + PLUG + "\",\"stage\":\"ready\",\"online\":false,\"kind\":\"light\",\"channels\":1,\"name\":\"Presa 0003\",\"address\":203}");
    run(100);
    check(zigbee::pair(180, error) && !zigbee::joined(joined), "un pairing nuovo riparte da zero");
    tell("ready", "\"kind\":\"light\",\"channels\":1,\"name\":\"Presa 0003\",\"address\":203");
    check(zigbee::joined(joined) && joined.address == 203, "anche uno gia' conosciuto vale come trovato");

    reply("dev", "{\"ieee\":\"00124bfffe000004\",\"stage\":\"ready\",\"online\":true,\"kind\":\"input\",\"name\":\"Pulsante 0004\",\"address\":204}");
    run(100);
    check(zigbee::joined(joined) && joined.kind == "input" && joined.address == 0, "un pulsante non ha un indirizzo da mostrare");
  }

  // Un cambiamento raccontato da un dispositivo va subito al portale; quello di una scheda vera no.
  {
    const auto tell = [](uint8_t address) {
      uint8_t frame[protocol::FRAME_LEN];
      const uint8_t g[2] = {0x33, 1};
      protocol::build(address, protocol::CMD_POLL, g, 2, frame);
      reply("frame", std::string(reinterpret_cast<const char *>(frame), sizeof(frame)));
      run(100);
    };
    mqtt::published.clear();
    tell(203);
    tell(7);
    check(mqtt::published == std::vector<uint8_t>{203}, "stato spontaneo al portale, solo il suo");
  }

  // Antenna: si sceglie solo col coordinatore che la conosce.
  {
    const auto antenna = []() {
      JsonDocument doc;
      zigbee::statusJson(doc.to<JsonObject>());
      return std::string(doc["antenna"] | "-");
    };
    check(!zigbee::setAntenna("external", error) && error.length() && count("radio") == 0 && antenna() == "-", "coordinatore vecchio: non si sceglie");
    g_antenna = "internal";
    replyInfo();
    run(100);
    check(antenna() == "internal", "antenna interna");
    check(!zigbee::setAntenna("grande", error) && count("radio") == 0, "valore non valido");
    check(zigbee::setAntenna("external", error) && antenna() == "external" && g_antenna == "external", "antenna esterna");
    run(12000);
    check(antenna() == "external", "e resta");
  }

  // Sparita dal coordinatore mentre si riavviava: resta solo la scheda, che si elimina.
  g_devices.clear();
  g_uptime = 1;
  replyInfo();
  run(1000);
  check(zigbee::deviceCount() == 0 && cfg::findBoardByZigbee(LAMP) != nullptr && shown(LAMP), "resta la scheda");
  check(zigbee::remove(LAMP, error) && !shown(LAMP) && cfg::findBoardByZigbee(LAMP) == nullptr, "scheda eliminata");

  // Rifare la rete porta via tutti i collegamenti.
  g_devices = {VALVE};
  check(zigbee::pair(180, error), "pairing");
  replyDevice(VALVE);
  run(1000);
  cfg::config().display.showPages = true;
  cfg::config().display.pages = {cfg::entityId(cfg::findBoardByZigbee(VALVE)->id, 1)};
  check(zigbee::reset(error) && cfg::config().boards.empty() && !cfg::config().display.showPages, "rete da zero");

  // Cosa sa fare un termostato: il portale lo viene a sapere, e risaputo solo se cambia.
  const auto valve = [](const char *more) {
    reply("dev", std::string("{\"ieee\":\"") + VALVE + "\",\"kind\":\"thermostat\",\"stage\":\"ready\",\"channels\":1,\"online\":true,\"address\":202" + more + "}");
    run(200);
  };
  valve(",\"heating_only\":true");
  mqtt::thermostatChanges = mqtt::thermostatSightings = 0;
  check(zigbee::isHeatingOnly(VALVE) && zigbee::hasOnOff(VALVE), "scalda soltanto; acceso/spento anche se il coordinatore vecchio non lo dice");
  valve(",\"heating_only\":true,\"on_off\":true");
  check(mqtt::thermostatChanges == 0 && mqtt::thermostatSightings == 1, "niente di nuovo: il portale lo sa gia'");
  valve(",\"heating_only\":false,\"on_off\":false");
  check(mqtt::thermostatChanges == 1 && !zigbee::isHeatingOnly(VALVE) && !zigbee::hasOnOff(VALVE), "cambiato: si ridice");
  check(!zigbee::hasOnOff(LAMP) && !zigbee::hasOnOff(""), "una luce non e' un termostato");

  zigbee::restart();
  check(g_sent.back().sub == "restart", "riavvio anche del coordinatore");

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
