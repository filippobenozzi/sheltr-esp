#pragma once

#include <Arduino.h>

#include "display_layout.h"

// Modalita' termostato del Cerebro Remote: il display mostra il termostato scelto in
// Configurazione e i tre tasti sotto lo comandano (vedi panel_controls.h). Finche' e' attiva i
// tasti non fanno scattare gli ingressi. Dove il display non c'e' le funzioni non fanno nulla.
namespace panel {

void begin();
void loop();
// Da chiamare dopo un cambio di configurazione.
void reconfigure();

bool active();
// Il pin e' di un tasto che in questo momento comanda il termostato.
bool ownsButton(int8_t gpio);

// Riempie la parte del termostato; false = va mostrata la schermata normale.
bool fill(display::View &view);

}  // namespace panel
