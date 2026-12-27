#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// Otto ingressi digitali: un fronte attivo avvia la sequenza assegnata.
// Nome, sequenza e notifica si scelgono in Configurazione; pin e parametri elettrici stanno in
// Sistema, dove la scheda permette di cambiarli.
namespace inputs {

void begin();
void loop();

// Riconfigura i pin dopo un cambio di configurazione.
void reconfigure();

void statusJson(JsonArray out);
// Per il portale: solo gli ingressi in uso e solo quello che mostra.
void cloudJson(JsonArray out);

}  // namespace inputs
