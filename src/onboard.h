#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "bus.h"

// Rele' e sonda di temperatura a bordo del Cerebro Remote, visti come schede AlgoDomo.
//
// Come per i dispositivi Zigbee, i comandi verso i loro indirizzi passano da Bus e vengono
// dirottati qui: stanze, preferiti, sequenze, profili orari, MQTT e portale li trattano come
// moduli qualsiasi. Un rele' puo' essere acceso/spento oppure un termostato che usa la sonda.
// Le schede le crea la configurazione (cfg::OnboardCfg).
//
// Dove non ci sono (SHELTR_HAS_RELAYS 0) le funzioni non fanno nulla.
namespace onboard {

void begin();
void loop();

// true se a quell'indirizzo risponde un rele' o la sonda a bordo.
bool handles(uint8_t address);
// Esegue un frame AlgoDomo.
SheltrBus::Result transact(const uint8_t *raw, bool waitResponse);

// La configurazione e' cambiata: funzione, indirizzo o correzione della sonda.
void configChanged();

}  // namespace onboard
