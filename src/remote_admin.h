#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// La sezione ESP del portale: impostazioni, dispositivi Zigbee e statistiche del gateway viste e
// cambiate da lontano, anche attraverso un DR154.
//
// Il portale chiede (azioni `esp.get`, `esp.set`, `esp.do`), il gateway risponde con eventi
// `"type": "esp"`; da solo non manda niente, tranne i dispositivi Zigbee mentre da la' qualcuno li
// sta abbinando. Le impostazioni di rete cambiate dal portale sono in prova: se dopo il riavvio il
// portale non risponde entro qualche minuto tornano quelle di prima.
namespace remote {

// Da chiamare dopo cfg::begin(): riparte da zero, e riprende un'eventuale prova.
void begin();
void loop();
void handle(JsonObjectConst request);

// Le impostazioni di adesso vanno bene (cambiate di persona, o il portale risponde): fine della prova.
void settle();

}  // namespace remote
