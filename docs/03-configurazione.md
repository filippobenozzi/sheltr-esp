# 03 · Configurazione

Tutta la configurazione vive in un unico file JSON su LittleFS (`/config.json`) ed è modificabile
dall'interfaccia web o via API (`GET`/`PUT /api/config`).

Al primo avvio **non c'è nessuna scheda preconfigurata**: l'impianto si costruisce da zero.

## Identità del dispositivo

Al primo avvio il firmware genera un **UUID** (versione 4) che identifica in modo univoco la scheda.
È visibile in *Sistema*, non è modificabile e sopravvive al
ripristino di fabbrica; le API lo ignorano se provi a cambiarlo. Il nome dell'impianto, invece, è libero.

## Sezioni dell'interfaccia

| Sezione | Contenuto |
|---|---|
| **Controllo** | preferiti e stanze; entrando in una stanza si vedono i suoi dispositivi e le sue sequenze |
| **Configurazione** *(protetta da password)* | rete (WiFi e indirizzo IP), nome e aspetto, portale, alimentazione, dispositivi Zigbee, schede con relè e sonda a bordo, display e tasti con gli ingressi, sequenze, colori, Home Assistant |
| **Sistema** *(stessa password)* | stato, bus seriale, orologio, accesso e password, avvisi via email, diagnostica frame, aggiornamento, backup, manutenzione |

Compaiono solo le voci che la scheda ha davvero: su Cerebro ETH S3 non ci sono alimentazione, display, relè e Zigbee, su
Cerebro Remote non si scelgono i pin, che sono quelli del circuito.

In *Configurazione* ogni sezione è una riga con il suo riassunto e si apre toccandola. Schede, dispositivi Zigbee, relè e
sonda mostrano in un riquadro il loro **indirizzo AlgoDomo**; un pulsante o un sensore Zigbee, che non ne ha uno, mostra
lo scenario che manda.

