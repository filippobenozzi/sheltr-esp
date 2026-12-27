// Configurazione nei due sensi fra gateway e portale, con il codice vero (src/settings.cpp).
// Serve ArduinoJson (la scarica PlatformIO, o "git clone" della versione 7):
//   mkdir -p /tmp/conf && cp src/settings.* src/json_utils.h src/board_pins.h /tmp/conf
//   g++ -std=c++17 -DCEREBRO_REMOTE -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I /tmp/conf -I test/stubs/esp32 -I <ArduinoJson>/src
//       test/settings_host_test.cpp /tmp/conf/settings.cpp
#include "settings.h"

#include <ArduinoJson.h>

static int g_checks = 0;
static int g_errors = 0;

static void check(bool ok, const char *what) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("ERRORE: %s\n", what);
}

static bool apply(const char *json) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) {
    check(false, "JSON della prova non valido");
    return false;
  }
  return cfg::applyCloudSettings(doc.as<JsonObjectConst>());
}

static const cfg::Board *at(uint8_t address) {
  for (const cfg::Board &board : cfg::config().boards) {
    if (board.address == address) return &board;
  }
  return nullptr;
}

int main() {
  cfg::begin();
  cfg::Config &config = cfg::config();
  check(cfg::deviceUid() == "A0B1C2D3E4F5" && cfg::deviceCode() == "ESP-D3E4F5", "codice dal MAC intero");
  check(config.boards.empty() && config.cloud.settingsRevision == 0, "parte vuoto");

  // Gateway vuoto: riceve i moduli con nomi, stanze e programmi orari.
  const char *first = R"({"instanceId":"x","revision":100,"pollIntervalSec":60,"channels":[],"inputs":[],
    "power":{"battery":true,"notify":true},
    "boards":[{"id":"b1","name":"Luci portale","address":1,"kind":"light","channelStart":1,"channelEnd":4,"channels":[
        {"channel":1,"name":"Sala","room":"Sala","favorite":true,"notifyOnChange":false},
        {"channel":2,"name":"Portico","room":"Esterno","favorite":false,"notifyOnChange":true,
         "profile":{"enabled":true,"entries":[{"time":"20:00","action":"on","days":[1,2,3]}]}}]},
      {"id":"z","name":"Presa","address":200,"kind":"light","zigbee":true,"channelStart":1,"channelEnd":1,"channels":[]}],
    "sequences":[{"id":"sera","name":"Sera","steps":[{"channelId":"b1-c2","action":"on","delaySec":0}]}]})";
  check(apply(first), "applicate");
  check(config.boards.size() == 1 && at(200) == nullptr, "un dispositivo Zigbee non si inventa");
  const cfg::Board *board = at(1);
  check(board && board->id == "b1" && board->name == "Luci portale" && board->channels.size() == 4, "modulo aggiunto intero");
  check(board->channels[1].name == "Portico" && board->channels[1].room == "Esterno" && board->channels[1].notifyOnChange, "canale");
  check(board->channels[1].profile.enabled && board->channels[1].profile.entries.size() == 1 &&
            board->channels[1].profile.entries[0].time == "20:00", "programma orario");
  check(board->channels[0].favorite && !board->channels[2].favorite, "preferiti");
  check(config.sequences.size() == 1 && config.sequences[0].steps.size() == 1, "sequenza");
  check(config.power.battery && config.power.notify, "batteria e avviso");
  check(config.cloud.settingsRevision == 100, "revisione segnata");
  check(!apply(first), "la stessa revisione non si riapplica");

  // Salvata e riletta e' uguale.
  check(cfg::save(), "salvata");
  config = cfg::Config();
  cfg::begin();
  check(cfg::config().boards.size() == 1 && at(1)->channels[1].profile.entries.size() == 1 &&
            cfg::config().cloud.settingsRevision == 100 && cfg::config().power.battery, "riletta uguale");

  // Moduli locali: quello che il portale non nomina resta, il resto si aggiorna.
  cfg::Board local;
  local.id = "locale";
  local.name = "Solo qui";
  local.address = 9;
  local.kind = "dimmer";
  local.channels.push_back(cfg::Channel());
  local.channels[0].channel = 1;
  config.boards.push_back(local);
  cfg::Board radio = local;
  radio.id = "radio";
  radio.address = 201;
  radio.kind = "thermostat";
  radio.zigbee = "a4c1380000000001";
  config.boards.push_back(radio);
  check(apply(R"({"revision":101,"channels":[],"power":{"notify":false},"boards":[
      {"id":"altro-id","name":"Luci nuove","address":1,"kind":"light","channelStart":1,"channelEnd":6,"channels":[
        {"channel":2,"name":"Portico nuovo"},{"channel":6,"name":"Sesta","room":"Cantina"}]},
      {"id":"radio","name":"Bagno","address":50,"kind":"thermostat","zigbee":true,"channelStart":1,"channelEnd":1,"channels":[{"channel":1,"name":"Termo bagno"}]},
      {"id":"b9","name":"Tapparella","address":9,"kind":"shutter","channelStart":1,"channelEnd":4,"channels":[]}]})"), "seconda");
  check(cfg::config().boards.size() == 3, "niente tolto, niente doppione allo stesso indirizzo");
  check(at(1)->id == "b1" && at(1)->name == "Luci nuove", "riconosciuto dall'indirizzo");
  check(at(1)->channels.size() == 6 && at(1)->channelEnd == 6 && at(1)->channels[5].name == "Sesta" &&
            at(1)->channels[5].room == "Cantina", "canali in piu' aggiunti");
  check(at(1)->channels[1].name == "Portico nuovo" && at(1)->channels[1].room == "Esterno" &&
            at(1)->channels[1].profile.enabled, "cio' che non e' nel messaggio resta");
  check(at(9)->kind == "dimmer" && at(9)->name == "Solo qui", "di un altro tipo: vale il gateway");
  check(at(201) && at(201)->name == "Bagno" && at(201)->channels[0].name == "Termo bagno", "Zigbee: nomi si', indirizzo no");
  check(cfg::config().power.battery && !cfg::config().power.notify, "solo l'avviso");

  // Indirizzo cambiato dal portale, ma non sopra un altro modulo.
  check(apply(R"({"revision":102,"channels":[],"boards":[{"id":"b1","name":"Luci nuove","address":4,"kind":"light","channelStart":1,"channelEnd":6,"channels":[]}]})"), "terza");
  check(at(4) && at(4)->id == "b1" && at(1) == nullptr, "indirizzo nuovo");
  apply(R"({"revision":103,"channels":[],"boards":[{"id":"b1","name":"Luci nuove","address":9,"kind":"light","channelStart":1,"channelEnd":6,"channels":[]}]})");
  check(at(4) && at(4)->id == "b1", "indirizzo occupato: resta dov'e'");

  // Un portale vecchio manda solo i canali.
  check(apply(R"({"revision":104,"channels":[{"id":"b1-c1","favorite":false,"room":"Salotto"}]})"), "senza moduli");
  check(!at(4)->channels[0].favorite && at(4)->channels[0].room == "Salotto" && at(4)->channels[0].name == "Sala", "solo quei campi");

  // Troppi moduli: ci si ferma al massimo.
  std::string many = R"({"revision":105,"channels":[],"boards":[)";
  for (int i = 0; i < 40; i++) {
    many += (i ? "," : "") + std::string("{\"id\":\"m") + std::to_string(i) + "\",\"address\":" + std::to_string(20 + i) + ",\"kind\":\"dimmer\",\"channels\":[]}";
  }
  apply((many + "]}").c_str());
  check(cfg::config().boards.size() == cfg::MAX_BOARDS, "al massimo 32");

  // Togliere un modulo: non quelli della rete Zigbee.
  check(cfg::removeBoard("b1") && at(4) == nullptr, "tolto");
  check(!cfg::removeBoard("b1") && !cfg::removeBoard("radio") && at(201), "Zigbee resta");

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
