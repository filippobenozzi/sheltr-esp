// Rele' e sonda a bordo sul computer: comandi, polling e regolazione (src/onboard_unit.h).
//   c++ -std=c++17 -I src test/onboard_host_test.cpp -o /tmp/onboard_test && /tmp/onboard_test
#include <cstdio>

#include "onboard_unit.h"
#include "version.h"

using onboard::Reading;
using onboard::startFrom;
using onboard::Unit;

static int g_checks = 0;
static int g_errors = 0;

static void check(const char *what, bool ok) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("  ERRORE: %s\n", what);
}

static Reading at(int tenths) {
  Reading out;
  out.valid = true;
  out.tenths = tenths;
  return out;
}

static bool send(Unit &unit, uint8_t code, uint8_t g1, uint8_t g2 = 0) {
  const uint8_t g[10] = {g1, g2};
  return unit.command(code, g);
}

static void onOff() {
  Unit unit;
  uint8_t g[10];
  check("non usato: non risponde", !unit.poll(at(200), g) && !send(unit, 0x51, 0x41));
  unit.setMode(Unit::Mode::Switch, Unit::Memory());
  check("parte spento", !unit.relay());
  check("acceso", send(unit, 0x51, 0x41) && unit.relay());
  check("polling: 1IO, uscita 1, senza bisogno della sonda",
        unit.poll(Reading(), g) && (g[0] & 0x0F) == 3 && (g[0] >> 4) == 3 && g[1] == 1 && g[2] == 0xFF);
  check("spento", send(unit, 0x51, 0x53) && !unit.relay());
  check("scambio", send(unit, 0x51, 0x55) && unit.relay() && send(unit, 0x51, 0x54) && !unit.relay());
  check("tutti i rele' della scheda", send(unit, 0x57, 0x41) && unit.relay() && send(unit, 0x57, 0x53) && !unit.relay());
  check("ha un canale solo, e non e' un termostato",
        !send(unit, 0x52, 0x41) && !send(unit, 0x5A, 21, 0) && !send(unit, 0x6B, 1) && !send(unit, 0x51, 0x00) && !unit.relay());
  check("la temperatura non lo muove", !unit.regulate(at(50), 3, 1000) && !unit.relay());
  check("da ricordare", !unit.memory().on && send(unit, 0x51, 0x41) && unit.memory().on);
  Unit again;
  again.setMode(Unit::Mode::Switch, startFrom(Unit::Mode::Switch, unit.memory(), true));
  check("riparte acceso", again.relay());
  again.setMode(Unit::Mode::Switch, startFrom(Unit::Mode::Switch, unit.memory(), false));
  check("o spento, se non deve ricordare", !again.relay());
}