Quando si cambia qualcosa in *Configurazione* o in *Sistema* compare in basso la barra **Modifiche non salvate**, con
*Salva* e *Annulla*: vale per tutta la pagina. Il salvataggio ricarica solo ciò che è cambiato; se serve un riavvio
(rete, server dell'ora) lo dice.

## Aspetto

*Configurazione → Generale → Aspetto*: **Chiaro**, **Scuro** o **Automatico** (segue il telefono o il computer). La
scelta è salvata sul gateway, quindi resta e vale per chiunque apra l'interfaccia (`ui.theme`: `light`, `dark`, `auto`).

## Preferiti

La stella su ogni tile (o accanto a ogni canale, in *Schede*) aggiunge il dispositivo alla
sezione **Preferiti**, mostrata in cima al controllo prima delle stanze. Anche le sequenze possono essere
messe tra i preferiti. Il flag è salvato nella configurazione, quindi vale per tutti i browser.

```bash
curl -X POST http://cerebro.local/api/favorites \
  -H 'Content-Type: application/json' \
  -d '{"id":"board-1-c1","favorite":true}'
```

## Schede e canali

Una **scheda** rappresenta un modulo fisico sul bus:

| Campo | Significato |
|---|---|
| `id` | UUID generato alla creazione della scheda, non modificabile; è la base degli id dei canali |
| `name` | nome mostrato nell'interfaccia e in Home Assistant |
| `kind` | `light`, `shutter`, `dimmer`, `thermostat` |
| `address` | indirizzo sul bus (0–254), quello impostato con i dip-switch |
| `channelStart` / `channelEnd` | intervallo di canali attivi |
| `channels[]` | nome e stanza di ogni canale, più l'eventuale profilo orario |
| `fixedMode` | solo termostati: `winter` o `summer`, stagione fissa; `null`: si sceglie dal controllo |
| `hideSetpoint` | solo termostati: `true` nasconde la temperatura scelta e le frecce |
| `fixedSetpoint` | solo con `hideSetpoint`: temperatura fissa (5–30, passo 0,5); `null`: nessuna |
| `onboard` | `relay1`, `relay2` o `probe`: relè o sonda a bordo ([Cerebro Remote](11-cerebro-remote.md#relè-e-sonda-a-bordo)); la gestisce il gateway |

Numero massimo di canali per tipo: **luci 8**, **tapparelle 4**, **dimmer 1**, **termostato 1** — gli
stessi limiti del portale Smart Domo Cerebro.

L'id di un canale è sempre `<board.id>-c<channel>`: è la chiave usata da API, MQTT e Home Assistant.

Gli id delle schede (come quelli delle sequenze) sono **UUID generati automaticamente** alla creazione e
mostrati in sola lettura: restano stabili anche se rinomini la scheda o cambi indirizzo, così preferiti,
sequenze ed entità Home Assistant non si rompono mai. Gli impianti configurati con firmware precedenti
mantengono i loro id storici (`board-1`, …): non vengono riscritti.

Esempio:

```json
{
  "boards": [
    {
      "id": "3f8a1c22-6d41-4b0e-9a77-1e2b3c4d5e6f",
      "name": "Luci piano terra",
      "kind": "light",
      "address": 1,
      "channelStart": 1,
      "channelEnd": 8,
      "channels": [
        { "channel": 1, "name": "Faretti cucina", "room": "Cucina" },
        { "channel": 2, "name": "Lampadario sala", "room": "Sala" }
      ]
    }
  ]
}
```

Su Cerebro Remote le schede dei **dispositivi Zigbee** compaiono da sole con l'abbinamento: qui si scelgono
nome, stanza, preferiti e profili; indirizzo e rimozione stanno nel pannello *Dispositivi Zigbee*
(vedi [11 · Cerebro Remote](11-cerebro-remote.md#zigbee)).

## Stanze e colori

La **stanza** è un campo libero del canale: l'interfaccia raggruppa i dispositivi per stanza e assegna a
ognuna un colore della palette pastello (la stessa di Smart Domo Cerebro).

Il colore si cambia da *Configurazione → Colori stanze*: per ogni stanza compaiono i dieci campioni della
palette e basta un clic per applicarlo (viene salvato subito, senza premere «Salva»). Da API:

```bash
curl -X PUT http://cerebro.local/api/rooms/color -H "X-Sheltr-System: $TOKEN" \
  -H 'Content-Type: application/json' \
  -d '{"room":"Cucina","color":"#d4e5f7"}'
```

Senza colore esplicito ne viene scelto uno stabile in base al nome della stanza.

## Profili orari

Ogni canale può avere un profilo. Si modifica dall'icona ◷ sulla tile o dalla tabella dei canali in
configurazione.

**Luci e tapparelle** — azione puntuale:

```json
{ "enabled": true,
  "entries": [ { "time": "07:30", "action": "on",  "days": [1,2,3,4,5] },
               { "time": "23:00", "action": "off", "days": [1,2,3,4,5,6,7] } ] }
```

`action` vale `on`/`off` per le luci, `up`/`down` per le tapparelle. `days` usa 1 = lunedì … 7 = domenica.

**Termostati** — fasce orarie con setpoint e stagione:

```json
{ "enabled": true,
  "entries": [ { "from": "06:30", "to": "08:30", "setpoint": 21,   "mode": "winter", "days": [1,2,3,4,5] },
               { "from": "17:00", "to": "22:30", "setpoint": 20.5, "mode": "winter", "days": [1,2,3,4,5] } ] }
```

Fuori da ogni fascia il termostato viene portato a **5 °C** (antigelo), o a **30 °C** se ha la stagione fissa in estate:
d'estate 5 °C vorrebbe dire raffrescare senza sosta. Il motore controlla i profili ogni
20 secondi e riapplica il valore solo se lo stato corrente diverge: nessun frame inutile sul bus.

Quando una fascia **inizia** il termostato viene **riacceso**, anche se era stato spento; lo stesso succede quando
finisce e si passa all'antigelo. Se lo si spegne durante una fascia resta spento fino al cambio successivo. Dopo un
riavvio del gateway, o quando si modifica o si attiva il profilo, la fascia in corso vale come appena iniziata. Se un
termostato a batteria non riceve l'accensione, il gateway riprova finché ci riesce.

### Stagione e temperatura fisse

In *Configurazione → Schede* ogni termostato ha **Inverno / estate** (*A scelta*, *Sempre inverno*, *Sempre estate*) e
**Temperatura e frecce** (*Visibili* o *Nascoste*, con una **temperatura fissa** facoltativa).

- Ciò che è fissato o nascosto **non compare** nel controllo: con tutti e due resta solo la temperatura misurata.
- Quello che si fissa parte subito verso il termostato, e da lì in poi vale qualunque cosa si chieda: dall'interfaccia,
  dal portale, da Home Assistant, dai tasti o da una sequenza.
- Nei profili orari le fasce usano la temperatura e la stagione fisse; i valori scritti nelle fasce restano, e tornano a
  valere quando si toglie il blocco.
- Accendere e spegnere si può sempre.

Le stesse scelte ci sono nel portale (*Moduli → Impostazioni del modulo*) e si allineano nei due sensi.

## Sequencer

Un **pulsante virtuale** che esegue una serie di azioni in ordine. Si crea da *Configurazione →
Sequenze*: nome, stanza di appartenenza e l'elenco dei passi.

Ogni passo è un'azione su un canale (oppure una **sola attesa**) seguita da un tempo di attesa prima del
passo successivo:

```json
{
  "sequences": [
    {
      "id": "buonanotte",
      "name": "Buonanotte",
      "room": "Sala",
      "favorite": true,
      "steps": [
        { "channelId": "board-1-c2", "action": "off", "delaySec": 2 },
        { "channelId": "board-3-c1", "action": "down", "delaySec": 10 },
        { "channelId": "board-4-c1", "action": "setpoint", "value": 18, "delaySec": 0 }
      ]
    }
  ]
}
```

Azioni disponibili per tipo di canale:

| Tipo | `action` | `value` / `mode` |
|---|---|---|
| `light` | `on`, `off`, `toggle` | — |
| `dimmer` | `level`, `on`, `off` | `value` 0–9 con `level` |
| `shutter` | `up`, `down`, `stop` | — |
| `thermostat` | `setpoint`, `mode`, `off` | `value` 5–30 oppure `mode` `winter`/`summer` |

La sequenza appare come **tile nella stanza assegnata** (con il pulsante ESEGUI) e, se il client MQTT è
attivo, come **pulsante in Home Assistant**. L'esecuzione è a passi e non blocca il dispositivo: durante
le attese interfaccia, MQTT e polling continuano a funzionare.

Fino a **8 sequenze possono girare contemporaneamente**, ognuna con il proprio passo e il proprio timer:
se due partono nello stesso minuto proseguono in parallelo, senza aspettarsi. Sul bus i comandi restano
comunque serializzati, quindi non si accavallano mai due frame. La stessa sequenza non può essere avviata
due volte finché è in corso.

### Come si avvia una sequenza

| Sorgente | Come |
|---|---|
| Interfaccia | pulsante ESEGUI sulla tile o in *Configurazione → Sequenze* |
| API | `POST /api/sequences/<id>/run` |
| Home Assistant | pulsante creato dalla discovery (`<base>/sequence/<id>/set` ← `RUN`) |
| **Orario** | uno o più orari di avvio con i giorni della settimana (`schedule`) |
| **Ingresso digitale** | uno degli 8 contatti configurati (vedi sotto) |
| **Bus** | comando `AAnn` ricevuto dalle pulsantiere (vedi sotto) |

### Avvio a orario

Nell'editor della sequenza, *Avvio automatico* → uno o più orari con i giorni attivi:

```json
"schedule": { "enabled": true, "entries": [ { "time": "23:30", "days": [1,2,3,4,5] } ] }
```

Ogni sequenza ha solo l'ora di avvio: la durata dipende dalle attese dei suoi passi. Orari sovrapposti tra
sequenze diverse sono ammessi.

### Avvio dal bus (`AAnn`)

Nel campo **Comando bus** si assegna il numero della lista scenari (1–255). Il gateway ascolta il bus
quando è a riposo e avvia la sequenza quando riceve il comando **`0xAA` «Attivazione liste Scenari»** del
protocollo 1.6, in una delle due forme:

- **frame protocollo**: `49 <addr> AA <lista> <azione> 00 … 46`, dove `<lista>` è il numero dello scenario
  e `<azione>` vale `0x41` (attiva), `0x53` (disattiva) o `0x55` (scenario multiplo);
- **messaggio testuale** che *inizia* con `AA` seguito dal numero in **decimale**: `AA01`, `AA1`, `AA12`.
  Quello che segue il numero (azione e altri parametri, per esempio `AA02,41,00`) viene ignorato.

Il numero può avere una o più cifre — `AA1` e `AA01` valgono lo stesso scenario — e deve trovarsi
all'inizio del messaggio: una `AA` in mezzo ad altri dati non fa scattare nulla. I messaggi si chiudono a
fine riga (`CR`/`LF`) oppure dopo una breve pausa sul bus, così anche `AA1` senza terminatore funziona.

> Per ora l'azione (`G2`) non viene interpretata: qualunque `AA<numero>` avvia la sequenza associata.

Lo stato *Sistema* riporta quanti comandi scenario sono arrivati e qual è stato l'ultimo.

```bash
# avvio manuale
curl -X POST http://cerebro.local/api/sequences/buonanotte/run
```

## Ingressi digitali

Otto contatti fisici possono avviare una sequenza.

- In *Configurazione → Display e tasti → Ingressi* (*Ingressi* su Cerebro ETH S3) si assegnano **nome, stanza, preferito, sequenza da avviare** e la **notifica
  allo scatto**, con testo libero (vuoto = testo predefinito). Notifica e testo si sincronizzano col portale nei due
  sensi: la notifica vera la invia lui.
- Su Cerebro ETH S3, in *Sistema → Collegamento degli ingressi* si scelgono **GPIO, pull-up, verso del contatto e
  antirimbalzo**. I GPIO predefiniti sono `1, 2, 21, 38, 39, 40, 41, 47`, tutti liberi sui connettori della scheda.

Un ingresso abilitato compare nel controllo come tile della sua stanza (e tra i preferiti, se marcato):
mostra lo stato del contatto, la sequenza collegata e il numero di attivazioni.

Il default è contatto verso GND con pull-up interno: basta un pulsante tra il GPIO e la massa.
L'avvio avviene sul fronte di chiusura, con antirimbalzo configurabile (60 ms di fabbrica).

```bash
curl -X POST http://cerebro.local/api/inputs \
  -H 'Content-Type: application/json' \
  -d '{"index":0,"name":"Pulsante ingresso","room":"Sala","favorite":true,"sequenceId":"buonanotte"}'
```

## Regolazione del setpoint

I pulsanti `+` e `−` del termostato non inviano un comando a ogni pressione: la tile mostra subito il
valore che stai impostando (in azzurro, con l'etichetta «Invio tra poco») e il comando parte **dopo 3
secondi di inattività**, una volta sola con il valore finale. Portare la temperatura da 20 a 23 gradi
manda quindi un solo frame sul bus invece di sei.

## Indicatore di attività sul bus

A destra del nome di ogni dispositivo compare un **pallino verde** mentre il canale sta scambiando
comandi sul protocollo. Si accende quando:

- il gateway invia un comando per quel canale (anche da MQTT, sequenza o profilo orario);
- il polling `0x40` rileva che lo stato del canale è **cambiato** senza un nostro comando — tipicamente
  qualcuno ha premuto un pulsante fisico sull'impianto.

Il pallino resta visibile per pochi secondi e poi sparisce: serve a vedere a colpo d'occhio *chi* sta
parlando sul bus. Nel controllo lo stato viene riletto ogni 4 secondi, così l'indicazione è tempestiva.

## Bus seriale

Si configura da *Sistema → Bus seriale* (sezione protetta da password).

| Parametro | Default | Note |
|---|---|---|
| GPIO TX | 17 | verso le schede |
| GPIO RX | 18 | dalle schede |
| GPIO DE/RE | -1 | pin di abilitazione del transceiver RS485; -1 = collegamento TTL |
| Baudrate | 9600 | 8N1, come il gateway Python |
| Timeout risposta | 1200 ms | attesa massima del frame di risposta |
| Tentativi extra | 2 | ripetizioni in caso di mancata risposta |
| Polling automatico | 60 s | 0 disattiva il polling ciclico |

Il polling ciclico interroga tutte le schede con il comando `0x40` e tiene aggiornati interfaccia, MQTT e
Home Assistant anche quando i comandi arrivano da pulsanti fisici. Lo stesso intervallo si imposta anche
dal portale (pagina del gateway → *Impostazioni*): il valore è uno solo e si sincronizza
nei due sensi.

## Sicurezza

### Password di Configurazione e Sistema

**Configurazione** e **Sistema** sono sempre protette, anche senza login, con **una sola password**: sbloccata una si
apre anche l'altra. Di fabbrica è **`Algo1962`** e si cambia in *Sistema → Password di Configurazione e Sistema*; è
uguale per tutti e scritta qui, quindi conviene cambiarla. *Controllo* resta aperto: comandi, preferiti e sequenze non
la chiedono, gli orari dei canali sì.

Lo sblocco vale 30 minuti dall'ultima modifica. Se scade mentre si sta cambiando qualcosa, le modifiche non salvate
si ritrovano rimettendo la password. Cambiandola, chi era entrato da altri dispositivi deve rifarlo. Protegge anche le
API corrispondenti:

```bash
TOKEN=$(curl -s -X POST http://cerebro.local/api/system/unlock \
  -H 'Content-Type: application/json' -d '{"password":"Algo1962"}' | jq -r .token)

curl -H "X-Sheltr-System: $TOKEN" http://cerebro.local/api/system
```

Vale anche per il **WiFi**, dalla rete di casa come dall'**hotspot** del primo avvio: senza password di *Configurazione* non
si vede niente, e `/api/wifi/scan` e `/api/wifi/connect` rispondono `403` (fino alla 0.9.1 dall'hotspot erano liberi).

### Login generale

Di fabbrica l'interfaccia è **aperta** sulla rete locale. Attivando *Richiedi login* in
*Sistema → Accesso*:

- la UI mostra una schermata di accesso;
- tutte le rotte `/api/…` richiedono un token (`Authorization: Bearer …`, cookie o `?token=`);
- il token si ottiene da `POST /api/auth/login` e dura 12 ore.

Le password non vengono mai restituite dalle API: nei `GET` compaiono come `********` e si aggiornano solo
inviando un valore nuovo.

## Backup e ripristino

Da *Sistema → Backup configurazione*:

- **Esporta JSON** scarica l'intera configurazione (schede, canali, stanze, preferiti, profili orari,
  sequenze, MQTT, cloud, rete, bus) in un file `cerebro-<hostname>-<data>.json`. La spunta
  **«Includi le password»** decide se scriverle in chiaro nel file: senza spunta vengono esportate come
  `********` e, in fase di ripristino, quelle già presenti sul dispositivo restano invariate.
- **Importa JSON** carica un file e lo applica subito. L'UUID del dispositivo non viene sovrascritto,
  quindi lo stesso backup si può usare anche su una scheda diversa.

Da riga di comando:

```bash
# backup (le password sono oscurate); TOKEN: vedi «Password di Configurazione e Sistema»
curl -H "X-Sheltr-System: $TOKEN" http://cerebro.local/api/config > cerebro-config.json

# backup completo
curl -H "X-Sheltr-System: $TOKEN" 'http://cerebro.local/api/config?secrets=1' > cerebro-config.json

# ripristino
curl -X PUT http://cerebro.local/api/config \
  -H "X-Sheltr-System: $TOKEN" -H 'Content-Type: application/json' \
  --data-binary @cerebro-config.json
```

Il ripristino di fabbrica (*Sistema → Manutenzione*) rigenera la configurazione predefinita mantenendo,
se vuoi, le impostazioni di rete.
