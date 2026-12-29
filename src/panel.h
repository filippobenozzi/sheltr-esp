#pragma once

#include <Arduino.h>

#include "display_layout.h"

// Le pagine del display del Cerebro Remote: i termostati, le prese (o luci) e le sonde scelti in
// Configurazione, uno per pagina, e in fondo le informazioni. I tre tasti sotto comandano quello
// che si guarda (vedi panel_controls.h) e finche' ci sono pagine non fanno scattare gli ingressi.
// Quello centrale tenuto premuto apre il pairing Zigbee, tutti e tre per dieci secondi riavviano
// il gateway, qualunque cosa mostri il display. Dove il display non c'e' le funzioni non fanno nulla.
namespace panel {

void begin();
void loop();
// Da chiamare dopo un cambio di configurazione.
void reconfigure();

bool active();
// Il pin e' di un tasto che in questo momento serve alle pagine.
bool ownsButton(int8_t gpio);
// Il pin e' di uno dei tre tasti sotto il display.
bool isButton(int8_t gpio);
// Il tasto sta servendo a questo (riavvio, pairing): il suo ingresso non deve scattare.
bool muted(int8_t gpio);
// Quanto aspettare, con un tasto premuto, prima di farne scattare l'ingresso.
uint32_t decideAfterMs(int8_t gpio);

// Riempie la parte della pagina e del pairing; il resto e' la schermata di rete.
void fill(display::View &view);

}  // namespace panel
