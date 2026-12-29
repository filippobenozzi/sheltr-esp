# Documentazione Cerebro

Firmware gateway del protocollo AlgoDomo 1.6, per due schede:

- **Cerebro ETH S3** — LilyGO T-ETH-Lite ESP32S3, con Ethernet;
- **Cerebro Remote** — display, RS485, batteria e coordinatore Zigbee.

Le pagine 01–10 valgono per entrambe dove non è indicato altro; le differenze sono nella 11.

| Documento | Contenuto |
|---|---|
| [01 · Installazione](01-installazione.md) | Flash dal browser, da riga di comando, aggiornamenti OTA |
| [02 · Rete e provisioning](02-rete-e-provisioning.md) | Ethernet, hotspot, captive portal, `cerebro.local`, IP statico |
| [03 · Configurazione](03-configurazione.md) | Schede, canali, stanze, profili orari, sicurezza |
| [04 · Protocollo 1.6](04-protocollo.md) | Formato frame, comandi, decodifica del polling |
| [05 · API HTTP](05-api.md) | Tutte le rotte REST, esempi `curl`, compatibilità Smart Domo Cerebro |
| [06 · MQTT e Home Assistant](06-mqtt-home-assistant.md) | Topic, discovery, entità create, esempi |
| [07 · Smart Domo Cerebro](07-portale-cerebro.md) | Collegamento al portale (TCP diretto o via USR DR154), abbinamento, notifiche email |
| [08 · Hardware](08-hardware.md) | Pin, cablaggio TTL/RS485, alimentazione |
| [09 · Sviluppo](09-sviluppo.md) | Struttura del codice, build, CI, contribuire |
| [10 · Diagnostica](10-diagnostica.md) | Problemi comuni, log, strumenti di debug |
| [11 · Cerebro Remote](11-cerebro-remote.md) | Display, primo avvio, dispositivi Zigbee, pin della scheda |

## Architettura in breve

```
        ┌──────────────────────────────────────────────────────────────┐
        │                   Cerebro ETH S3 (ESP32-S3)                  │
        │                                                              │
 Bus    │  UART 9600 8N1  ┌───────────┐    ┌────────────────────────┐  │
schede ─┼─────────────────┤ protocollo├────┤ entità + stato (RAM)   │  │
 1.6    │   (TTL/RS485)   │   1.6     │    └───────────┬────────────┘  │
        │                 └───────────┘                │               │
        │                                ┌─────────────┼────────────┐  │
        │                                │             │            │  │
        │                        ┌───────▼──────┐ ┌────▼─────┐ ┌────▼────────┐
        │                        │ web + REST   │ │ MQTT HA  │ │ portale     │
        │                        │ cerebro.local│ │ discovery│ │ TCP :7700   │
        │                        └──────────────┘ └──────────┘ └─────────────┘
        └──────────────────────────────────────────────────────────────┘
                    Ethernet W5500  /  WiFi (client o hotspot)
```

Tutte le sorgenti di comando (interfaccia web, Home Assistant, portale cloud, profili orari) passano dallo
stesso motore comandi, che serializza le transazioni sul bus con un mutex e verifica l'esito con il
polling `0x40`.
