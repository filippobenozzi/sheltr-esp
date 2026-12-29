# Cerebro

[![Build firmware](https://github.com/filippobenozzi/sheltr-esp/actions/workflows/build.yml/badge.svg)](https://github.com/filippobenozzi/sheltr-esp/actions/workflows/build.yml)
[![Licenza MIT](https://img.shields.io/badge/licenza-MIT-black)](LICENSE)

> ⚡ **Flash dal browser**: <https://filippobenozzi.github.io/sheltr-esp/>
> 📖 **Documentazione**: cartella [`docs/`](docs/)

Firmware che trasforma un ESP32 in un **gateway locale del protocollo AlgoDomo 1.6**: parla direttamente con le schede sul bus seriale, espone un'interfaccia di controllo web
identica a quella di [Smart Domo Cerebro](https://github.com/filippobenozzi/sheltr-cloud), pubblica gli accessori
su MQTT per Home Assistant e — se serve — si collega anche al portale Smart Domo Cerebro.

Niente Raspberry, niente server: tutto il protocollo è implementato a livello firmware.

| Dispositivo | Scheda | In più |
|---|---|---|
| **Cerebro ETH S3** | LilyGO T-ETH-Lite ESP32S3 | Ethernet |
| **Cerebro Remote** | ESP32-C6-Zero o ESP32-S3-Zero, più XIAO ESP32-C6 | [display con termostato](docs/11-cerebro-remote.md#display-e-tasti), RS485 a bordo, [batteria di riserva](docs/11-cerebro-remote.md#alimentazione-e-batteria), [dispositivi Zigbee](docs/11-cerebro-remote.md#zigbee) |

## Cosa fa

- **Protocollo 1.6 completo a bordo**: frame da 14 byte (`0x49 … 0x46`), relè luci `0x51`–`0x54` /
  `0x65`–`0x68`, tapparelle `0x5C`, dimmer `0x5B`, termostato `0x5A` + `0x6B`, polling stato `0x40`
  con decodifica di uscite, ingressi, livello dimmer, temperatura, setpoint e potenza.
- **Interfaccia di controllo locale** in stile Smart Domo Cerebro: si apre su **preferiti e stanze**, con
  palette pastello e tile per luci / dimmer / tapparelle / termostati; il dettaglio dei dispositivi si
  apre entrando nella stanza.
- **Sequencer**: pulsanti virtuali che eseguono una serie di azioni con attese intermedie, assegnabili a
  una stanza ed esposti anche a Home Assistant. Fino a 8 sequenze in parallelo, avviabili da interfaccia,
  API, MQTT, **orario**, **ingresso digitale** o **comando `AAnn` sul bus**.
- **8 ingressi digitali** configurabili (GPIO, pull-up, verso del contatto, antirimbalzo) da assegnare a
  una sequenza direttamente dal controllo.
- **Orologio RTC DS3231** opzionale: ora corretta anche senza rete, riallineata da NTP quando c'è.
- **API HTTP compatibili con il portale**: le stesse rotte `/api/instances/<id>/…` usate da
  [sheltr-homeassistant](https://github.com/filippobenozzi/sheltr-homeassistant), quindi
  l'integrazione Home Assistant funziona puntando direttamente al dispositivo.
- **MQTT + discovery Home Assistant**: ogni canale diventa `light`, `cover` o `climate` con
  disponibilità, attributi (`board_id`, `address`, `channel`, `room`) e pulsanti di polling.
- **Collegamento a Smart Domo Cerebro** senza configurazione: si scrive l'indirizzo del portale (oppure si usa un
  modulo USR DR154) e il gateway compare fra i dispositivi in attesa, col suo codice `ESP-XXXXXX`. Schede, nomi, stanze,
  profili orari e batteria si allineano nei due sensi.
  Un'unica connessione TCP verso il gateway del portale, niente broker né credenziali da copiare.
- **Dispositivi Zigbee** (Cerebro Remote): abbinamento dall'interfaccia, ogni dispositivo diventa una scheda
  AlgoDomo comandabile anche dal bus.
- **Relè e sonda a bordo** (Cerebro Remote): on/off o termostato sulla temperatura della sonda.
- **Termostati bloccabili**: stagione fissa, temperatura e frecce nascoste, temperatura fissa.
- **Avviso quando manca la corrente** (Cerebro Remote con batteria), dal portale o via email.
- **Tema chiaro, scuro o automatico**, scelto in Configurazione.
- **Profili orari** per luci, tapparelle e termostati, con orologio sincronizzato via NTP.
- **Rete plug & play**: Ethernet W5500 in DHCP o IP statico, dominio locale `cerebro.local`, hotspot con
  captive portal al primo avvio per configurare il WiFi.
- **Aggiornamento firmware** in tre modi: **dal portale**, che distribuisce i firmware nuovi (dalla pagina del
  gateway o, a distanza, dal portale stesso), oppure caricando il file dall'interfaccia (OTA),
  oppure dal browser via [ESP Web Tools](https://esphome.github.io/esp-web-tools/).

## Avvio rapido

1. **Flash**: apri <https://filippobenozzi.github.io/sheltr-esp/> con Chrome/Edge, collega la scheda via
   USB e premi il pulsante del tuo modello (Cerebro Remote ha due micro: gateway e coordinatore Zigbee).
2. **Rete**:
   - con cavo Ethernet il gateway risponde su `http://cerebro.local`;
   - senza rete si accende l'hotspot `Cerebro-XXXX` (password `cerebro1234`) e il captive portal si apre da solo.
3. **Bus**: collega TX/RX (default `GPIO17` / `GPIO18`, 9600 8N1) alle schede Cerebro; con RS485 aggiungi un
   transceiver e imposta il pin DE/RE dalla sezione *Sistema*.
4. **Configura** le schede (tipo, indirizzo, canali, nomi, stanze) da *Configurazione* e salva. Al primo
   avvio non c'è nessuna scheda preconfigurata.
5. **Opzionale**: attiva MQTT per Home Assistant e/o il collegamento a Smart Domo Cerebro.

> **Configurazione** e **Sistema** sono protette dalla stessa password — di fabbrica `Algo1962` — da cambiare in
> *Sistema → Password di Configurazione e Sistema*.

## Struttura del repository

```
src/                 firmware (protocollo, bus, entità, rete, web server, MQTT, profili orari)
web/index.html       interfaccia locale (compressa e incorporata nel binario a build time)
boards/              Cerebro Remote: build del gateway e firmware del coordinatore Zigbee
site/                pagina GitHub Pages per il flash da browser
scripts/             prove, pubblicazione dei firmware sul portale, script di build PlatformIO
docs/                documentazione completa
lib/ETHClass2/       driver Ethernet W5500 fornito da LilyGO (MIT)
```

## Compilazione

```bash
pip install platformio
pio run -e t-eth-lite-esp32s3                             # Cerebro ETH S3
pio run -d boards/cerebro-remote -e cerebro-remote-c6     # Cerebro Remote C6, gateway
pio run -d boards/cerebro-remote -e cerebro-remote-s3     # Cerebro Remote S3, gateway
pio run -d boards/zigbee-coordinator                      # Cerebro Remote, coordinatore Zigbee
```

Il primo comando produce `.pio/build/t-eth-lite-esp32s3/firmware.bin` (per l'OTA) e
`sheltr-esp-merged.bin` (immagine completa da scrivere a `0x0`). I gateway si
aggiornano dal portale: [come si pubblica una versione](docs/09-sviluppo.md#pubblicare-una-versione).

## Mappa GPIO usati (Cerebro ETH S3)

Quella di Cerebro Remote è in [docs/11](docs/11-cerebro-remote.md#pin-u1).

| Funzione | GPIO |
|---|---|
| W5500 (SCLK/MISO/MOSI/CS/INT/RST) | 10 / 11 / 12 / 9 / 13 / 14 |
| Bus AlgoDomo TX / RX (default) | 17 / 18 |
| DE/RE RS485 (opzionale) | configurabile |
| RTC DS3231 SDA / SCL (default) | 15 / 16 |
| Ingressi digitali 1–8 (default) | 1, 2, 21, 38, 39, 40, 41, 47 |
| Slot microSD (non usato dal firmware) | 5 / 6 / 7 / 42 |

## Licenza

MIT — vedi [LICENSE](LICENSE).
