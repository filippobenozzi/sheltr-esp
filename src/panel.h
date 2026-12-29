#pragma once

#include <Arduino.h>

#include "display_layout.h"

// Modalita' termostato del Cerebro Remote: il display mostra i termostati scelti in
// Configurazione, uno per pagina, e i tre tasti sotto lo comandano (vedi panel_controls.h). Finche' e' attiva i
// tasti non fanno scattare gli ingressi. Tenuti premuti tutti e tre per dieci secondi riavviano
// il gateway, qualunque cosa mostri il display. Dove il display non c'e' le funzioni non fanno nulla.
namespace panel {

void begin();
void loop();
// Da chiamare dopo un cambio di configurazione.
void reconfigure();

bool active();
// Il pin e' di un tasto che in questo momento comanda il termostato.
bool ownsButton(int8_t gpio);
// Il pin e' di uno dei tre tasti sotto il display.
bool isButton(int8_t gpio);
// I tre tasti sono premuti insieme (riavvio, vedi restart_chord.h): non comandano altro.
bool buttonsMuted();

// Riempie la parte del termostato; false = va mostrata la schermata normale.
bool fill(display::View &view);

}  // namespace panel
