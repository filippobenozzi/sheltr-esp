#pragma once

#include <Arduino.h>

// Profili orari (stessa semantica del gateway storico):
//  - luci e tapparelle: azione puntuale all'orario indicato, nei giorni scelti
//  - termostati: fasce orarie con setpoint e stagione, riapplicate se lo stato diverge.
//    Una fascia che inizia riaccende il termostato spento; spegnerlo durante la fascia
//    vale fino alla successiva.
namespace schedules {

void loop();
// Il comando a questo termostato non e' mai arrivato: se doveva accenderlo si riprova.
void commandLost(uint8_t address);
uint32_t lastRunAt();
uint32_t appliedCount();

}  // namespace schedules
