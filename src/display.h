#pragma once

// Display SH1106 128x64 del Cerebro Remote (I2C, sullo stesso bus dell'RTC): indirizzo IP
// locale, oppure rete e password dell'hotspot quando il gateway e' da configurare, stato
// Zigbee, ora, alimentazione e temperatura. Senza display le funzioni non fanno nulla.
namespace display {

void begin();
void loop();
bool present();
// Ridisegna subito, senza aspettare il prossimo giro.
void refresh();

}  // namespace display
