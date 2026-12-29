#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// Collegamento con il gateway TCP del portale Smart Domo Cerebro. Due strade, stesso protocollo:
//  - rete propria (Ethernet/WiFi): connessione TCP diretta al portale (porta 7700);
//  - modulo USR DR154: il gateway scrive in RS485 e il modulo porta quei byte, in TCP,
//    allo stesso portale. Sulla LilyGO il modulo ha una seriale sua; sul Cerebro Remote sta
//    sullo stesso RS485 delle schede (connettore J6) e la linea si condivide, vedi Bus.
//
// Connessione, DNS e trasmissione stanno in un task dedicato: un portale irraggiungibile o un
// messaggio lungo a 9600 baud non fermano il resto del gateway. I messaggi ricevuti si
// consegnano invece da loop(), cioe' dal loop principale.
//
// Qui si gestiscono solo il trasporto, le conferme e le ripetizioni: l'incapsulamento con il
// nome del sotto-topic sta in link_codec, il significato dei messaggi in mqtt_bridge.
namespace cloudlink {

using MessageHandler = void (*)(const String &sub, const uint8_t *payload, size_t length);

// Come ci considera il portale in questa connessione. Finche' non siamo in una casa partono
// solo la presentazione e i ping; il resto aspetta.
enum class Access : uint8_t { Unknown, Pending, Paired, Denied };

void begin(MessageHandler handler);
// Da chiamare dopo un cambio di configurazione (indirizzo, trasporto, pin, baud).
void reload();
// Consegna i messaggi arrivati. Da chiamare dal loop principale.
void loop();

// Mette in coda un messaggio per il portale: pub, config, event, bridge/status, hello, ping.
// false = non e' partito e non partira' (collegamento spento, messaggio troppo grande).
// Un `event` resta in coda finche' il portale non lo conferma, anche se cade la linea; una
// `config` piu' recente prende il posto di quella che non e' ancora partita.
// `keep` = false per un `event` che dopo un po' non vale piu' (com'e' andato un comando).
bool send(const String &sub, String payload, bool keep = true);

void setAccess(Access access);

// Trasporto pronto: socket TCP collegato oppure linea verso il modulo aperta.
bool open();
// Cambia a ogni nuova connessione TCP (o apertura della linea): e' il momento di
// ripresentarsi al portale.
uint32_t session();
// Il portale ha risposto di recente: col modulo e' l'unico modo per sapere che il
// ponte funziona davvero (la linea da sola non lo dice).
bool alive();
// Niente in partenza e niente che aspetti la conferma del portale.
bool idle();
bool enabled();
bool viaModule();
// Ogni quanto farsi sentire a linea ferma: con il DR154 ogni messaggio costa dati della SIM.
uint32_t pingIntervalMs();
void statusJson(JsonObject out);

}  // namespace cloudlink
