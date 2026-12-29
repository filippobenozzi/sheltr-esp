// Verifica sull'host la logica dei tasti sotto il display e dell'avviso di corrente.
//
//   c++ -std=c++17 -I src test/panel_host_test.cpp -o /tmp/panel_test && /tmp/panel_test

#include <cstdio>
#include <functional>
#include <string>

#include "pairing_screen.h"
#include "panel_controls.h"
#include "power_watch.h"
#include "restart_chord.h"

using panel::Controls;

static int failures = 0;

static void check(const char *what, bool ok) {
  printf("  %s  %s\n", ok ? "ok    " : "ERRORE", what);
  if (!ok) failures++;
}

// Un termostato finto: 21 gradi, acceso, che esegue gli ordini.
struct Bench {
  Controls controls;
  Controls::Raw raw;
  uint32_t now = 1000;
  bool on = true;
  float setpoint = 21.0f;
  int orders = 0;
  int turns = 0;
  int page = 0;  // dove si arriva, contando avanti e indietro
  int pairs = 0;
  int closes = 0;
  std::string shown;  // le cifre del conto alla rovescia
  int digit = -1;
  Controls::Order last;

  void run(uint32_t ms) {
    for (const uint32_t end = now + ms; now != end; now++) {
      controls.update(raw, on, setpoint, now);
      const int turn = controls.takeTurn();
      turns += turn != 0;
      page += turn;
      if (controls.takePair()) pairs++;
      if (controls.takeClose()) closes++;
      const int left = controls.countdown(now);
      if (left >= 0 && left != digit) shown += std::to_string(left) + " ";
      digit = left;
      const Controls::Order order = controls.take();
      if (!order.ready) continue;
      orders++;
      last = order;
      if (order.power >= 0) on = order.power == 1;
      if (order.hasSetpoint) {
        setpoint = order.setpoint;
        on = true;
      }
    }
  }
  void tap(bool Controls::Raw::*key, uint32_t ms = 80) {
    raw.*key = true;
    run(ms);
    raw.*key = false;
    run(80);
  }
};

