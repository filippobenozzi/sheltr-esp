// La sezione ESP del portale vista dal gateway, col codice vero (src/remote_admin.cpp,
// src/remote_config.cpp, src/settings.cpp) e il resto del gateway finto (test/stubs/remote).
#include "remote_admin.h"

#include "gateway_apply.h"
#include "gateway_parts.h"
#include "remote_config.h"

uint32_t g_millis = 1000;
bool g_portal = true;
bool g_queueEmpty = true;
bool g_viaModule = true;
std::vector<std::string> g_replies;
std::vector<std::string> g_zigbeeCalls;
uint16_t g_pairing = 0;
std::string g_joined;
int g_signal = 80;
std::function<void(JsonObject)> g_zigbee = [](JsonObject out) {
  out["state"] = "ready";
  JsonObject device = out["devices"].add<JsonObject>();
  device["ieee"] = "00158D0001";
  device["signal"] = g_signal;
  if (!g_joined.empty()) out["joined"] = g_joined;
};

namespace gateway {
Applied apply(JsonObjectConst input) {
  Applied result;
  const String before = cfg::config().network.hostname;
  if (input["bus"]["retries"] == 99) {
    result.status = 400;
    result.error = "Valore non valido";
    return result;
  }
  cfg::applyJson(input, result.error);
  cfg::save();
  result.restart = cfg::config().network.hostname != before;
  return result;
}
bool testEmail(const String &, String &error) {
  error = "Server non raggiungibile";
  return false;
}
}  // namespace gateway

static int g_checks = 0;
static int g_errors = 0;

static void check(bool ok, const char *what) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("ERRORE: %s\n", what);
}

static std::vector<JsonDocument> ask(const char *json) {
  g_replies.clear();
  JsonDocument request;
  check(!deserializeJson(request, json), "richiesta della prova");
  remote::handle(request.as<JsonObjectConst>());
  std::vector<JsonDocument> out;
  for (const std::string &text : g_replies) {
    JsonDocument doc;
    deserializeJson(doc, text);
    out.push_back(doc);
  }
  return out;
}

static void run(uint32_t ms) {
  for (const uint32_t end = g_millis + ms; g_millis < end; g_millis += 100) remote::loop();
}

static bool has(JsonVariantConst list, const char *what) {
  for (JsonVariantConst item : list.as<JsonArrayConst>()) {
    if (item == what) return true;
  }
  return false;
}

