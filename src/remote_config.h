#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// Le impostazioni del gateway come le vede il portale nella sezione ESP: che cosa gli si
// racconta e che cosa puo' cambiare. Attraverso un DR154 ogni byte passa a 9600 baud e dalla SIM:
// niente di quello che il portale ha gia' (moduli, sequenze, colori) e niente che non serva.
//
// Dipende solo da settings: si prova sull'host (test/settings_host_test.cpp).
namespace remote {

// Le password non escono mai: di quelle impostate si dice solo che ci sono ("set").
void configJson(JsonObject out);

// Toglie da una richiesta quello che da li' non si tocca: il collegamento col portale, i moduli e
// il resto che ha gia' il suo messaggio. `lineToPortal`: il DR154 e' sul bus delle schede, che
// quindi non si cambia neanche lui (nemmeno i pin e la velocita').
void sanitize(JsonObject patch, bool lineToPortal);

// Impronta di una parte: se il portale ha gia' questa non gliela si rimanda.
String hashOf(JsonVariantConst part);

}  // namespace remote