static void winter() {
  Unit unit;
  uint8_t g[10];
  uint32_t now = 1000;
  unit.setMode(Unit::Mode::Thermostat, Unit::Memory());
  check("mai impostato: spento", !unit.regulate(at(100), 3, now) && !unit.relay());
  check("spento: setpoint 0", unit.poll(at(195), g) && (g[0] & 0x0F) == 8 && g[4] == 19 && g[5] == 5 && g[6] == 0x2B && g[8] == 0);

  check("setpoint a mezzi gradi", send(unit, 0x5A, 21, 5) && unit.memory().on && unit.memory().setpoint == 215);
  check("sotto: scalda subito", unit.regulate(at(195), 3, now) && unit.relay());
  check("polling: rele' chiuso, 21,5", unit.poll(at(195), g) && g[1] == 1 && g[8] == 21 && g[9] == 5);
  now += 120000;
  check("continua fino al setpoint", !unit.regulate(at(214), 3, now) && unit.relay());
  check("raggiunto: si ferma", unit.regulate(at(215), 3, now) && !unit.relay());
  now += 120000;
  check("dentro il differenziale: fermo", !unit.regulate(at(213), 3, now) && !unit.relay());
  check("oltre il differenziale: riparte", unit.regulate(at(212), 3, now) && unit.relay());

  // Uno scatto automatico al minuto, ma un comando agisce subito.
  now += 5000;
  check("troppo presto per fermarsi", !unit.regulate(at(216), 3, now) && unit.relay());
  check("abbassato a mano: si ferma subito", send(unit, 0x5A, 18, 0) && unit.regulate(at(216), 3, now) && !unit.relay());
  check("rialzato a mano: riparte subito", send(unit, 0x5A, 23, 0) && unit.regulate(at(216), 3, now + 10) && unit.relay());

  // Sonda staccata o termostato spento: il rele' si apre senza aspettare.
  now += 20;
  check("senza sonda si apre", unit.regulate(Reading(), 3, now) && !unit.relay());
  check("senza sonda non risponde al polling", !unit.poll(Reading(), g));
  now += 100;
  check("sonda tornata: aspetta il minuto", !unit.regulate(at(200), 3, now) && !unit.relay());
  now += 60000;
  check("poi riprende", unit.regulate(at(200), 3, now) && unit.relay());
  check("spento", send(unit, 0x5A, 0, 0) && !unit.memory().on && unit.memory().setpoint == 230);
  check("spento: si apre subito", unit.regulate(at(100), 3, now + 1) && !unit.relay());

  check("limiti", send(unit, 0x5A, 2, 0) && unit.memory().setpoint == 50 && send(unit, 0x5A, 99, 9) && unit.memory().setpoint == 300);
}

static void summer() {
  Unit unit;
  uint8_t g[10];
  uint32_t now = 5000;
  Unit::Memory memory;
  memory.on = true;
  memory.setpoint = 250;
  memory.summer = true;
  unit.setMode(Unit::Mode::Thermostat, memory);
  check("ricorda dopo un riavvio", unit.memory().on && unit.memory().summer && !unit.relay());
  check("caldo: raffresca", unit.regulate(at(262), 3, now) && unit.relay());
  check("polling: la stagione nel bit 4", unit.poll(at(262), g) && g[8] == 25 && g[9] == 0x10);
  now += 120000;
  check("raggiunto: si ferma", unit.regulate(at(250), 3, now) && !unit.relay());
  now += 120000;
  check("freddo: fermo", !unit.regulate(at(180), 3, now) && !unit.relay());
  check("inverno: ora scalda", send(unit, 0x6B, 0) && !unit.memory().summer && unit.regulate(at(180), 3, now) && unit.relay());
  check("stagione inesistente", !send(unit, 0x6B, 7));
  memory.setpoint = 9999;
  unit.setMode(Unit::Mode::Thermostat, memory);
  check("memoria rovinata: valore di fabbrica", unit.memory().setpoint == 210);
}

static void probe() {
  Unit unit;
  uint8_t g[10];
  unit.setMode(Unit::Mode::Probe, Unit::Memory());
  check("sonda: solo temperatura", unit.poll(at(-35), g) && g[4] == 3 && g[5] == 5 && g[6] == 0x2D && g[1] == 0 && g[8] == 0 && g[9] == 0);
  check("sonda: niente comandi", !send(unit, 0x5A, 21, 0) && !send(unit, 0x51, 0x41) && !unit.regulate(at(0), 3, 99));
}

static void versions() {
  using version::newer;
  check("piu' nuova", newer("0.8.0", "0.7.1") && newer("0.7.10", "0.7.9") && newer("1.0.0", "0.99.99"));
  check("uguale o piu' vecchia", !newer("0.8.0", "0.8.0") && !newer("0.8.0+abc", "v0.8.0-build.32") && !newer("0.7.9", "0.8.0"));
  check("testo senza senso", !newer("", "0.1.0") && !newer("ultima", "0.1.0"));
}

int main() {
  onOff();
  winter();
  summer();
  probe();
  versions();
  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
