// Rele' a bordo col codice vero (src/onboard.cpp, src/settings.cpp): blackout, riavvii e impulsi.
// La memoria permanente e la sonda sono finte (test/stubs/onboard). Si lancia con scripts/test.sh.
#include <ArduinoJson.h>

#include "Preferences.h"
#include "board_io.h"
#include "esp_system.h"
#include "onboard.h"
#include "settings.h"

uint32_t g_millis = 1000;
Flash g_flash;
void (*g_beforeRestart)() = nullptr;
bool g_relay[2] = {false, false};
float g_celsius = 18.0f;

static int g_checks = 0;
static int g_errors = 0;

static void check(bool ok, const char *what) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("ERRORE: %s\n", what);
}

static void change(const char *json) {
  JsonDocument doc;
  check(!deserializeJson(doc, json), "JSON della prova");
  String error;
  check(cfg::applyJson(doc.as<JsonObjectConst>(), error), "impostazioni accettate");
  cfg::save();
  onboard::configChanged();
}

static void run(uint32_t ms) {
  for (const uint32_t end = g_millis + ms; g_millis < end; g_millis += 100) onboard::loop();
}

static bool send(uint8_t address, uint8_t code, uint8_t g1, uint8_t g2 = 0) {
  const uint8_t g[2] = {g1, g2};
  uint8_t raw[protocol::FRAME_LEN];
  protocol::build(address, code, g, 2, raw);
  return onboard::transact(raw, true).ok;
}
static bool on(uint8_t address) { return send(address, 0x51, 0x41); }
static bool off(uint8_t address) { return send(address, 0x51, 0x53); }

static uint8_t polled(uint8_t address, int index) {
  uint8_t raw[protocol::FRAME_LEN];
  protocol::build(address, protocol::CMD_POLL, nullptr, 0, raw);
  const SheltrBus::Result result = onboard::transact(raw, true);
  return result.ok && result.hasFrame ? result.frame.g[index] : 0xEE;
}

// Manca la corrente: i rele' si aprono, resta solo cio' che era scritto.
static void blackout() {
  const Flash kept = g_flash;
  cfg::Config &config = cfg::config();
  config = cfg::Config();
  onboard::configChanged();
  g_flash = kept;
  g_relay[0] = g_relay[1] = false;
  g_millis += 1000;
  cfg::begin();
  onboard::begin();
}
static void restart() {
  g_beforeRestart();
  blackout();
}

int main() {
  cfg::begin();
  onboard::begin();
  const cfg::OnboardCfg &onboard = cfg::config().onboard;

  // Chi viene dalla 0.9.7: i termostati ricordavano, gli on/off no.
  change(R"({"onboard":{"relay1":"switch","relay2":"thermostat"}})");
  check(!onboard.remembers(0) && onboard.remembers(1), "di fabbrica come prima");
  check(on(251) && g_relay[0], "acceso");
  run(5000);
  check(g_flash.values.count("relay1-sw") == 0, "chi non ricorda non scrive");
  blackout();
  check(!g_relay[0] && polled(251, 1) == 0, "senza ricordare resta spento");

  // On/off che ricorda.
  change(R"({"onboard":{"relay1Remember":true}})");
  check(!g_relay[0], "sceglierlo non lo accende");
  on(251);
  run(3000);
  blackout();
  check(g_relay[0] && polled(251, 1) == 1, "era acceso: torna acceso");
  blackout();
  check(g_relay[0], "anche dopo due mancanze di corrente di fila");
  off(251);
  run(3000);
  blackout();
  check(!g_relay[0], "era spento: resta spento");

  // Impulso di un secondo, come per un cancello: niente da scrivere.
  const int before = g_flash.writes;
  on(251);
  run(1000);
  off(251);
  run(5000);
  check(g_flash.writes == before, "un impulso non si scrive");
  on(251);
  run(1000);
  blackout();
  check(!g_relay[0], "corrente mancata a meta' impulso: non resta acceso");

  // Riavvio voluto subito dopo un comando.
  on(251);
  restart();
  check(g_relay[0], "un riavvio voluto non perde l'ultimo comando");
  run(5000);
  const int still = g_flash.writes;
  run(60000);
  check(g_flash.writes == still, "a stato fermo non si scrive");

  // Si smette di ricordare, e si ricomincia con il rele' gia' acceso.
  change(R"({"onboard":{"relay1Remember":false}})");
  check(g_relay[0], "cambiare idea non tocca il rele'");
  blackout();
  check(!g_relay[0], "non ricorda piu'");
  on(251);
  change(R"({"onboard":{"relay1Remember":true}})");
  run(3000);
  blackout();
  check(g_relay[0], "ricorda quello che era gia' acceso");

  // Termostato: acceso a 21,5 d'inverno, con 18 gradi in casa.
  check(send(252, 0x5A, 21, 5) && g_relay[1], "scalda");
  run(3000);
  blackout();
  check(polled(252, 8) == 21 && (polled(252, 9) & 0x0F) == 5, "stessa temperatura");
  run(1000);
  check(g_relay[1], "riprende a scaldare");
  change(R"({"onboard":{"relay2Remember":false}})");
  check(g_relay[1] && polled(252, 8) == 21, "sceglierlo non lo spegne");
  blackout();
  run(5000);
  check(!g_relay[1] && polled(252, 8) == 0, "senza ricordare riparte spento");
  send(252, 0x6B, 1);
  send(252, 0x5A, 25, 0);
  run(3000);
  blackout();
  check(polled(252, 8) == 0 && (polled(252, 9) & 0x10), "la stagione resta");
  change(R"({"onboard":{"relay2Remember":true}})");
  send(252, 0x5A, 25, 0);
  run(3000);
  send(252, 0x5A, 0);
  run(3000);
  blackout();
  run(3000);
  check(polled(252, 8) == 0 && !g_relay[1], "era spento: resta spento");

  // Cambiando uso il rele' si apre, e la vecchia memoria non vale per il nuovo.
  check(g_relay[0], "rele' 1 ancora acceso");
  change(R"({"onboard":{"relay1":"thermostat"}})");
  run(3000);
  check(!g_relay[0] && polled(251, 8) == 0, "acceso come luce non e' termostato acceso");
  change(R"({"onboard":{"relay1":"switch"}})");
  check(!g_relay[0], "tornato on/off: aperto");
  run(3000);
  blackout();
  check(!g_relay[0], "e aperto resta");
  change(R"({"onboard":{"relay1":"off"}})");
  change(R"({"onboard":{"relay1":"thermostat"}})");
  check(onboard.remembers(0), "un termostato nuovo ricorda");

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
