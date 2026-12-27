# 09 · Sviluppo

## Requisiti

- Python 3.10+
- [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/) (`pip install platformio`)

Il primo build scarica toolchain e framework (circa 1,5 GB in `~/.platformio`).

## Comandi

```bash
pio run                       # compila (env t-eth-lite-esp32s3)
pio run -t upload             # compila e scrive via seriale
pio device monitor            # log a 115200 baud
pio run -t clean              # pulizia
SHELTR_FORCE_WEB=1 pio run    # forza la rigenerazione degli asset web
```

Cerebro Remote ha due progetti a parte in `boards/`, perché il C6 richiede Arduino core 3 mentre la LilyGO
resta sul core 2. Usano una cartella PlatformIO propria (`~/.platformio-arduino3`):

```bash
pio run -d boards/cerebro-remote -e cerebro-remote-c6     # gateway (U1), stessi sorgenti di src/
pio run -d boards/zigbee-coordinator                      # coordinatore Zigbee (U6)
```

I test girano sul computer, senza scheda: il comando è in testa a ciascun file di `test/`. Quello delle impostazioni
(`settings_host_test.cpp`) usa `src/settings.cpp` così com'è, con le controfigure di `test/stubs/esp32`.

Artefatti in `.pio/build/t-eth-lite-esp32s3/`:

- `firmware.bin` — solo applicazione, per l'OTA;
- `sheltr-esp-merged.bin` — bootloader + partizioni + applicazione, da scrivere a `0x0` (è il file usato
  dalla pagina di flash).

## Struttura del codice

| File | Ruolo |
|---|---|
| `src/main.cpp` | avvio dei sottosistemi e loop principale |
| `src/protocol.{h,cpp}` | frame 1.6: costruzione, parsing, decodifica polling, formati payload |
| `src/bus.{h,cpp}` | trasporto UART, mutex, RS485 DE/RE, timeout e ritentativi |
| `src/settings.{h,cpp}` | modello di configurazione, LittleFS, serializzazione JSON |
| `src/devices.{h,cpp}` | entità, stato runtime, motore comandi, documento di stato |
| `src/schedules.{h,cpp}` | profili orari luci/tapparelle/termostati |
| `src/net_manager.{h,cpp}` | Ethernet W5500, WiFi, hotspot + captive portal, mDNS, NTP |
| `src/web_ui.{h,cpp}` | server HTTP, API REST, autenticazione, OTA |
| `src/mqtt_bridge.{h,cpp}` | client MQTT locale (discovery HA) e protocollo verso Smart Domo Cerebro |
| `src/cloud_link.{h,cpp}` | collegamento col gateway del portale: TCP diretto o seriale verso il DR154 |
| `src/link_codec.{h,cpp}` | incapsulamento dei messaggi per sotto-topic (identico al portale) |
| `src/link_stream.{h,cpp}` | separa le trame delle schede dai messaggi del portale sulla linea condivisa col DR154 |
| `src/sequences.{h,cpp}` | sequencer: esecuzione a passi con attese, senza bloccare il loop |
| `src/metrics.{h,cpp}` | statistiche di carico del task principale |
| `src/updater.{h,cpp}` | controllo e installazione degli aggiornamenti dalle release GitHub |
| `src/board_pins.h` | piedinatura e dotazione di ogni scheda (`SHELTR_HAS_*`) |
| `src/board_io.{h,cpp}` | Cerebro Remote: relè, presenza rete, sonda di temperatura |
| `src/power.{h,cpp}`, `src/power_watch.h` | rete o batteria, e quando avvisare che manca la corrente |
| `src/panel.{h,cpp}`, `src/panel_controls.h` | i tre tasti in modalità termostato |
| `src/notifier.{h,cpp}` | coda degli avvisi: al portale, o via email se il portale non c'è |
| `src/display.{h,cpp}`, `src/display_layout.{h,cpp}` | display SH1106 e disegno delle schermate |
| `src/zigbee_link.{h,cpp}` | dialogo col coordinatore Zigbee: dispositivi come schede AlgoDomo |
| `boards/zigbee-coordinator/src/` | firmware del coordinatore: `coordinator`, `device` e `tuya` (termostati Tuya: per aggiungere un modello basta una riga della tabella) sono logica pura (provata sull'host), `radio_esp` parla con lo stack di Espressif |
| `src/json_utils.h` | allocatore ArduinoJson su PSRAM |
| `web/index.html` | interfaccia locale (file unico) |
| `scripts/build_web.py` | comprime `web/index.html` e genera `src/generated/web_assets.h` |
| `scripts/merge_firmware.py` | crea il binario unito dopo il build |

### Perché il web server è sincrono

`WebServer` fa parte del core Arduino: nessuna dipendenza da mantenere allineata alle versioni del
framework, e soprattutto un solo thread che tocca il bus seriale. Le transazioni sul bus durano
100–300 ms e sono comunque serializzate da un mutex: un server asincrono aggiungerebbe complessità senza
vantaggi misurabili su questo carico.

### Statistiche di carico

Il core Arduino compila FreeRTOS con `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` disattivato, quindi
`vTaskGetRunTimeStats()` e le percentuali per core non sono disponibili senza ricompilare il framework.
`metrics.cpp` misura invece il tempo che il task principale passa a lavorare rispetto al tempo trascorso,
su finestre da un secondo, con storico di 60 campioni: è la grandezza che conta per questo firmware,
perché è una transazione lenta sul bus a rallentare interfaccia, MQTT e profili orari.

### Interfaccia web

L'interfaccia è un unico file HTML con CSS e JavaScript inline, senza dipendenze esterne (funziona anche
quando il dispositivo è isolato da internet, per esempio in modalità hotspot). Durante il build viene
compressa con gzip e inserita in un array `PROGMEM`; il server la serve con
`Content-Encoding: gzip`.

