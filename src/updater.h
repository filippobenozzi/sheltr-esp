#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// Aggiornamento firmware dal portale Smart Domo Cerebro.
//
// Il portale distribuisce l'ultima versione per ogni scheda: il gateway confronta il suo numero
// con quello installato e, se e' piu' nuovo, propone il download. L'aggiornamento parte da qui
// (Sistema) oppure dal portale, che ne segue l'avanzamento.
//
// Il download scrive direttamente nella partizione OTA da un task dedicato, così
// l'interfaccia resta raggiungibile. Prima di riavviarsi si controlla l'impronta del file.
namespace updater {

void begin();
void loop();

// Interroga il portale (bloccante, ~1-3 s). Aggiorna lo stato interno.
bool check(String &error);

// Avvia il download e l'installazione in background.
bool startInstall(String &error);

// Chiesto dal portale: controlla, installa se c'e' qualcosa di nuovo e racconta come va.
void requestUpdate();

// True mentre è in corso un controllo, un download o un'installazione.
bool busy();

void statusJson(JsonObject out);

}  // namespace updater
