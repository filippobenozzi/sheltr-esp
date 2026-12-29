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

  // Stagione e temperatura fisse dei termostati, da qui e dal portale.
  auto local_apply = [](const char *json) {
    JsonDocument doc;
    String error;
    check(!deserializeJson(doc, json) && cfg::applyJson(doc.as<JsonObjectConst>(), error), "configurazione locale");
  };
  auto by = [](const char *key) { return cfg::findBoardOnboard(key); };
  check(apply(R"({"revision":110,"channels":[],"boards":[{"id":"radio","name":"Bagno","address":201,"kind":"thermostat","zigbee":true,
      "fixedMode":"winter","hideSetpoint":true,"fixedSetpoint":21.6,"channelStart":1,"channelEnd":1,"channels":[]}]})"), "fisse dal portale");
  check(at(201)->fixedMode == "winter" && at(201)->hideSetpoint && at(201)->fixedSetpoint == 21.5f, "arrotondata al mezzo grado");
  check(apply(R"({"revision":111,"channels":[],"boards":[{"id":"radio","name":"Bagno 2","address":201,"kind":"thermostat","zigbee":true,"channels":[]}]})"), "portale vecchio");
  check(at(201)->fixedMode == "winter" && at(201)->fixedSetpoint == 21.5f, "chi non le nomina non le tocca");
  check(apply(R"({"revision":112,"channels":[],"boards":[{"id":"radio","name":"Bagno 2","address":201,"kind":"thermostat","zigbee":true,
      "fixedMode":null,"hideSetpoint":false,"fixedSetpoint":19,"channels":[]}]})"), "tolte dal portale");
  check(!at(201)->fixedMode.length() && !at(201)->hideSetpoint && at(201)->fixedSetpoint == 0.0f, "a frecce visibili niente temperatura fissa");

  // Rele' e sonda a bordo: le schede nascono e spariscono con la loro funzione.
  const size_t before = cfg::config().boards.size();
  local_apply(R"({"onboard":{"relay1":"switch","relay2":"thermostat","probe":true,"probeOffset":-1.5,"differential":0.5}})");
  check(cfg::config().boards.size() == before + 3, "tre schede in piu'");
  check(by("relay1") && by("relay1")->kind == "light" && by("relay1")->address == 251 && by("relay1")->channels.size() == 1, "rele' 1 acceso/spento");
  check(by("relay2")->kind == "thermostat" && by("relay2")->address == 252 && by("probe")->kind == "thermostat" && by("probe")->address == 253, "rele' 2 termostato, sonda");
  check(cfg::config().onboard.probeOffset == -1.5f && cfg::config().onboard.differential == 0.5f, "correzione e differenziale");
  check(!cfg::config().onboard.remembers(0) && cfg::config().onboard.remembers(1), "di fabbrica ricorda solo il termostato");
  local_apply(R"({"onboard":{"relay1Remember":true,"relay2Remember":false}})");
  const String relayId = by("relay1")->id;
  by("relay1")->channels[0].room = "Garage";
  by("relay1")->channels[0].profile.enabled = true;
  check(cfg::save(), "salvata coi rele'");
  cfg::config() = cfg::Config();
  cfg::begin();
  check(by("relay1") && by("relay1")->id == relayId && by("relay1")->channels[0].room == "Garage" && by("relay1")->channels[0].profile.enabled, "riletti uguali");
  check(cfg::config().onboard.remembers(0) && !cfg::config().onboard.remembers(1), "e la scelta di ricordare lo stato");
  // Il portale li rinomina, ma non ne inventa e non li toglie.
  check(apply((std::string(R"({"revision":113,"channels":[],"boards":[{"id":")") + relayId.c_str() +
               R"(","name":"Cancello","address":251,"kind":"light","onboard":"relay1","channels":[{"channel":1,"name":"Cancello","room":"Cortile"}]}]})").c_str()), "rinominato dal portale");
  check(by("relay1")->name == "Cancello" && by("relay1")->channels[0].room == "Cortile", "nome e stanza");
  check(!cfg::removeBoard(relayId), "dal portale non si toglie");
  // Cambia funzione: stesso modulo, programmi azzerati. L'indirizzo occupato si lascia.
  local_apply(R"({"onboard":{"relay1":"thermostat"}})");
  check(by("relay1")->id == relayId && by("relay1")->kind == "thermostat" && !by("relay1")->channels[0].profile.enabled && by("relay1")->name == "Cancello", "da on/off a termostato");
  cfg::Board wired;
  wired.id = "cavo";
  wired.address = 251;
  wired.channels.push_back(cfg::Channel());
  cfg::config().boards.push_back(wired);
  local_apply(R"({"onboard":{"relay2":"off","probe":false}})");
  check(by("relay2") == nullptr && by("probe") == nullptr && by("relay1")->address == 250 && at(251)->id == "cavo", "tolti, e l'indirizzo resta alla scheda vera");
  // Un modulo a bordo che il portale ricorda ma qui non c'e' piu' non diventa una scheda del bus.
  apply(R"({"revision":114,"channels":[],"boards":[{"id":"vecchio","name":"Sonda","address":253,"kind":"thermostat","onboard":"probe","channels":[]}]})");
  check(at(253) == nullptr, "la sonda si accende solo da qui");
  local_apply(R"({"onboard":{"relay1":"off"}})");
  check(cfg::config().boards.size() == before + 1, "tutto spento: restano le altre");

  // Troppi moduli: ci si ferma al massimo.
  std::string many = R"({"revision":205,"channels":[],"boards":[)";
  for (int i = 0; i < 40; i++) {
    many += (i ? "," : "") + std::string("{\"id\":\"m") + std::to_string(i) + "\",\"address\":" + std::to_string(20 + i) + ",\"kind\":\"dimmer\",\"channels\":[]}";
  }
  apply((many + "]}").c_str());
  check(cfg::config().boards.size() == cfg::MAX_BOARDS, "al massimo 32");

  // Eliminare una scheda che altri usano: display e sequenze non restano a comandare il vuoto.
  {
    cfg::Config &all = cfg::config();
    const auto step = [](const char *channel, uint16_t wait) {
      cfg::SequenceStep item;
      item.channelId = channel;
      item.delaySec = wait;
      return item;
    };
    const auto sequence = [](const char *id, std::vector<cfg::SequenceStep> steps) {
      cfg::Sequence item;
      item.id = item.name = id;
      item.steps = steps;
      return item;
    };
    all.sequences = {sequence("mista", {step("trv-c1", 5), step("b1-c1", 0), step("trv-c1", 0), step("", 3)}),
                     sequence("sola", {step("trv-c1", 5), step("", 3)}), sequence("altra", {step("trv2-c1", 0)})};
    all.display.showPages = true;
    all.display.pages = {"trv-c1", "trv2-c1"};
    const std::vector<String> touched = cfg::dropBoardLinks("trv");
    check(touched.size() == 2 && touched[0] == "mista" && touched[1] == "sola", "sequenze toccate");
    const std::vector<cfg::SequenceStep> &mixed = all.sequences[0].steps;
    check(mixed.size() == 3 && !mixed[0].channelId.length() && mixed[0].delaySec == 5 && mixed[1].channelId == "b1-c1" && mixed[2].delaySec == 3,
          "tolte le azioni, restano le attese");
    check(all.sequences.size() == 3 && all.sequences[1].steps.empty(), "chi comandava solo quello resta, vuota");
    check(all.sequences[2].steps.size() == 1, "un id che comincia uguale non c'entra");
    check(all.display.showPages && all.display.pages.size() == 1, "sul display resta l'altro termostato");
    check(cfg::dropBoardLinks("trv").empty() && all.display.pages[0] == "trv2-c1", "niente da togliere");
    cfg::dropBoardLinks("trv2");
    check(!all.display.showPages && all.display.pages.empty(), "tolto anche quello: il display torna alla rete");
    all.sequences.clear();

    const auto save = [](const char *json) {  // come da Configurazione
      JsonDocument doc;
      String error;
      check(!deserializeJson(doc, json) && cfg::applyJson(doc.as<JsonObjectConst>(), error), "salvata");
    };
    save(R"({"display":{"showThermostat":true,"thermostat":"trv-c1"}})");
    check(all.display.pages.size() == 1 && all.display.pages[0] == "trv-c1", "display: la scelta fatta fino alla 0.9.2 resta");
    save(R"({"display":{"showThermostat":true,"thermostats":["trv-c1","trv2-c1"]}})");
    check(all.display.showPages && all.display.pages.size() == 2, "e quella fatta fino alla 0.9.5");
    save(R"({"display":{"pages":["b1-c1","trv-c1","b1-c1",""]}})");
    check(all.display.showPages && all.display.pages.size() == 2 && all.display.pages[0] == "b1-c1", "display: piu' pagine, senza doppioni");
    save(R"({"power":{"notify":true}})");
    check(all.display.pages.size() == 2, "display: salvando altro non si tocca");
    JsonDocument out;
    cfg::toJson(out.to<JsonObject>(), false);
    check(out["display"]["pages"].size() == 2 && out["display"]["pages"][1] == "trv-c1", "display: si rilegge uguale");
    save(R"({"display":{"showPages":false,"pages":[]}})");
    check(!all.display.showPages && all.display.pages.empty(), "display: nessuno");
  }

  // Togliere un modulo: non quelli della rete Zigbee.
  check(cfg::removeBoard("b1") && at(4) == nullptr, "tolto");
  check(!cfg::removeBoard("b1") && !cfg::removeBoard("radio") && at(201), "Zigbee resta");

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
