// Verifica sull'host le schermate del display del Cerebro Remote.
//
//   c++ -std=c++17 -I src test/display_host_test.cpp src/display_layout.cpp \
//       -o /tmp/display_test && /tmp/display_test [cartella dove salvare le schermate PBM]

#include <cstdio>
#include <cstring>

#include "display_layout.h"

using namespace display;

static int failures = 0;

static void check(const char *what, bool ok) {
  printf("  %s  %s\n", ok ? "ok    " : "ERRORE", what);
  if (!ok) failures++;
}

static bool pageEmpty(const Canvas &canvas, size_t page) {
  for (uint8_t column : canvas.pages[page]) {
    if (column != 0) return false;
  }
  return true;
}

static void save(const char *folder, const char *name, const Canvas &canvas) {
  if (folder == nullptr) return;
  char path[512];
  snprintf(path, sizeof(path), "%s/%s.pbm", folder, name);
  FILE *file = fopen(path, "w");
  if (file == nullptr) return;
  fprintf(file, "P1\n128 64\n");
  for (size_t y = 0; y < 64; y++) {
    for (size_t x = 0; x < 128; x++) {
      fputs((canvas.pages[y / 8][x] >> (y % 8)) & 1 ? "0 " : "1 ", file);
    }
    fputc('\n', file);
  }
  fclose(file);
}

