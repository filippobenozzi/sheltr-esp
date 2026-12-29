# 05 · API HTTP

Base URL: `http://cerebro.local` (oppure l'IP del dispositivo). Tutte le risposte sono JSON.

> Negli esempi gli id delle schede sono scritti in forma breve (`board-1`) per leggibilità: sul
> dispositivo sono UUID generati automaticamente, per esempio
> `3f8a1c22-6d41-4b0e-9a77-1e2b3c4d5e6f-c1`.

## Autenticazione

Se *Richiedi login* è disattivato (default) le API sono aperte sulla rete locale. Con il login attivo:

```bash
TOKEN=$(curl -s -X POST http://cerebro.local/api/auth/login \
  -H 'Content-Type: application/json' \
  -d '{"username":"admin","password":"cerebro"}' | jq -r .token)

curl -H "Authorization: Bearer $TOKEN" http://cerebro.local/api/status
```

Il token vale 12 ore e si può passare anche come `?token=…` o tramite cookie `sheltr_token`.

| Rotta | Metodo | Descrizione |
|---|---|---|
| `/api/auth` | GET | stato dell'autenticazione |
| `/api/auth/login` | POST | `{username, password}` → `{token}` |
| `/api/auth/logout` | POST | invalida il token corrente |

## Stato e comandi

### `GET /api/status`

Parametro opzionale `refresh=1`: interroga il bus prima di rispondere (polling `0x40` di tutte le schede).

```json
{
  "instanceId": "sheltr-a1b2c3",
  "name": "Casa",
  "deviceType": "sheltr_esp",
  "protocolVersion": "1.6",
  "device": { "online": true, "lastSeenAt": "2026-07-26T10:12:44" },
  "rooms": [
    {
      "name": "Cucina",
      "color": "#d4e5f7",
      "lights": [
        { "id": "board-1-c1", "name": "Faretti", "room": "Cucina", "address": 1,
          "channel": 1, "kind": "light", "isOn": true, "online": true,
          "favorite": true, "busActivityAgoMs": 1200 }
      ],
      "dimmers": [], "shutters": [], "thermostats": [], "sequences": [], "inputs": []
    }
  ],
  "boards": [
    { "id": "board-1", "name": "Luci", "address": 1, "kind": "light", "online": true,
      "poll": { "outputMask": 5, "inputMask": 0, "dimmerLevel": 0,
                "temperature": 21.4, "setpoint": 21, "powerKw": 0.3 } }
  ],
  "refreshErrors": []
}
```

### `POST /api/poll`

Polling mirato di una scheda: `{"address": 1}` oppure `{"channelId": "board-1-c3"}`. Risponde con lo
stesso documento di `/api/status`.

### Comandi

| Rotta | Corpo | Note |
|---|---|---|
| `POST /api/lights/command` | `{"lightId":"board-1-c1","action":"on"}` | `on`, `off`, `toggle` |
| `POST /api/dimmers/command` | `{"dimmerId":"board-2-c1","action":"set","level":6}` | `on`, `off`, `toggle`, `set` (0–9) |
| `POST /api/shutters/command` | `{"shutterId":"board-3-c2","action":"up"}` | `up`, `down`, `stop` |
| `POST /api/thermostats/command` | `{"thermostatId":"board-4-c1","setpoint":21.5}` | `setpoint` (5–30, passo 0,5), `mode` (`winter`/`summer`), `power` (`on`/`off`) |
| `POST /api/frame` | `{"hex":"49 01 40 …"}` | frame grezzo, risposta in `responseHex` |

In alternativa all'id si possono usare `address` + `channel`. Risposta tipica:

```json
{ "ok": true,
  "frame": "49 01 51 41 00 00 00 00 00 00 00 00 00 46",
  "response": "49 01 51 41 00 00 00 00 00 00 00 00 00 46",
  "verification": { "acknowledged": true, "pollVerified": true } }
```

In caso di scheda muta la risposta è `502` con `{"ok": false, "error": "Nessuna risposta dal bus"}`.

## Preferiti e sequenze

| Rotta | Metodo | Descrizione |
|---|---|---|
| `/api/favorites` | POST / PUT | `{"id":"board-1-c1","favorite":true}` — accetta anche id di sequenze e ingressi (`input-0`) |
| `/api/sequences` | GET | elenco sequenze con stato di esecuzione |
| `/api/sequences/<id>/run` | POST | avvia la sequenza |
| `/api/sequences/run` | POST | `{"id":"buonanotte"}` |
| `/api/sequences/stop` | POST | `{"id":"…"}` interrompe una sequenza, senza corpo le interrompe tutte |
| `/api/inputs` | POST / PUT | richiede il [token di sistema](#sistema): `{"index":0,"name":"…","room":"…","favorite":true,"sequenceId":"…"}` |

`GET /api/status` include `sequencer` con lo stato del runner (`running`, `runCount`, `active[]`,
`lastError`), l'array `inputs` con lo stato dei contatti e, per ogni stanza, gli array `sequences` e
`inputs`. Ogni canale riporta `busActivityAgoMs` (millisecondi dall'ultimo scambio sul bus) quando
l'attività è recente: è il dato dietro il pallino verde dell'interfaccia.

## Configurazione

Tutte queste rotte richiedono il [token di sistema](#sistema), nell'header `X-Sheltr-System`.

| Rotta | Metodo | Descrizione |
|---|---|---|
| `/api/config` | GET | configurazione completa (password oscurate); con `?secrets=1` include le password |
| `/api/config` | PUT / POST | applica e salva; accetta anche documenti parziali |
| `/api/cloud/status` | GET | stato del collegamento a Smart Domo Cerebro: `state` (`off`, `connecting`, `pending`, `paired`, `denied`), `code` (`ESP-XXXXXX`), casa, ultimo errore |
| `/api/cloud/connect` | POST | `{"transport":"tcp","host":"cloud.miodominio.it"}` oppure `{"transport":"usr"}`: collega al portale |
| `/api/cloud/disconnect` | POST | scollega (l'abbinamento resta) |
| `/api/rooms/color` | PUT / POST | `{"room":"Cucina","color":"#d4e5f7"}` |

`device.id` è l'UUID del dispositivo: viene restituito ma **ignorato in scrittura**.

Sezioni che non riguardano schede e rete:

| Sezione | Campi |
|---|---|
| `ui` | `theme`: `light`, `dark`, `auto` |
| `power` *(Cerebro Remote)* | `battery` (batteria di riserva montata), `notify` (avvisa quando la corrente manca e torna) |
| `display` *(Cerebro Remote)* | `showPages`, `pages` (id dei canali, uno per pagina, es. `["board-4-c1"]`: termostati, luci e prese, sonde; quella con le informazioni si aggiunge da sola). Prima della 0.9.6 erano `showThermostat` e `thermostats`, che si accettano ancora |
| `onboard` *(Cerebro Remote)* | `relay1`, `relay2` (`off`, `switch`, `thermostat`), `relay1Remember`, `relay2Remember` (dopo un riavvio torna com'era; assenti se il relè non è usato), `probe` (mostra la sonda), `probeOffset` (correzione, ±10 °C), `differential` (0,1–3 °C) |
| `update` | `enabled`, `checkIntervalHours`, `server` (portale da cui arrivano i firmware) |

`GET /api/meta` riporta `theme`, `features` (cosa ha la scheda: `ethernet`, `zigbee`, `display`, `power`, `relays`,
`fixedPins`, `moduleOnBus`) e, su Cerebro Remote, `power`: `source` è `mains` o `battery`.

Il `PUT` accetta solo le sezioni presenti nel corpo: per cambiare il baudrate basta

```bash
curl -X PUT http://cerebro.local/api/config \
  -H "X-Sheltr-System: $TOKEN" -H 'Content-Type: application/json' \
  -d '{"bus":{"baud":19200}}'
```

## Zigbee

Solo su Cerebro Remote (`features.zigbee` in `/api/meta`), con il [token di sistema](#sistema). Le risposte contengono lo stato aggiornato.

| Metodo e percorso | Corpo | Effetto |
|---|---|---|
| `GET /api/zigbee` | — | stato della rete, dispositivi, schede senza dispositivo (`orphans`) |
| `POST /api/zigbee/pair` | `{"seconds": 180}` | apre la rete ai nuovi dispositivi (0 = chiude, massimo 600) |
| `POST /api/zigbee/device` | `{"ieee": "00158d…", "name": "…", "address": 201, "scenario": 3}` | cambia nome, indirizzo o scenario; i campi assenti restano |
| `POST /api/zigbee/retry` | `{"ieee": "00158d…"}` | ripete il riconoscimento |
| `GET /api/zigbee` → `devices[].plug` | | `true` per una presa: `kind` è `light`, si comanda come un interruttore |
| `POST /api/zigbee/remove` | `{"ieee": "00158d…"}` | toglie il dispositivo dalla rete, la sua scheda e i collegamenti alla scheda (display, azioni nelle sequenze); chiude il pairing |
| `POST /api/zigbee/antenna` | `{"antenna": "internal"}` | antenna del coordinatore: `internal` o `external`. Vale subito; `GET /api/zigbee` → `antenna` dice quale è in uso, e manca se il coordinatore è precedente alla 0.9.5 |
| `POST /api/zigbee/reset` | — | rifà la rete da zero |

`ieee` è l'indirizzo del dispositivo come compare in `GET /api/zigbee`: 16 cifre esadecimali.

I dispositivi si comandano con le rotte normali: per il resto dell'API sono schede come le altre.

## Sistema

Tutte queste rotte (tranne `/api/meta` e `/api/system/unlock`) richiedono il **token di sistema**,
ottenuto con la password di Configurazione e Sistema e da passare nell'header `X-Sheltr-System`
(o come `?systemToken=`). Il token dura 30 minuti dall'ultima scrittura; ne valgono quattro insieme.

| Rotta | Metodo | Descrizione |
|---|---|---|
| `/api/meta` | GET | identità del dispositivo, stato login e rete (pubblica) |
| `/api/system/unlock` | POST | `{"password":"Algo1962"}` → `{token}` |
| `/api/system/lock` | POST | invalida il token di sistema |
| `/api/system` | GET | rete, MQTT, bus, memoria, uptime, orologio, filesystem, `performance` |
| `/api/system/restart` | POST | riavvio |
| `/api/system/factory-reset` | POST | `{"keepNetwork": true}` |
| `/api/system/ota` | POST | upload multipart del firmware (`firmware=@file.bin`) |
| `/api/frame` | POST | invio frame grezzo |
| `/api/system/update` | GET | stato del controllo aggiornamenti |
| `/api/system/update/check` | POST | chiede al portale se c'è un firmware più nuovo |
| `/api/system/update/install` | POST | scarica dal portale e installa quello trovato |
| `/api/system/rtc` | POST | `{"action":"fromRtc"\|"toRtc"\|"set","time":"YYYY-MM-DDTHH:MM"}` |
| `/api/wifi/scan` | GET | reti WiFi visibili |
| `/api/wifi/connect` | POST | `{"ssid","password"}` |

## Compatibilità Smart Domo Cerebro

Le stesse rotte esistono anche nella forma `/api/instances/<id>/…` usata dal portale, così l'integrazione
[sheltr-homeassistant](https://github.com/filippobenozzi/sheltr-homeassistant) può puntare direttamente al
dispositivo locale:

```
GET  /api/instances                              GET  /api/instances/<id>
POST /api/instances/<id>/auth/login              GET  /api/instances/<id>/status
POST /api/instances/<id>/poll                    POST /api/instances/<id>/lights/command
POST /api/instances/<id>/dimmers/command         POST /api/instances/<id>/shutters/command
POST /api/instances/<id>/thermostats/command     PUT  /api/instances/<id>/rooms/color
```

`<id>` viene ignorato (il dispositivo gestisce una sola istanza): usa l'ID mostrato in *Sistema*.
Per l'integrazione Home Assistant inserisci come URL del portale `http://cerebro.local` e come ID impianto
l'ID del dispositivo; attiva il login se vuoi usare username e password.

## Codici di errore

| Codice | Significato |
|---|---|
| `400` | payload non valido o parametri mancanti |
| `401` | token assente o scaduto, oppure password errata |
| `403` | rotta di Configurazione o Sistema: serve il token di sistema |
| `404` | dispositivo/rotta inesistente |
| `409` | una sequenza è già in esecuzione |
| `500` | salvataggio configurazione o OTA fallito |
| `502` | la scheda non ha risposto sul bus |
