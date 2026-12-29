#pragma once

// Impaginazione del display 128x64 del Cerebro Remote: da cosa c'e' da dire ai pixel.
// Non dipende da Arduino, cosi' le schermate si possono guardare e verificare sull'host
// (test/display_host_test.cpp).

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace display {

constexpr size_t PAGES = 8;     // righe di 8 pixel
constexpr size_t WIDTH = 128;
constexpr size_t COLUMNS = 16;  // caratteri per riga

// Il dispositivo trovato durante il pairing.
enum class Found : uint8_t {
  None,
  Asking,   // si e' collegato, gli si sta chiedendo che cos'e'
  Ready,    // riconosciuto: ha nome e indirizzo
  Unknown,  // non si capisce che cos'e'
};

enum class Screen : uint8_t {
  Network,     // rete, password e indirizzo in grande: quella di sempre, senza pagine
  Thermostat,  // le altre sono le pagine scelte in Configurazione
  Switch,      // presa, luce o rele': acceso o spento
  Probe,       // sonda: solo la temperatura
  Info,        // rete, portale, Zigbee, corrente e versione, tutto insieme
};

struct View {
  Screen screen = Screen::Network;

  bool hasTime = false;
  std::string date;  // "24/12"
  std::string time;  // "14:05"

  bool hotspot = false;  // configurazione via WiFi: si mostrano rete e password
  std::string ssid;      // hotspot, oppure rete a cui si e' collegati
  std::string password;
  std::string ip;        // vuoto = non collegato
  std::string host;      // "cerebro.local"

  bool zigbee = false;
  std::string zigbeeState;  // ready | starting | failed | offline
  unsigned devices = 0;
  unsigned missing = 0;     // quanti di questi non sono raggiungibili

  std::string cloud;      // portale: off | connecting | pending | paired | denied
  std::string cloudCode;  // il codice da scrivere nel portale per aggiungerlo a una casa
  std::string firmware;

  bool pairing = false;      // si mostra il pairing: rete aperta, o quello che si e' trovato
  unsigned pairingLeft = 0;  // secondi; 0 = rete richiusa
  Found found = Found::None;
  std::string foundName;     // nome, oppure modello se non e' stato riconosciuto
  unsigned foundAddress = 0;  // 0 = tasti e sensori, che non ne usano uno

  bool hasMains = false;
  bool battery = false;     // mancano i 12 V dell'alimentatore
  bool hasBattery = true;   // senza batteria montata la corrente arriva dalla USB
  bool hasTemperature = false;
  float temperature = 0;

  // Le pagine: prendono il posto della schermata con rete e indirizzo.
  std::string name;
  bool reachable = true;
  bool hasRoom = false;
  float room = 0;  // temperatura misurata
  float setpoint = 21;
  bool locked = false;  // la temperatura scelta non si mostra e non si cambia
  bool on = true;
  bool known = true;     // presa: false = non ha ancora detto se e' accesa
  bool running = false;  // sta scaldando (o raffrescando)
  bool cooling = false;
  bool pending = false;  // regolazione fatta coi tasti, non ancora mandata
  bool sending = false;
  bool failed = false;
  unsigned page = 0;   // quale pagina si guarda
  unsigned pages = 1;

  int countdown = -1;  // secondi che mancano, prende tutto lo schermo; -1 = nessun conto
  bool countdownToPairing = false;  // al pairing (tasto centrale) invece che al riavvio (tutti e tre)

  unsigned tick = 0;  // avanza di uno ogni 3 s: scorre i testi troppo lunghi
};

struct Canvas {
  uint8_t pages[PAGES][WIDTH];
};

void draw(const View &view, Canvas &out);

// Testo mostrabile: le lettere accentate perdono l'accento, il resto diventa '?'.
std::string plain(const std::string &utf8);

}  // namespace display
