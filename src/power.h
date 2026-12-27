#pragma once

#include <ArduinoJson.h>

// Alimentazione del Cerebro Remote: rete elettrica o batteria di riserva.
//
// La scheda sente se ci sono i 12 V dell'alimentatore, non se nel supporto c'e' una
// batteria: quello lo dice l'utente in Configurazione. Sulle altre schede non c'e' niente da
// misurare e le funzioni non fanno nulla.
namespace power {

void loop();

// La scheda sa da dove prende corrente.
bool available();
bool onBattery();

// "Manca la corrente" / "La corrente e' tornata" al portale: solo lo stato, senza notifica
// (a ogni collegamento, per mostrarlo aggiornato).
void publishState();

void statusJson(JsonObject out);

}  // namespace power
