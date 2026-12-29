#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "protocol.h"

// Due collegamenti indipendenti:
//  - MQTT "locale": discovery Home Assistant + stati + comandi (rete di casa)
//  - Smart Domo Cerebro: connessione al gateway del portale (TCP diretto o via DR154, vedi
//    cloud_link) con configurazione, frame del protocollo, stati, eventi e impostazioni
namespace mqtt {

void begin();
void loop();

// Da chiamare dopo un cambio di configurazione del broker o del portale: rifanno il
// collegamento e ripubblicano discovery e configurazione.
void reloadLocal();
void reloadCloud();
// Ripubblica la discovery di Home Assistant se il broker e' collegato (se no lo fa il collegamento).
void refreshDiscovery();

// Forza la pubblicazione degli stati (usata dopo i comandi dalla UI).
void publishStates();
// Stato raccontato da un dispositivo di sua iniziativa, gia' applicato: al portale va subito, e solo
// lui, senza rileggere tutte le schede. `before` e' la revisione che c'era prima di applicarlo.
void publishPolled(const protocol::Frame &frame, uint32_t before);

// Evento da notificare (JSON): e' il portale a mandare la notifica vera. Resta in coda
// finche' il portale non lo conferma. Decide notifier quando usarlo.
void publishEvent(const String &payload);

// Risposta a una richiesta del portale: fra qualche minuto non varrebbe piu', non si tiene da parte.
void publishReply(const String &payload);

// Ripubblica subito la configurazione sul portale. Da chiamare dopo una modifica
// locale che il cloud rispecchia (preferiti, ingressi): senza questo il portale
// resterebbe con la configurazione precedente fino alla prossima riconnessione.
void publishConfig();
// Un termostato Zigbee si e' presentato: se al portale mancava cosa sa fare (o e' cambiato) glielo si dice.
void thermostatKnown(bool changed);

bool localConnected();
bool cloudConnected();
// off, connecting, pending (in attesa di essere aggiunto a una casa), paired, denied.
const char *cloudState();
void statusJson(JsonObject out);

}  // namespace mqtt
