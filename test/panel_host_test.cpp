// Verifica sull'host la logica dei tasti in modalita' termostato e dell'avviso di corrente.
//
//   c++ -std=c++17 -I src test/panel_host_test.cpp -o /tmp/panel_test && /tmp/panel_test

#include <cstdio>
#include <functional>

#include "panel_controls.h"
#include "power_watch.h"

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
  Controls::Order last;

  void run(uint32_t ms) {
    for (const uint32_t end = now + ms; now != end; now++) {
      controls.update(raw, on, setpoint, now);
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
  {
    Bench bench;
    for (int i = 0; i < 40; i++) {  // rimbalzi piu' corti del filtro
      bench.raw.plus = i % 2;
      bench.run(7);
    }
    bench.raw.plus = false;
    bench.run(100);
    check("i rimbalzi non contano", !bench.controls.pending());
    bench.raw.plus = bench.raw.minus = true;
    bench.run(2000);
    check("- e + insieme non fanno niente", !bench.controls.pending());
  }
  {
    Bench bench;
    bench.now = 0xFFFFFFFFu - 1500;  // il contatore dei millisecondi riparte da zero
    bench.tap(&Controls::Raw::plus);
    bench.run(3500);
    check("a cavallo dell'azzeramento di millis()", bench.orders == 1 && bench.setpoint == 21.5f);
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