int main() {
  cfg::begin();
  cfg::Config &config = cfg::config();
  config.network.wifiSsid = "Casa";
  config.network.wifiPassword = "segretissima";
  config.mqtt.password = "anche-questa";
  cfg::save();
  remote::begin();

  // Lettura: una parte per messaggio, e quello che il portale ha gia' non torna.
  std::vector<JsonDocument> out = ask(R"({"action":"esp.get","r":"a1","want":["info","config","zigbee"]})");
  check(out.size() == 3 && out[0]["type"] == "esp" && out[0]["r"] == "a1" && out[0]["info"]["net"]["ip"] == "192.168.1.9", "prima le statistiche");
  check(out[1]["config"]["network"]["wifiSsid"] == "Casa" && !out[1]["done"].is<bool>(), "poi le impostazioni");
  check(out[2]["zigbee"]["devices"].size() == 1 && out[2]["done"] == true, "poi lo Zigbee, e ha finito");
  check(has(out[1]["config"]["has"], "sharedBus") && has(out[1]["config"]["has"], "relays"), "cosa c'e' su questa scheda");
  out = ask(R"({"action":"esp.set","r":"a2","config":{"onboard":{"relay1":"switch","relay1Remember":true}}})");
  check(out[0]["config"]["onboard"]["relay1Remember"] == true && !out[0]["config"]["onboard"]["relay2Remember"].is<bool>(), "ricorda lo stato, dal portale");
  out = ask(R"({"action":"esp.get","r":"a3","want":["info","config","zigbee"]})");
  check(out[1]["config"]["inputs"][2]["panel"] == true, "il tasto che serve al display");
  for (const std::string &text : g_replies) {
    check(text.find("segretissima") == std::string::npos && text.find("anche-questa") == std::string::npos && text.find("****") == std::string::npos, "nessuna password esce");
    check(text.size() < 2400, "messaggi corti");
  }
  check(has(out[1]["config"]["set"], "wifi") && has(out[1]["config"]["set"], "mqtt") && !has(out[1]["config"]["set"], "email"), "ma si sa quali ci sono");
  const std::string have = std::string(R"({"action":"esp.get","r":"a2","want":["info","config","zigbee"],"have":{"config":")") +
                           (out[1]["hash"]["config"] | "") + R"(","zigbee":")" + (out[2]["hash"]["zigbee"] | "") + "\"}}";
  out = ask(have.c_str());
  check(out.size() == 1 && out[0]["same"].size() == 2 && out[0]["done"] == true, "uguali: non si rimandano");
  run(20000);
  check(g_replies.size() == 1, "da solo non manda niente");

  // Impostazioni che non toccano la rete: subito, senza riavvio.
  out = ask(R"({"action":"esp.set","r":"b1","config":{"display":{"showPages":true,"pages":["b1-c1"]},"bus":{"baud":1200,"retries":2},
    "cloud":{"host":"altrove"},"boards":[{"id":"x","address":9,"kind":"light"}]}})");
  check(out.size() == 1 && out[0]["ok"] == true && !out[0]["restart"].is<bool>() && out[0]["done"] == true, "salvate");
  check(out[0]["config"]["display"]["pages"][0] == "b1-c1" && config.bus.retries == 2, "e raccontate");
  check(config.bus.baud == 9600 && config.cloud.host != "altrove" && cfg::findBoard("x") == nullptr, "il collegamento e i moduli no");
  check(!cfg::hasBackup() && FakeEsp::restarts == 0, "niente in prova");
  out = ask(R"({"action":"esp.set","r":"b2","config":{"bus":{"retries":99}}})");
  check(out.size() == 1 && out[0]["ok"] == false && out[0]["error"] == "Valore non valido", "rifiutate, col perche'");
  check(ask(R"({"action":"esp.set","r":"b3"})")[0]["ok"] == false, "senza niente da cambiare");

  // Rete: si riavvia quando la risposta e' partita, e le nuove sono in prova.
  g_queueEmpty = false;
  out = ask(R"({"action":"esp.set","r":"c1","config":{"network":{"hostname":"nuovo","wifiSsid":"Altra"}}})");
  check(out[0]["ok"] == true && out[0]["restart"] == true && cfg::hasBackup(), "nuova rete in prova");
  check(!config.network.wifiPassword.length(), "la password era dell'altra rete");
  run(3000);
  check(FakeEsp::restarts == 0, "aspetta che la risposta parta");
  check(ask(R"({"action":"esp.get","r":"c2","want":["info"]})")[0]["ok"] == false, "e intanto non fa altro");
  g_queueEmpty = true;
  run(200);
  check(FakeEsp::restarts > 0, "poi si riavvia");

  // Riacceso, il portale non risponde: torna quella di prima.
  const auto reboot = [&config]() {
    FakeEsp::restarts = 0;
    config = cfg::Config();
    cfg::begin();
    remote::begin();
  };
  reboot();
  check(config.network.wifiSsid == "Altra" && cfg::hasBackup(), "ripartito con la nuova");
  g_portal = false;
  run(4UL * 60 * 1000);
  check(FakeEsp::restarts == 0, "qualche minuto glielo si da'");
  run(70UL * 1000);
  check(FakeEsp::restarts == 1, "poi basta");
  reboot();
  check(config.network.wifiSsid == "Casa" && config.network.wifiPassword == "segretissima" && !cfg::hasBackup(), "tornata quella di prima");
  check(ask(R"({"action":"esp.get","r":"c3","want":["info"]})")[0]["info"]["networkUndone"] == true, "e lo dice");

  // Il portale risponde: valgono le nuove.
  g_portal = true;
  ask(R"({"action":"esp.set","r":"d1","config":{"network":{"wifiSsid":"Altra","wifiPassword":"chiave-nuova"}}})");
  run(3000);
  check(FakeEsp::restarts > 0, "riavvio anche per il solo WiFi");
  reboot();
  run(500);
  check(!cfg::hasBackup() && config.network.wifiPassword == "chiave-nuova", "confermata");
  check(!ask(R"({"action":"esp.get","r":"d0","want":["info"]})")[0]["info"]["networkUndone"].is<bool>(), "stavolta niente e' tornato indietro");
  out = ask(R"({"action":"esp.set","r":"d2","config":{"network":{"apFallback":true}}})");
  check(!cfg::hasBackup() || out[0]["restart"] == true, "niente da provare: niente messo da parte");
  run(3000);
  reboot();

  // Dispositivi Zigbee: dopo un'azione si racconta quello che succede.
  out = ask(R"({"action":"esp.do","do":"zigbee.pair","r":"e1","sec":180})");
  check(out.size() == 1 && out[0]["ok"] == true && out[0]["pairingLeft"] == 180 && g_zigbeeCalls.back() == "pair", "pairing dal portale");
  g_signal = 30;
  run(6000);
  check(g_replies.size() == 1, "il segnale che balla non e' una novita'");
  g_joined = "00158D0002";
  run(6000);
  check(g_replies.size() == 2 && g_replies[1].find("00158D0002") != std::string::npos && g_replies[1].find("\"r\"") == std::string::npos, "uno nuovo si'");
  g_portal = false;
  run(6000);
  g_portal = true;
  g_joined = "00158D0003";
  run(6000);
  check(g_replies.size() == 2, "col portale scollegato si smette");
  g_pairing = 0;
  ask(R"({"action":"esp.do","do":"zigbee.device","r":"e2","ieee":"00158D0001","name":"Presa","address":201})");
  check(g_zigbeeCalls.back() == "device 00158D0001 Presa", "nome e indirizzo");
  ask(R"({"action":"esp.do","do":"zigbee.antenna","r":"e3","antenna":"external"})");
  check(g_zigbeeCalls.back() == "antenna external", "antenna");
  out = ask(R"({"action":"esp.do","do":"zigbee.remove","r":"e4","ieee":"FF"})");
  check(out[0]["ok"] == false && out[0]["error"] == "Dispositivo Zigbee non trovato" && out[0]["done"] == true, "se non riesce si dice perche'");

  out = ask(R"({"action":"esp.do","do":"wifi.scan","r":"f1"})");
  check(out[0]["networks"].size() == 2 && out[0]["networks"][0]["ssid"] == "Casa" && out[0]["networks"][0]["rssi"] == -50 && out[0]["networks"][1]["open"] == true,
        "reti WiFi: una volta sola, la piu' vicina prima");
  check(ask(R"({"action":"esp.do","do":"email.test","r":"f2"})")[0]["error"] == "Server non raggiungibile", "mail di prova");
  check(ask(R"({"action":"esp.do","do":"factory.reset","r":"f3"})")[0]["ok"] == false, "il resto non si fa da lontano");
  FakeEsp::restarts = 0;
  check(ask(R"({"action":"esp.do","do":"restart","r":"f4"})")[0]["restart"] == true, "riavvio");
  run(3000);
  check(FakeEsp::restarts > 0 && g_zigbeeCalls.back() == "restart", "col coordinatore");

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