Colori, pesi e spessori sono quelli del portale: i valori dei temi `g10` e `g100` di Carbon stanno nelle variabili
CSS in cima al file (chiaro, scuro o automatico: lo decide `ui.theme`). Non si caricano font né librerie, e con la pagina
nascosta non si interroga il gateway.

Per lavorare sull'interfaccia basta modificare `web/index.html` e ricompilare: lo script rileva la
modifica e rigenera l'header.

## Integrazione continua

`.github/workflows/build.yml`:

1. **test** — compila ed esegue i test in `test/`.
2. **build** — compila Cerebro Lite con PlatformIO e carica gli artefatti (`firmware.bin`, `merged`, bootloader,
   tabella partizioni). Prima di compilare incide nel binario il tag della release
   (`SHELTR_FW_RELEASE`), che il dispositivo confronta con GitHub per gli aggiornamenti.
3. **remote** — compila i due firmware di Cerebro Remote.
4. **prerelease** — solo su `main`: pubblica la release `v<versione>-build.<numero>` con tutti i binari,
   scaricabile da chiunque e usata dal dispositivo per l'auto-aggiornamento.
5. **pages** — solo su `main`: costruisce il sito (`site/` + binari + un manifest per firmware) e
   lo pubblica su GitHub Pages.
6. **release** — sui tag `v*`: allega i binari alla release.

La build si può rilanciare anche a mano: su GitHub (*Actions → Build firmware → Run workflow*) o dal portale, in
*Tools → Firmware*. Da quella pagina si installano via USB tutti i firmware.

Per pubblicare una nuova versione:

```bash
# aggiorna SHELTR_FW_VERSION in platformio.ini e in boards/*/platformio.ini
git commit -am "release: 0.2.0"
git tag v0.2.0
git push origin main --tags
```

> La prima volta va abilitato GitHub Pages nelle impostazioni del repository
> (*Settings → Pages → Source: GitHub Actions*).

## Convenzioni

- Commenti e messaggi utente in italiano, identificatori in inglese.
- Niente allocazioni dinamiche nei percorsi di comando oltre a quelle di ArduinoJson (che usa la PSRAM).
- Ogni nuova funzione del protocollo va aggiunta in `protocol.h` con la relativa costante, non con numeri
  magici sparsi nel codice.
