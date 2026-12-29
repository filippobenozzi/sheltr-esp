#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

// Una configurazione nuova, da qualunque parte arrivi (la pagina del gateway, la sezione ESP del
// portale): le stesse regole, e si rifa' solo quello che e' cambiato.
namespace gateway {

struct Applied {
  int status = 200;  // come risposta HTTP: 400 non valida, 500 non salvata
  String error;
  bool restart = false;          // impostazioni di rete: valgono dopo il riavvio
  bool passwordChanged = false;  // quella di Configurazione e Sistema
  bool ok() const { return status == 200; }
};

Applied apply(JsonObjectConst input);

// Manda una mail di prova (bloccante, qualche secondo). `to` vuoto = i destinatari impostati.
bool testEmail(const String &to, String &error);

}  // namespace gateway