int main(int argc, char **argv) {
  const char *folder = argc > 1 ? argv[1] : nullptr;
  Canvas canvas;
  View view;
  view.hasTime = true;
  view.date = "24/12";
  view.time = "14:05";
  view.ssid = "Casa Benzina";
  view.ip = "192.168.100.123";
  view.host = "cerebro.local";
  view.zigbee = true;
  view.zigbeeState = "ready";
  view.devices = 7;
  view.hasMains = true;
  view.hasTemperature = true;
  view.temperature = 22.9f;
  draw(view, canvas);
  save(folder, "1-in-rete", canvas);
  check("in rete: IP su due righe", !pageEmpty(canvas, 2) && !pageEmpty(canvas, 3));

  Canvas other;
  view.ip = "192.168.100.124";
  draw(view, other);
  bool onlyIp = true;
  for (size_t page = 0; page < PAGES; page++) {
    const bool same = memcmp(canvas.pages[page], other.pages[page], WIDTH) == 0;
    if (same == (page == 2 || page == 3)) onlyIp = false;
  }
  check("cambia l'IP: si riscrivono solo le sue righe", onlyIp);

  {
    // Il pairing: in ascolto, trovato, riconosciuto con l'indirizzo, non riconosciuto.
    View pairing = view;
    pairing.pairing = true;
    pairing.pairingLeft = 165;
    Canvas listening, asking, ready, input, unknown, closed, nothing;
    draw(pairing, listening);
    save(folder, "2-pairing", listening);
    pairing.found = Found::Asking;
    draw(pairing, asking);
    save(folder, "3-pairing-trovato", asking);
    pairing.found = Found::Ready;
    pairing.foundName = "Presa 4F2A";
    pairing.foundAddress = 203;
    draw(pairing, ready);
    save(folder, "3b-pairing-indirizzo", ready);
    pairing.foundAddress = 204;
    draw(pairing, other);
    bool only = true;
    for (size_t page = 0; page < PAGES; page++) {
      if (page < 3 || page > 6) only = only && memcmp(ready.pages[page], other.pages[page], WIDTH) == 0;
    }
    check("pairing: l'indirizzo assegnato, in grande", only && memcmp(&ready, &other, sizeof(ready)) != 0 && !pageEmpty(ready, 1));
    pairing.foundAddress = 0;
    pairing.foundName = "Pulsante 1B07";
    draw(pairing, input);
    save(folder, "3c-pairing-pulsante", input);
    pairing.found = Found::Unknown;
    pairing.foundName = "TS0601";
    draw(pairing, unknown);
    save(folder, "3d-pairing-non-riconosciuto", unknown);
    pairing.found = Found::Ready;
    pairing.foundName = "Tapparella cucina è lunga";
    pairing.foundAddress = 254;
    pairing.pairingLeft = 0;
    draw(pairing, closed);
    save(folder, "3e-pairing-chiuso", closed);
    pairing.found = Found::None;
    draw(pairing, nothing);
    save(folder, "3f-pairing-niente", nothing);
    const Canvas *all[] = {&listening, &asking, &ready, &input, &unknown, &closed, &nothing};
    bool distinct = true;
    for (size_t a = 0; a < 7; a++) {
      for (size_t b = a + 1; b < 7; b++) distinct = distinct && memcmp(all[a], all[b], sizeof(Canvas)) != 0;
    }
    check("pairing: ogni momento ha la sua schermata", distinct);
    pairing.countdown = 7;
    pairing.countdownToPairing = true;
    draw(pairing, canvas);
    save(folder, "12-conto-pairing", canvas);
    pairing.countdownToPairing = false;
    draw(pairing, other);
    check("il conto del pairing non si confonde con quello del riavvio", memcmp(&canvas, &other, sizeof(canvas)) != 0);
  }

  View setup;
  setup.hotspot = true;
  setup.ssid = "Cerebro-FEB0";
  setup.password = "cerebro1234";
  setup.ip = "192.168.4.1";
  setup.hasMains = true;
  setup.battery = true;
  setup.hasTemperature = true;
  setup.temperature = -3.5f;
  setup.zigbee = true;
  draw(setup, canvas);
  save(folder, "4-hotspot", canvas);
  bool full = true;
  for (size_t page : {1, 2, 3, 4, 5, 6, 7}) full = full && !pageEmpty(canvas, page);
  check("hotspot: rete, password e indirizzo", full);

  View offline;
  offline.zigbee = true;
  offline.zigbeeState = "offline";
  offline.ssid = "Una rete dal nome davvero lunghissimo";
  offline.host = "cerebro.local";
  draw(offline, canvas);
  save(folder, "5-senza-rete", canvas);
  offline.tick = 1;
  draw(offline, other);
  check("nome lungo: scorre a pezzi", memcmp(canvas.pages[1], other.pages[1], WIDTH) != 0);

  View thermostat = view;
  thermostat.battery = false;
  thermostat.screen = Screen::Thermostat;
  thermostat.name = "Soggiorno";
  thermostat.hasRoom = true;
  thermostat.room = 21.3f;
  thermostat.setpoint = 20.5f;
  thermostat.running = true;
  draw(thermostat, canvas);
  save(folder, "6-termostato", canvas);
  bool drawn = true;
  for (size_t page : {0, 1, 2, 3, 4, 5, 6, 7}) drawn = drawn && !pageEmpty(canvas, page);
  check("termostato: temperatura, setpoint e stato", drawn);
  {
    // Temperatura nascosta: niente setpoint ne' - e +, solo acceso o spento.
    View locked = thermostat;
    locked.locked = true;
    Canvas on, off, other;
    draw(locked, on);
    save(folder, "termostato-nascosto", on);
    locked.setpoint = 28;
    draw(locked, other);
    check("temperatura nascosta: il setpoint non si vede", memcmp(&on, &other, sizeof(on)) == 0 && memcmp(&on, &canvas, sizeof(on)) != 0);
    locked.on = false;
    draw(locked, off);
    check("temperatura nascosta: acceso e spento si distinguono", memcmp(&on, &off, sizeof(on)) != 0 && !pageEmpty(off, 5));
  }
  {
    // Fiamma, fiocco di neve o niente: cambia solo il riquadro sopra il +.
    View other = thermostat;
    Canvas flame = canvas, snow, idle;
    other.cooling = true;
    draw(other, snow);
    save(folder, "6b-raffresca", snow);
    other.running = false;
    draw(other, idle);
    save(folder, "6c-in-pausa", idle);
    bool blank = true, only = true;
    for (size_t page = 0; page < PAGES; page++) {
      for (size_t x = 0; x < WIDTH; x++) {
        const bool box = (page == 2 || page == 3) && x >= 112;
        if (box) blank = blank && idle.pages[page][x] == 0;
        else only = only && idle.pages[page][x] == flame.pages[page][x] && idle.pages[page][x] == snow.pages[page][x];
      }
    }
    check("fiamma e fiocco accanto alla temperatura, in pausa niente", blank && only && memcmp(&flame, &snow, sizeof(flame)) != 0);

    // Le pagine: pallini a destra, l'indirizzo intero a sinistra.
    other = thermostat;
    other.pages = 2;
    Canvas first, second;
    draw(other, first);
    save(folder, "6d-pagina-1-di-2", first);
    other.page = 1;
    draw(other, second);
    bool marks = pageEmpty(flame, 7) == false;
    for (size_t x = 0; x < WIDTH; x++) {
      if (x < 114) marks = marks && first.pages[7][x] == flame.pages[7][x] && first.pages[7][x] == second.pages[7][x];
      else marks = marks && flame.pages[7][x] == 0;
    }
    check("con una pagina sola nessun indicatore, con due si distinguono", marks && memcmp(&first, &second, sizeof(first)) != 0);
    other.ip = "192.168.100.123";
    other.pages = 6;
    draw(other, first);
    save(folder, "6e-sei-pagine", first);
    bool gap = true;
    for (size_t x = 82; x < 86; x++) gap = gap && first.pages[7][x] == 0;
    check("l'indirizzo piu' lungo e sei pagine ci stanno", gap);
    other.pages = 12;
    draw(other, first);
    save(folder, "6f-dodici-pagine", first);
  }
  {
    // Presa, sonda e informazioni: le altre pagine.
    View plug = thermostat;
    plug.screen = Screen::Switch;
    plug.name = "Presa lampada";
    plug.pages = 4;
    plug.page = 1;
    Canvas on, off, unknown, probe, info, next;
    draw(plug, on);
    save(folder, "13-presa-accesa", on);
    plug.on = false;
    draw(plug, off);
    save(folder, "13b-presa-spenta", off);
    plug.known = false;
    plug.reachable = false;
    draw(plug, unknown);
    save(folder, "13c-presa-scollegata", unknown);
    check("presa: accesa, spenta e non collegata si distinguono",
          memcmp(&on, &off, sizeof(on)) != 0 && memcmp(&off, &unknown, sizeof(on)) != 0 && !pageEmpty(on, 2) && !pageEmpty(off, 2));

    View sensor = thermostat;
    sensor.screen = Screen::Probe;
    sensor.name = "Sonda esterna";
    sensor.room = -10.5f;
    sensor.pages = 4;
    sensor.page = 2;
    draw(sensor, probe);
    save(folder, "14-sonda", probe);
    sensor.setpoint = 28;
    sensor.on = false;
    draw(sensor, next);
    check("sonda: solo la temperatura", memcmp(&probe, &next, sizeof(probe)) == 0 && !pageEmpty(probe, 2));

    View details = view;
    details.screen = Screen::Info;
    details.pages = 4;
    details.page = 3;
    details.cloud = "paired";
    details.cloudCode = "ESP-05FEB0";
    details.firmware = "0.9.6";
    draw(details, info);
    save(folder, "15-informazioni", info);
    bool lines = true;
    for (size_t page = 0; page < PAGES; page++) lines = lines && !pageEmpty(info, page);
    details.missing = 1;
    draw(details, next);
    for (size_t page = 0; page < PAGES; page++) {
      lines = lines && (memcmp(info.pages[page], next.pages[page], WIDTH) != 0) == (page == 5);
    }
    check("informazioni: una riga per cosa", lines);
    details.cloud = "pending";
    details.hotspot = true;
    details.ssid = "Cerebro-FEB0";
    details.password = "cerebro1234";
    details.ip = "192.168.4.1";
    details.battery = true;
    draw(details, info);
    save(folder, "15b-informazioni-hotspot", info);
    details.tick = 1;
    draw(details, next);
    save(folder, "15c-informazioni-codice", next);
    check("da aggiungere al portale: si alterna il codice", memcmp(info.pages[4], next.pages[4], WIDTH) != 0);
  }
  thermostat.name = "Termostato camera da letto";
  thermostat.room = -8.6f;
  thermostat.pending = true;
  thermostat.setpoint = 23;
  thermostat.battery = true;
  draw(thermostat, canvas);
  save(folder, "7-termostato-regolazione", canvas);
  thermostat.pending = false;
  thermostat.on = false;
  thermostat.room = 17.8f;
  draw(thermostat, canvas);
  save(folder, "8-termostato-spento", canvas);
  thermostat.tick = 1;
  draw(thermostat, canvas);
  save(folder, "8b-nome-lungo", canvas);
  thermostat.tick = 0;
  thermostat.on = true;
  thermostat.hasRoom = false;
  thermostat.reachable = false;
  draw(thermostat, canvas);
  save(folder, "9-termostato-scollegato", canvas);
  thermostat.pairing = view.pairing = true;
  thermostat.pairingLeft = view.pairingLeft = 100;
  draw(thermostat, canvas);
  view.battery = true;
  draw(view, other);
  check("durante il pairing vince la schermata Zigbee", memcmp(&canvas, &other, sizeof(canvas)) == 0);

  // Riavvio coi tre tasti: il conto alla rovescia copre qualunque schermata.
  thermostat.countdown = 10;
  draw(thermostat, canvas);
  save(folder, "10-riavvio-10", canvas);
  bool filled = true;
  for (size_t page = 0; page < PAGES; page++) filled = filled && !pageEmpty(canvas, page);
  view.countdown = 10;
  draw(view, other);
  check("conto alla rovescia sopra ogni schermata", filled && memcmp(&canvas, &other, sizeof(canvas)) == 0);
  for (int second = 9; second >= 0; second--) {
    view.countdown = second;
    draw(view, canvas);
    if (second == 7 || second == 1 || second == 0) save(folder, ("11-riavvio-" + std::to_string(second)).c_str(), canvas);
    if (memcmp(&canvas, &other, sizeof(canvas)) == 0) filled = false;
    other = canvas;
  }
  check("ogni secondo cambia", filled && pageEmpty(canvas, 7));
  view.countdown = -1;

  check("accenti", plain("Perché Ü €") == "Perche U ?");

  // Testi impossibili: non si deve scrivere fuori dallo schermo.
  View wild;
  wild.hasTime = true;
  wild.date = std::string(300, 'X');
  wild.time = std::string(300, 'Y');
  wild.ip = std::string(300, '8');
  wild.host = std::string(300, 'h');
  wild.zigbee = true;
  wild.zigbeeState = "ready";
  wild.devices = 4000000000u;
  wild.pairingLeft = 4000000000u;
  wild.foundName = "\xC3";
  wild.foundAddress = 4000000000u;
  wild.hasTemperature = true;
  wild.temperature = -12345.6f;
  wild.name = std::string(300, '\xC3');
  wild.hasRoom = true;
  for (unsigned tick = 0; tick < 240; tick++) {
    wild.tick = tick;
    wild.screen = static_cast<Screen>(tick / 10 % 5);
    wild.known = tick % 4;
    wild.cloud = tick % 2 ? "pending" : std::string(300, 'c');
    wild.cloudCode = wild.firmware = wild.password = std::string(300, 'k');
    wild.missing = tick % 3 ? 4000000000u : 1;
    wild.room = tick % 3 ? 99.9f : -99.9f;
    wild.setpoint = tick % 2 ? 1e30f : -1e30f;
    wild.hotspot = tick % 2;
    wild.running = tick % 5;
    wild.page = tick % 7 ? tick : 4000000000u;
    wild.pages = tick % 3 ? tick / 4 : 4000000000u;
    wild.pairing = tick < 80;
    wild.found = static_cast<Found>(tick % 4);
    if (tick > 20) wild.pairingLeft = 0;
    draw(wild, canvas);
  }
  check("valori fuori misura", true);

  printf("%s\n", failures == 0 ? "tutto bene" : "ci sono errori");
  return failures == 0 ? 0 : 1;
}
