#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include "bus.h"

// Dispositivi Zigbee visti come schede AlgoDomo.
//
// Sul Cerebro Remote un secondo micro (U6, vedi boards/zigbee-coordinator) tiene la rete
// Zigbee e traduce ogni dispositivo in una scheda con il suo indirizzo: qui lo si raggiunge
// sulla seriale interna. Per il resto del firmware non cambia nulla: i comandi verso quegli
// indirizzi passano da Bus come tutti gli altri e vengono dirottati qui, e per ogni
// dispositivo compare una scheda in configurazione con stanze, preferiti e profili orari.
//
// Dove il coordinatore non c'e' (SHELTR_HAS_ZIGBEE 0) le funzioni non fanno nulla.
namespace zigbee {

void begin();
void loop();

// Il coordinatore risponde ed e' in rete.
bool ready();
String state();             // offline | starting | ready | failed
uint16_t pairingLeft();     // secondi rimasti di pairing, 0 = rete chiusa
size_t deviceCount();       // dispositivi riconosciuti
size_t missingCount();      // quanti di questi non sono raggiungibili

// Ultimo dispositivo agganciato nel pairing in corso, o nell'ultimo fatto.
struct Joined {
  String name;
  String kind;
  String stage;  // interview | ready | failed
  String model;
  uint8_t address = 0;  // quello che gli e' stato assegnato; 0 = non ancora, o non ne ha
};
bool joined(Joined &out);
uint32_t joinedAt();  // quando se n'e' saputo qualcosa di nuovo; 0 = nessuno

// true se a quell'indirizzo risponde un dispositivo Zigbee.
bool handles(uint8_t address);
// Esegue un frame AlgoDomo su un dispositivo Zigbee.
SheltrBus::Result transact(const uint8_t *raw, bool waitResponse);

// Il coordinatore l'ha elencato: solo allora si sa che cos'e'.
bool isListed(const String &ieee);
// Il dispositivo misura soltanto (sonda): niente comandi di setpoint.
bool isProbe(const String &ieee);
// Termostato senza il freddo: la stagione non si sceglie.
bool isHeatingOnly(const String &ieee);
// Termostato che si accende e si spegne.
bool hasOnOff(const String &ieee);

bool pair(uint16_t seconds, String &error);
// Campi ammessi: name, address, scenario.
bool configure(const String &ieee, JsonObjectConst values, String &error);
bool retry(const String &ieee, String &error);
// Toglie il dispositivo, la sua scheda e i collegamenti alla scheda (display, sequenze). Se non
// ha sentito l'ordine di uscire, quando si ripresenta gli viene ripetuto: rientra solo
// riabbinandolo.
bool remove(const String &ieee, String &error);
bool reset(String &error);  // rifa' la rete da zero
// "internal" o "external". Vale subito e la ricorda il coordinatore.
bool setAntenna(const String &antenna, String &error);
void restart();             // riavvia anche il coordinatore, prima di riavviare il gateway

// Indirizzi delle schede vere in un documento di configurazione contro quelli Zigbee.
bool checkBoards(JsonObjectConst config, String &error);
// Dopo una modifica della configurazione: riporta i nomi al coordinatore.
void configChanged();

void statusJson(JsonObject out);
// Lo stesso per il portale, in poco: senza le misure, che ha gia' dalle schede.
void summaryJson(JsonObject out);

}  // namespace zigbee