int main() {
  {
    Bench bench;
    for (int i = 0; i < 6; i++) bench.tap(&Controls::Raw::plus);
    const bool shown = bench.controls.pending() && bench.controls.pendingSetpoint() == 24.0f && bench.orders == 0;
    bench.run(2500);
    const bool waiting = bench.orders == 0;
    bench.run(1000);
    check("sei pressioni di +: un comando solo dopo tre secondi",
          shown && waiting && bench.orders == 1 && bench.setpoint == 24.0f && bench.last.power == -1);
    bench.run(5000);
    check("il comando non si ripete", bench.orders == 1 && !bench.controls.pending());
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::minus);
    bench.run(2000);
    bench.tap(&Controls::Raw::minus);
    bench.run(2000);
    const bool restarted = bench.orders == 0;
    bench.run(1500);
    check("ogni pressione fa ripartire l'attesa", restarted && bench.orders == 1 && bench.setpoint == 20.0f);
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::minus, 8000);
    const float held = bench.controls.pendingSetpoint();
    check("tenendo premuto - si scorre e ci si ferma a 5", held == 5.0f && bench.orders == 0);
    bench.run(3500);
    check("il valore parte al rilascio", bench.orders == 1 && bench.setpoint == 5.0f);
    bench.setpoint = 29.5f;
    bench.tap(&Controls::Raw::plus, 3000);
    check("in alto ci si ferma a 30", bench.controls.pendingSetpoint() == 30.0f);
  }
  {
    Bench bench;
    bench.setpoint = 20.3f;  // un termostato che non lavora a mezzi gradi
    bench.tap(&Controls::Raw::plus);
    check("si riallinea al mezzo grado", bench.controls.pendingSetpoint() == 21.0f);
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::power);
    const bool off = bench.orders == 1 && bench.last.power == 0 && !bench.last.hasSetpoint && !bench.on;
    bench.tap(&Controls::Raw::power);
    check("il tasto centrale spegne e riaccende", off && bench.orders == 2 && bench.last.power == 1 && bench.on);
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::plus);
    bench.tap(&Controls::Raw::power);
    bench.run(5000);
    check("spegnere annulla la regolazione in attesa", bench.orders == 1 && !bench.on && bench.setpoint == 21.0f);
    bench.tap(&Controls::Raw::plus);
    bench.tap(&Controls::Raw::power);
    bench.run(5000);
    check("accendere la usa subito", bench.orders == 2 && bench.on && bench.setpoint == 21.5f && bench.last.hasSetpoint);
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::power, 1500);
    const bool info = bench.controls.info(bench.now) && bench.orders == 0 && bench.on;
    bench.tap(&Controls::Raw::plus);
    const bool closed = !bench.controls.info(bench.now) && !bench.controls.pending();
    check("pressione lunga: indirizzo, senza spegnere; il tocco dopo chiude soltanto", info && closed);
    bench.tap(&Controls::Raw::plus);
    check("poi i tasti tornano a comandare", bench.controls.pending());
    bench.tap(&Controls::Raw::power, 1500);
    bench.tap(&Controls::Raw::power);
    check("anche il tasto centrale chiude soltanto", !bench.controls.info(bench.now) && bench.on);
    bench.tap(&Controls::Raw::power, 1500);
    bench.run(16000);
    check("la schermata si richiude da sola", !bench.controls.info(bench.now) && bench.on);
  }
  // Tenendo premuto il tasto centrale: conto da 10 a 0 e pairing Zigbee.
  {
    Bench bench;
    bench.raw.pairing = true;
    bench.raw.power = true;
    bench.run(900);
    const bool quiet = bench.shown.empty();
    bench.run(10500);
    const bool almost = bench.pairs == 0 && bench.shown == "10 9 8 7 6 5 4 3 2 1 0 ";
    bench.run(300);
    check("tasto centrale: conto da 10 a 0 e pairing", quiet && almost && bench.pairs == 1 && bench.controls.countdown(bench.now) == -1);
    bench.raw.covered = true;  // il display mostra il pairing
    bench.raw.pairing = false;
    bench.run(30000);
    bench.raw.power = false;
    bench.run(200);
    check("lasciandolo il pairing resta aperto e il termostato acceso",
          bench.pairs == 1 && bench.closes == 0 && bench.orders == 0 && bench.on && !bench.controls.info(bench.now));
    bench.tap(&Controls::Raw::plus, 2000);
    bench.tap(&Controls::Raw::minus);
    bench.raw.plus = bench.raw.minus = true;
    bench.run(300);
    bench.raw.plus = bench.raw.minus = false;
    bench.run(4000);
    check("sul pairing - e + non toccano il termostato nascosto", bench.orders == 0 && bench.turns == 0 && !bench.controls.pending());
    bench.tap(&Controls::Raw::power);
    check("un tocco al centro lo chiude soltanto", bench.closes == 1 && bench.orders == 0 && bench.on);
    bench.raw.covered = false;
    bench.raw.pairing = true;
    bench.tap(&Controls::Raw::power);
    check("poi torna a spegnere", bench.orders == 1 && !bench.on);
  }
  {
    Bench bench;
    bench.raw.pairing = true;
    bench.tap(&Controls::Raw::power, 6000);
    check("lasciato prima dello zero: rete e indirizzo, niente pairing",
          bench.pairs == 0 && bench.orders == 0 && bench.on && bench.controls.info(bench.now) && bench.shown == "10 9 8 7 6 ");
    bench.run(20000);
    bench.tap(&Controls::Raw::power, 700);
    check("una pressione normale non fa partire il conto", bench.orders == 1 && bench.shown == "10 9 8 7 6 ");
    bench.raw.pairing = false;  // il coordinatore non c'e'
    bench.tap(&Controls::Raw::power, 20000);
    check("senza rete Zigbee si vede subito l'indirizzo", bench.pairs == 0 && bench.shown == "10 9 8 7 6 " && bench.orders == 1);
  }
  {
    Bench bench;
    bench.raw.covered = true;
    bench.raw.power = true;
    bench.run(20000);
    bench.raw.power = false;
    bench.run(200);
    check("tenuto premuto sul pairing: chiude una volta, nessun conto", bench.closes == 1 && bench.pairs == 0 && bench.shown.empty());
  }
  {
    Bench bench;
    bench.now = 0xFFFFFFFFu - 5000;
    bench.raw.pairing = true;
    bench.raw.power = true;
    bench.run(11700);
    check("pairing a cavallo dell'azzeramento di millis()", bench.pairs == 1 && bench.shown == "10 9 8 7 6 5 4 3 2 1 0 ");
  }
  {
    // Quanto resta a schermo il pairing.
    using panel::PairingScreen;
    PairingScreen screen;
    uint32_t now = 1000;
    screen.update(0, 0, now);
    const bool before = !screen.visible();
    screen.update(180, 0, now);
    const bool open = screen.visible();
    screen.update(0, 0, now += 180000);
    screen.update(0, 0, now += 4000);
    const bool nothing = screen.visible();
    screen.update(0, 0, now += 1500);
    check("pairing: si vede finche' e' aperto, poi poco se non c'e' niente", before && open && nothing && !screen.visible());

    screen.update(180, 0, now += 1000);
    screen.update(120, 5, now += 60000);
    screen.update(0, 5, now += 120000);
    screen.update(0, 5, now += 59000);
    const bool still = screen.visible();
    screen.update(0, 5, now += 1500);
    check("con un dispositivo trovato resta il tempo di leggere", still && !screen.visible());

    screen.update(1, 5, now += 1000);
    screen.update(0, 5, now += 1000);
    screen.update(0, 9, now += 50000);  // riconosciuto dopo la chiusura
    screen.update(0, 9, now += 50000);
    const bool longer = screen.visible();
    screen.update(0, 9, now += 11000);
    check("riconosciuto a rete chiusa: il tempo riparte", longer && !screen.visible());

    screen.update(180, 0, now += 1000);
    screen.dismiss();
    screen.update(0, 0, now += 10);
    check("chiuso col tasto non torna", !screen.visible());
    screen.update(0, 77, now += 10);
    check("ne' per una novita' arrivata dopo", !screen.visible());
  }
  {
    Bench bench;
    for (int i = 0; i < 40; i++) {  // rimbalzi piu' corti del filtro
      bench.raw.plus = i % 2;
      bench.run(7);
    }
    bench.raw.plus = false;
    bench.run(100);
    check("i rimbalzi non contano", !bench.controls.pending());
  }
  {
    Bench bench;
    bench.raw.plus = bench.raw.minus = true;
    bench.run(5000);
    bench.raw.plus = bench.raw.minus = false;
    bench.run(5000);
    check("- e + insieme: una pagina, la temperatura non cambia", bench.turns == 1 && bench.orders == 0 && !bench.controls.pending());
  }
  for (const uint32_t gap : {1u, 40u, 200u, 500u}) {
    // Nessuno preme due tasti nello stesso istante: quello che arriva prima non deve contare.
    for (const auto first : {&Controls::Raw::minus, &Controls::Raw::plus}) {
      Bench bench;
      const auto second = first == &Controls::Raw::minus ? &Controls::Raw::plus : &Controls::Raw::minus;
      bench.raw.*first = true;
      bench.run(gap);
      bench.raw.*second = true;
      bench.run(300);
      bench.raw.*first = false;
      bench.run(gap);
      bench.raw.*second = false;
      bench.run(5000);
      check(("due tasti a " + std::to_string(gap) + " ms: solo la pagina").c_str(), bench.turns == 1 && bench.orders == 0);
    }
  }
  {
    Bench bench;
    bench.tap(&Controls::Raw::plus);
    bench.tap(&Controls::Raw::plus);
    bench.raw.plus = true;
    bench.run(60);
    bench.raw.minus = true;
    bench.run(200);
    check("una regolazione gia' in attesa resta quella", bench.turns == 1 && bench.controls.pending() && bench.controls.pendingSetpoint() == 22.0f);
    bench.controls.sendNow();
    bench.run(5000);
    check("e cambiando pagina parte subito, una volta", bench.orders == 1 && bench.setpoint == 22.0f);
    bench.raw = Controls::Raw();
    bench.run(100);
    bench.tap(&Controls::Raw::plus);
    bench.run(100);
    bench.raw.plus = bench.raw.minus = true;
    bench.run(100);
    check("un tocco di prima non si annulla", bench.turns == 2 && bench.controls.pendingSetpoint() == 22.5f && bench.controls.pending());
  }
  {
    Bench bench;
    bench.raw.minus = bench.raw.plus = true;
    bench.run(200);
    bench.raw.plus = false;
    bench.run(200);
    for (int i = 0; i < 3; i++) bench.tap(&Controls::Raw::plus, 150);
    check("tenendone uno, ogni tocco dell'altro passa una pagina", bench.turns == 4 && !bench.controls.pending());
    bench.raw.minus = false;
    bench.run(200);
    bench.tap(&Controls::Raw::minus);
    check("lasciati, tornano a regolare", bench.turns == 4 && bench.controls.pendingSetpoint() == 20.5f);
  }
  {
    Bench bench;
    bench.raw.plus = true;
    bench.run(2000);
    bench.raw.minus = true;
    bench.run(2000);
    check("scorrendo con + il - non cambia pagina", bench.turns == 0 && bench.controls.pending());
  }
  {
    // Niente da regolare: prese, sonde, informazioni, o temperatura nascosta.
    Bench bench;
    bench.raw.locked = true;
    bench.raw.plus = true;
    bench.run(400);
    const bool waits = bench.turns == 0;  // potrebbe essere l'inizio dei due insieme
    bench.raw.plus = false;
    bench.run(100);
    const bool forward = bench.page == 1;
    bench.tap(&Controls::Raw::plus, 3000);
    const bool once = bench.page == 2;
    for (int i = 0; i < 3; i++) bench.tap(&Controls::Raw::minus);
    check("senza temperatura: + va avanti e - torna indietro, una pagina a tocco",
          waits && forward && once && bench.page == -1 && bench.turns == 5 && !bench.controls.pending() && bench.orders == 0);
    bench.page = 0;
    for (const auto first : {&Controls::Raw::minus, &Controls::Raw::plus}) {
      const auto second = first == &Controls::Raw::minus ? &Controls::Raw::plus : &Controls::Raw::minus;
      bench.raw.*first = true;
      bench.run(200);
      bench.raw.*second = true;
      bench.run(200);
      bench.raw.*first = false;
      bench.run(200);
      bench.raw.*second = false;
      bench.run(200);
    }
    check("i due insieme restano una pagina avanti sola", bench.page == 2 && bench.turns == 7);
    bench.tap(&Controls::Raw::power, 1500);
    const bool info = bench.controls.info(bench.now);
    bench.tap(&Controls::Raw::plus);
    check("con la rete a schermo il primo tocco la chiude soltanto", info && !bench.controls.info(bench.now) && bench.page == 2);
  }
  {
    // Una presa: il tasto centrale accende e spegne, - e + non toccano niente.
    Bench bench;
    bench.raw.locked = true;
    bench.on = false;
    bench.tap(&Controls::Raw::power);
    const bool lit = bench.on && bench.orders == 1 && bench.last.power == 1 && !bench.last.hasSetpoint;
    bench.tap(&Controls::Raw::power);
    check("presa: il tasto centrale accende e spegne", lit && !bench.on && bench.orders == 2 && bench.turns == 0);
    // Sonda e informazioni: non c'e' niente da accendere, ma la pressione lunga resta.
    bench.raw.passive = true;
    bench.tap(&Controls::Raw::power);
    const bool nothing = bench.orders == 2;
    bench.tap(&Controls::Raw::power, 1500);
    const bool info = bench.controls.info(bench.now);
    bench.raw.pairing = true;
    bench.raw.power = true;
    bench.run(11700);
    bench.raw.power = false;
    bench.run(200);
    check("sonda: il centrale non comanda, ma apre rete e pairing", nothing && info && bench.pairs == 1 && bench.orders == 2);
  }
  {
    // Si passa da una presa a un termostato tenendo ancora premuto: non deve cambiare la temperatura.
    Bench bench;
    bench.raw.locked = true;
    bench.raw.minus = true;
    bench.run(100);
    bench.raw.plus = true;
    bench.run(100);
    bench.raw.locked = false;
    bench.run(3000);
    bench.raw.minus = bench.raw.plus = false;
    bench.run(5000);
    check("arrivando su un termostato i tasti ancora premuti non lo regolano", bench.page == 1 && bench.orders == 0 && !bench.controls.pending());
  }
  {
    Bench bench;
    bench.raw.power = true;
    bench.run(100);
    bench.raw.plus = bench.raw.minus = true;
    bench.run(100);
    check("con quello centrale premuto (riavvio) la pagina resta", bench.turns == 0);
  }
  {
    Bench bench;
    bench.now = 0xFFFFFFFFu - 1500;  // il contatore dei millisecondi riparte da zero
    bench.tap(&Controls::Raw::plus);
    bench.run(3500);
    check("a cavallo dell'azzeramento di millis()", bench.orders == 1 && bench.setpoint == 21.5f);
  }

  // I tre tasti insieme per dieci secondi: riavvio.
  using panel::RestartChord;
  struct Three {
    RestartChord chord;
    uint32_t now = 1000;
    int fired = 0;
    std::string shown;  // le cifre viste sul display
    int last = -1;
    void run(bool a, bool b, bool c, uint32_t ms) {
      for (const uint32_t end = now + ms; now != end; now++) {
        const bool done = chord.update(a, b, c, now);
        fired += done;
        const int left = done ? 0 : chord.counting() ? chord.secondsLeft(now) : -1;
        if (left >= 0 && left != last) shown += std::to_string(left) + " ";
        last = left;
      }
    }
  };
  {
    Three keys;
    keys.run(false, false, false, 500);
    keys.run(true, false, false, 300);
    keys.run(true, true, false, 300);
    const bool before = !keys.chord.muted();
    keys.run(true, true, true, 9990);
    const bool almost = keys.fired == 0 && keys.chord.muted();
    keys.run(true, true, true, 20);
    check("tre tasti: conto da 10 a 0 e riavvio", before && almost && keys.fired == 1 && keys.shown == "10 9 8 7 6 5 4 3 2 1 0 ");
    keys.run(true, true, true, 60000);
    check("continuando a tenerli non si riavvia di nuovo", keys.fired == 1 && keys.chord.muted());
    keys.run(false, false, false, 100);
    check("lasciati: i tasti tornano a comandare", !keys.chord.muted());
  }
  {
    Three keys;
    keys.run(false, false, false, 500);
    keys.run(true, true, true, 6000);
    keys.run(true, false, true, 20);
    const bool bounce = keys.chord.counting();
    keys.run(true, true, true, 2000);
    keys.run(true, false, true, 200);
    const bool stopped = !keys.chord.counting() && keys.chord.muted();
    keys.run(true, true, true, 20000);
    check("un tasto lasciato annulla, un rimbalzo no", bounce && stopped && keys.fired == 0);
    keys.run(false, false, false, 200);
    keys.run(true, true, true, 10010);
    check("dopo averli lasciati si puo' rifare", keys.fired == 1);
  }
  {
    Three keys;
    keys.run(true, true, true, 60000);
    check("gia' premuti all'accensione: niente riavvii a ripetizione", keys.fired == 0 && !keys.chord.muted());
    keys.run(false, false, false, 200);
    keys.run(true, false, false, 5000);
    keys.run(true, true, true, 20000);
    check("un tasto tenuto da prima non conta", keys.fired == 0 && !keys.chord.muted());
  }
  {
    Three keys;
    keys.now = 0xFFFFFFFFu - 4000;
    keys.run(false, false, false, 500);
    keys.run(true, true, true, 10010);
    check("riavvio a cavallo dell'azzeramento di millis()", keys.fired == 1);
  }

  using power::Watch;
  const auto feed = [](Watch &watch, bool battery, uint32_t &now, uint32_t ms) {
    Watch::Event seen = Watch::Event::None;
    for (const uint32_t end = now + ms; now < end; now += 50) {
      const Watch::Event event = watch.update(battery, now);
      if (event != Watch::Event::None) seen = event;
    }
    return seen;
  };
  {
    Watch watch;
    uint32_t now = 1000;
    const bool start = feed(watch, true, now, 60000) == Watch::Event::None;
    const bool back = feed(watch, false, now, 60000) == Watch::Event::None;
    check("accesa a batteria (o dalla USB): nessun avviso", start && back);
    const bool flicker = feed(watch, true, now, 4000) == Watch::Event::None && feed(watch, false, now, 60000) == Watch::Event::None;
    check("uno sfarfallio non e' un blackout", flicker);
    const bool lost = feed(watch, true, now, 9000) == Watch::Event::None && feed(watch, true, now, 2000) == Watch::Event::Lost;
    const bool once = feed(watch, true, now, 1789000) == Watch::Event::None;
    const bool restored = feed(watch, false, now, 11000) == Watch::Event::Restored;
    const uint32_t minutes = (watch.durationMs() + 30000) / 60000;
    check("manca, e dopo mezz'ora torna", lost && once && restored && minutes == 30);
  }

  printf("%s\n", failures == 0 ? "tutto bene" : "ci sono errori");
  return failures == 0 ? 0 : 1;
}
