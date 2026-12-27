#include "notifier.h"

#include <ArduinoJson.h>

#include <time.h>

#include <deque>
#include <map>

#include "devices.h"
#include "mailer.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "settings.h"

namespace notifier {

namespace {

// Stato conosciuto di ogni canale con la notifica attiva, per capire cosa e'
// cambiato. Viene tenuto aggiornato anche mentre il portale e' collegato: cosi',
// se il collegamento cade, non parte una raffica di email per differenze vecchie.
std::map<String, String> g_known;
bool g_primed = false;
uint32_t g_lastRevision = 0;
uint32_t g_nextCheckAt = 0;

// Minimo fra due controlli: i comandi arrivano a raffica (una sequenza tocca piu'
// canali) e vale la pena raggrupparli in una sola email.
constexpr uint32_t CHECK_INTERVAL_MS = 2500;

// Avvisi che aspettano una strada: il portale, oppure la posta.
struct Notice {
  String kind;
  String event;
  String text;
};
std::deque<Notice> g_notices;
constexpr size_t MAX_NOTICES = 20;

// Il portale si e' appena scollegato: di solito torna in pochi secondi, e l'avviso deve
// arrivare da una parte sola.
constexpr uint32_t CLOUD_GRACE_MS = 45000;
uint32_t g_cloudSeenAt = 0;

// Il portale c'e' e ci parla: le notifiche le manda lui.
bool cloudHandlesNotifications() {
  const cfg::CloudCfg &cloud = cfg::config().cloud;
  return cloud.enabled && mqtt::cloudConnected();
}

void deliver() {
  const uint32_t now = millis();
  const bool cloudWanted = cfg::config().cloud.enabled;
  const bool cloudReady = cloudHandlesNotifications();
  if (cloudReady) g_cloudSeenAt = now;
  while (!g_notices.empty()) {
    const Notice &notice = g_notices.front();
    if (cloudReady) {
      mqtt::publishEvent(notice.event);  // da qui in poi lo tiene il collegamento, fino alla conferma
    } else if (cloudWanted && now - g_cloudSeenAt < CLOUD_GRACE_MS) {
      return;
    } else if (mailer::configured() && net::online()) {
      mailer::queue(notice.text, notice.text + "\r\n\r\n" + cfg::config().device.name);
    } else if (cloudWanted || mailer::configured()) {
      return;  // nessuna strada adesso: partira' al ritorno
    }
    g_notices.pop_front();
  }
}

String describe(const cfg::Board &board, const String &entityId) {
  if (board.kind == "light") {
    const devices::LightState *state = devices::lightState(entityId);
    if (state == nullptr || state->isOn < 0) return "";
    return state->isOn ? "ACCESA" : "SPENTA";
  }
  if (board.kind == "dimmer") {
    const devices::DimmerState *state = devices::dimmerState(entityId);
    if (state == nullptr || state->isOn < 0) return "";
    return state->level > 0 ? (String("livello ") + state->level) : String("SPENTO");
  }
  if (board.kind == "thermostat") {
    const devices::ThermostatState *state = devices::thermostatState(entityId);
    if (state == nullptr || state->isOn < 0) return "";
    if (!state->isOn) return "SPENTO";
    return String("setpoint ") + String(state->setpoint, 1) + "°C";
  }
  return "";  // tapparelle: non hanno uno stato stabile da confrontare
}

String label(const cfg::Channel &channel) {
  const String room = cfg::cleanText(channel.room, "");
  if (room.length() && room != "Senza stanza") return channel.name + " (" + room + ")";
  return channel.name;
}

}  // namespace

void begin() {
  mailer::begin();
  g_known.clear();
  g_primed = false;
}

void loop() {
  deliver();
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextCheckAt) < 0) return;
  g_nextCheckAt = now + CHECK_INTERVAL_MS;

  const uint32_t revision = devices::stateRevision();
  if (g_primed && revision == g_lastRevision) return;
  g_lastRevision = revision;

  // Il portale se ne occupa lui: qui si tiene solo memoria di com'e' lo stato.
  const bool silent = !g_primed || cloudHandlesNotifications() || !mailer::configured() || !net::online();

  std::vector<String> changes;
  for (const cfg::Board &board : cfg::config().boards) {
    for (const cfg::Channel &channel : board.channels) {
      if (!channel.notifyOnChange) continue;
      const String entityId = cfg::entityId(board.id, channel.channel);
      const String state = describe(board, entityId);
      if (!state.length()) continue;  // stato ancora ignoto: niente da dire
      auto found = g_known.find(entityId);
      const bool changed = found == g_known.end() ? false : found->second != state;
      g_known[entityId] = state;
      if (changed && !silent) changes.push_back(label(channel) + ": " + state);
    }
  }
  g_primed = true;
  if (changes.empty()) return;

  String body;
  for (const String &line : changes) {
    body += line;
    body += "\r\n";
  }
  body += "\r\n";
  body += cfg::config().device.name;
  const String subject = changes.size() == 1
                             ? changes[0]
                             : (String(changes.size()) + " cambiamenti di stato");
  mailer::queue(subject, body);
}

void raise(const char *kind, const String &event, const String &text) {
  // Corrente tornata prima che si potesse dire che mancava: un avviso solo, l'ultimo, che
  // dice gia' da quando a quando.
  if (String(kind) == "power-restored") {
    for (auto it = g_notices.begin(); it != g_notices.end();) {
      it = it->kind.startsWith("power-") ? g_notices.erase(it) : it + 1;
    }
  }
  if (g_notices.size() >= MAX_NOTICES) g_notices.pop_front();
  g_notices.push_back({kind, event, text});
  deliver();
}

void inputTriggered(size_t index) {
  const std::vector<cfg::InputCfg> &inputs = cfg::config().inputs;
  if (index >= inputs.size()) return;
  const cfg::InputCfg &item = inputs[index];
  if (!item.notifyOnChange) return;

  const String room = cfg::cleanText(item.room, "");
  const String name = (room.length() && room != "Senza stanza") ? (item.name + " (" + room + ")") : item.name;
  const String text = item.notifyText.length() ? item.notifyText : (name + ": attivato");

  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  root["type"] = "input";
  root["id"] = String("input-") + index;
  root["name"] = item.name;
  root["room"] = item.room;
  root["text"] = item.notifyText;
  root["active"] = true;
  if (devices::timeSynced()) root["at"] = static_cast<uint32_t>(time(nullptr));
  String event;
  serializeJson(doc, event);
  raise("input", event, text);
}

}  // namespace notifier
