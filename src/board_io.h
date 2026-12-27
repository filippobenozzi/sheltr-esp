#pragma once

#include <ArduinoJson.h>

// Dotazione propria del Cerebro Remote: presenza della rete elettrica, sonda di temperatura
// a bordo, rele'. Sulle altre schede le funzioni non fanno nulla.
namespace board_io {

void begin();
void loop();

bool onBattery();
// false se la sonda non c'e' o non risponde.
bool temperature(float &celsius);

void statusJson(JsonObject out);

}  // namespace board_io
