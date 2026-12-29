# 07 · Integrazione con Smart Domo Cerebro

Il gateway si collega al portale [Smart Domo Cerebro](https://github.com/filippobenozzi/sheltr-cloud) con una
connessione TCP verso il suo gateway dispositivi (o attraverso un modulo USR DR154): pubblica la propria
configurazione, riceve i frame del protocollo e restituisce le risposte delle schede.

Il funzionamento locale resta indipendente: se il cloud non è raggiungibile, interfaccia web, MQTT e
profili orari continuano a funzionare.

## Collegamento e abbinamento

Niente codici, broker o credenziali da copiare:

1. Sul gateway, *Configurazione → Portale Smart Domo Cerebro*: scegli **WiFi** (o *Cavo o WiFi*), scrivi
   l'**indirizzo del portale** (es. `cloud.miodominio.it`) e premi **Collega**.
2. Il gateway apre una connessione TCP verso il gateway dispositivi del portale (porta **7700**) e si
   presenta col suo identificativo hardware. La pagina mostra il **codice** del gateway, per esempio
   `ESP-A1B2C3`, e lo stato *In attesa*.
3. Nel portale: impianto → *Aggiungi dispositivo* → **Cerebro Remote LAN**: il gateway è nell'elenco col suo codice.
   Schede, nomi, stanze, profili orari e batteria si importano da soli.
4. Il portale risponde al gateway con l'identificativo della casa e una **chiave** che il gateway salva e
   presenta a ogni connessione successiva: nessuno può spacciarsi per lui conoscendone il codice.

Se il gateway viene tolto dalla casa nel portale torna *in attesa* e dimentica la chiave vecchia. Se il
portale lo **rifiuta** (chiave diversa, per esempio dopo un ripristino di fabbrica del gateway) apri il gateway nel
portale e premi *Impostazioni → Abbina di nuovo*: al tentativo successivo riceve una chiave nuova e ritrova la sua
casa. Se la prima chiave si perde per strada (collegamento caduto proprio in quel momento) il portale ne manda
un'altra da solo.

## Collegamento tramite modulo USR DR154 (senza rete propria)

Il gateway può arrivare al portale in due modi: con la **sua rete** (WiFi, o cavo sul Cerebro ETH S3) oppure
attraverso un modulo 4G **USR DR154** collegato in RS485. Col DR154 il WiFi di casa non serve: resta utile solo per
aprire l'interfaccia locale.

1. **Fili.**
   - *Cerebro Remote*: il DR154 va sul **connettore bianco sotto la USB** del gateway, che gli dà anche i 12 V
     ([piedinatura](11-cerebro-remote.md#connettori-del-bus-e-del-dr154)). Sta sullo stesso RS485 delle schede.
   - *Cerebro ETH S3*: su una seriale a parte, con un transceiver (di default **GPIO1 = TX**, **GPIO3 = RX**).
2. **Modulo.** Nel portale, *Dispositivi → Configura dispositivo → Modulo DR154 (via USB)*: la configurazione è la
   stessa per tutti i moduli, a **9600 8N1**.
3. **Gateway.** *Configurazione → Portale* → **Modulo DR154**, poi **Collega**.
4. Nel portale: impianto → *Aggiungi dispositivo* → **Cerebro Remote 4G**. Lo trovi con l'**IMEI del modulo** o col
   codice `ESP-…` del gateway. Se quel DR154 era già in un impianto, collegato direttamente alle schede, non c'è niente
   da rifare: il portale si accorge che ora c'è un gateway e gli scrive schede, nomi, stanze e profili orari.

Profili orari, sequenze e ingressi li salva su filesystem e li esegue il gateway, anche quando il modulo non è
raggiungibile. Il DR154 fa solo da trasporto.

### Se il gateway smette di rispondere

Sul Cerebro Remote il DR154 sta sullo stesso RS485 delle schede. Se il gateway si guasta o viene tolto, il portale se ne
accorge (un messaggio mai confermato e un minuto di silenzio, o 13 minuti senza notizie), interroga da solo una scheda e,
se risponde, **comanda le schede direttamente** ed esegue lui i profili orari. Quando il gateway torna, il portale gli
scrive quello che nel frattempo è cambiato.

### Come viaggiano i messaggi

C'è un solo canale (la connessione TCP o la seriale), mentre il protocollo usa più tipi di messaggio:
ognuno viene quindi incapsulato con il nome del **sotto-topic** (`hello`, `claimed`, `cmd`, `pub`,
`config`, `settings`, `action`, `event`, `bridge/status`, `ping`, `ack`). Le due strade usano lo stesso
identico formato.

```
!S1|<sub>|<msgId>|<idx>|<cnt>|<base64>|<crc16>#
```

- il contenuto viaggia in **base64**: nessun byte può essere scambiato per un delimitatore;
- **CRC-16/CCITT-FALSE** su tutta la trama: una trama corrotta viene scartata, mai applicata a metà;
- i messaggi grandi (la configurazione supera i 5 KB) vengono **spezzati** in trame da 192 byte, perché
  il modulo ha un buffer seriale limitato; chi riceve li rimette insieme e si risincronizza da solo
  cercando il marcatore di inizio, anche se il modulo taglia o unisce i pacchetti.

Il codec sta in [`src/link_codec.cpp`](../src/link_codec.cpp) e ha una gemella identica nel portale
(`backend/src/Protocol/LinkCodec.php`): le due implementazioni producono le stesse trame byte per byte. Si verifica
sull'host, senza hardware:

```bash
g++ -std=c++17 -O2 -I src test/link_codec_host_test.cpp src/link_codec.cpp src/link_stream.cpp -o /tmp/link_test && /tmp/link_test
```

> Il portale conferma ogni messaggio ricevuto (sotto-topic `ack`), anche il `ping` che il gateway manda
> ogni minuto a linea ferma: è così che il gateway sa che il portale lo sente davvero (con il DR154 la
> seriale da sola non dice se il modulo sia collegato). In *Sistema → Stato del sistema* trovi trame
> inviate/ricevute, errori CRC e quanto tempo fa è arrivata l'ultima risposta.

### Conferme e ripetizioni

La conferma porta il numero del messaggio (`ack` con `<sotto-topic>|<numero>`):

- il gateway ripete ciò che non viene confermato: con la sua rete eventi e configurazione, attraverso il DR154
  qualunque messaggio;
- attraverso il DR154 anche il portale aspetta la conferma di comandi, impostazioni e abbinamento, uno alla volta, e
  li ripete fino a tre volte. Un comando non consegnato entro mezzo minuto viene lasciato perdere, non eseguito tardi;
- una ripetizione ha lo stesso numero: chi l'ha già ricevuta conferma di nuovo e la scarta;
- attraverso il DR154, a radio sveglia, il gateway ripete dopo 3 secondi senza conferma, appena il portale non sta
  parlando. L'esito di un comando passa davanti ai messaggi lunghi in coda.

Per usarle il gateway lo dichiara nel `hello` (`"acks": true`); con i firmware precedenti tutto resta come prima.

### Sullo stesso bus delle schede

Sul Cerebro Remote il DR154 e le schede condividono la linea. Il gateway parla con uno alla volta e, dopo aver
trasmesso, aspetta che la linea sia libera. Le schede cercano le loro trame (14 byte, da `I` a `F` in ASCII) in tutto
ciò che passa, e quelle due lettere esistono anche nel base64: i testi vengono scritti con qualche spazio in più dove
una finta trama potrebbe comparire. Il gateway lo chiede anche al portale (`"sharedBus": true` nel `hello`).

## Messaggi

| Sotto-topic | Direzione | Contenuto |
|---|---|---|
| `hello` | dispositivo → portale | identificativo hardware, chiave (se abbinato), firmware, prodotto, `acks`, `sharedBus`, `instanceId`, `settingsRevision`, `features` |
| `who` | portale → dispositivo | «presentati»: il gateway risponde con `hello` (il portale lo manda a un DR154 per sapere se dietro c'è un gateway) |
| `claimed` | portale → dispositivo | abbinato (id e nome della casa, chiave la prima volta), in attesa, oppure rifiutato |
| `ping` / `ack` | entrambe | presenza della linea / conferma di ricezione |
| `config` | dispositivo → portale | JSON con schede, canali, stanze, sequenze, ingressi, batteria e revisione delle impostazioni |
| `cmd` | portale → dispositivo | frame protocollo 1.6 (binari o esadecimali), anche più di uno: di solito il comando e il polling che ne legge l'esito |
| `settings` | portale → dispositivo | JSON con `revision`, `boards` (coi canali), `sequences`, `inputs`, `roomColors`, `power` e `pollIntervalSec`; parte solo se il gateway è rimasto indietro |
| `pub` | dispositivo → portale | frame di risposta di schede, relè a bordo e dispositivi Zigbee, anche più di uno |
| `event` | dispositivo → portale | scatto di un ingresso, corrente mancata o tornata, avanzamento di un aggiornamento (`"type": "update"`), comando non eseguito (`"type": "reply"`), risposte della sezione ESP (`"type": "esp"`) |
| `action` | portale → dispositivo | azioni immediate: `sequence.run`, `sequence.stop`, `board.remove` (`id`), `bus.scan` (`from`, `to`: chi risponde torna come `pub`), `firmware.update`, `esp.get` / `esp.set` / `esp.do` (sotto) |
| `bridge/status` | dispositivo → portale | `online` dopo ogni abbinamento confermato (l'uscita la rileva il portale dalla connessione) |

`features` dice al portale cosa può fare da lì: `boards` (scrivere e cercare le schede), `power` (batteria e avviso),
`update` (aggiornare il firmware), `outcome` (più trame in un messaggio, ed esito dei comandi), `esp` (la sezione ESP). Con un
firmware precedente alla 0.7.0 il portale continua a mandare solo le impostazioni dei canali, in `channels`.

### Com'è andato un comando

Vale allo stesso modo per le schede sul bus, i relè a bordo e i dispositivi Zigbee (dalla 0.9.6):

- **eseguito**: in un solo `pub` tornano il comando ripetuto da chi l'ha eseguito e il suo stato (polling);
- **non eseguito**: il gateway ha già riprovato da solo e lo dice subito, col motivo:

```json
{ "type": "reply", "ok": false, "address": 201, "command": 81, "reachable": false,
  "error": "dispositivo Zigbee non raggiungibile" }
```

`reachable` è falso se non ha risposto nemmeno al polling: nel portale il modulo risulta «non risponde» senza aspettare
le verifiche. Lo stesso messaggio, con `command` 64 (polling), parte quando un modulo smette di rispondere.

Gli stati si mandano quando cambiano, e tutti ogni 5 minuti o dopo un nuovo collegamento. Attraverso un DR154 ogni messaggio
aspetta la conferma dell'altro capo, quindi quelli in coda partono insieme finché stanno in una riga.

### La sezione ESP del portale

Dalla 0.9.7 le impostazioni di *Configurazione* e i dispositivi Zigbee si gestiscono anche dalla pagina del gateway nel
portale, scheda **ESP**, con qualche statistica. Funziona anche attraverso un DR154: le risposte sono divise in parti, e
quella che il portale conosce già (`have`) non si rimanda.

| Azione | Contenuto |
|---|---|
| `esp.get` | `{"r":"id","want":["info","config","zigbee"],"have":{"config":"impronta","zigbee":"impronta"}}` |
| `esp.set` | `{"r":"id","config":{…}}`: solo i campi cambiati, con i nomi di `/api/config` |
| `esp.do` | `{"r":"id","do":"…"}`: `zigbee.pair` (`sec`, 0 smette), `zigbee.device`, `zigbee.retry`, `zigbee.remove`, `zigbee.antenna`, `zigbee.reset`, `wifi.scan`, `email.test`, `clock.set`, `restart` |

```json
{ "type": "esp", "r": "id", "ok": true, "info": { "uptime": 93784, "cpu": 6 }, "hash": { "config": "0a1b2c3d" },
  "same": ["zigbee"], "done": true }
```

- `done` è vero nell'ultima parte; `restart: true` avvisa che il gateway si riavvia appena la risposta è arrivata;
- le **password** non escono mai dal gateway: `config.set` dice solo quali ci sono;
- con una **rete** nuova il gateway si riavvia e la mette alla prova: se in 5 minuti non raggiunge il portale torna a
  quella di prima, e lo dice con `info.networkUndone`;
- dopo un'azione sui dispositivi Zigbee le novità arrivano da sole per 5 minuti, senza `r`;
- l'indirizzo del portale, il tipo di collegamento e il ripristino di fabbrica restano solo nella pagina del gateway.

Il payload di configurazione:

```json
{
  "id": "sx2y201mcw",
  "name": "Casa Demo",
  "deviceType": "sheltr_mini",
  "device": { "type": "sheltr_esp", "board": "T-ETH-Lite-ESP32S3", "firmware": "0.7.0" },
  "protocolVersion": "1.6",
  "boards": [ { "id": "board-1", "name": "Luci", "address": 1, "kind": "light",
                "channelStart": 1, "channelEnd": 8,
                "channels": [ { "channel": 1, "name": "Faretti", "room": "Cucina" } ] } ],
  "pollIntervalSec": 60,
  "power": { "battery": true, "notify": true },
  "settingsRevision": 1792771017
}
```

## Configurazione nei due sensi

Schede, nomi, canali, stanze, colori, preferiti, notifiche, profili orari, sequenze, ingressi, batteria e intervallo di
polling si cambiano dal gateway o dal portale: l'altro si allinea. A decidere chi ha ragione è la **revisione**, un
numero che il portale alza a ogni sua modifica e che il gateway riporta in `config` (`settingsRevision`) quando l'ha
applicata.

| Quando | Chi vale |
|---|---|
| primo abbinamento, o gateway ripristinato (revisione 0) | l'**unione**: quello che c'è da una parte sola si aggiunge all'altra |
| revisione uguale a quella del portale | il gateway: ciò che è stato tolto lì sparisce anche dal portale |
| gateway rimasto indietro (era offline) | il portale: riscrive le sue impostazioni, e tiene i moduli nuovi trovati nel gateway |

- Le schede si riconoscono dall'**id**, altrimenti da **indirizzo e tipo**: un DR154 che comandava già i moduli passa dietro
  il gateway e nomi, stanze e profili orari finiscono dentro il gateway.
- Le impostazioni del portale non tolgono mai una scheda: per quello c'è `board.remove`.
- I dispositivi **Zigbee**, i **relè e la sonda a bordo** si aggiungono e si tolgono solo dal gateway; dal portale se ne
  cambiano nome, stanza e profili.
- Anche stagione e temperatura fisse dei termostati (`fixedMode`, `hideSetpoint`, `fixedSetpoint` in ogni scheda) si
  scelgono da una parte o dall'altra.
- Le schede sono al massimo 32.

I profili orari e le sequenze li esegue **il gateway**: continuano a funzionare anche senza cloud, e il portale non li
esegue apposta, per non farli partire due volte.

## Polling automatico delle schede

Il gateway interroga da solo le schede sul bus ogni *N* secondi (default **60**) per accorgersi dei
comandi dati fuori dal portale: pulsanti a muro, altri sistemi, scenari locali. Si imposta
indifferentemente in *Sistema → Bus seriale* sul dispositivo oppure sul portale (pagina del gateway →
*ESP → Moduli sul bus*): il valore è uno
solo e si sincronizza nei due sensi (0 = disattivato).

## Heartbeat e aggiornamento del portale

Il gateway ripubblica lo stato reale delle schede sul topic di risposta (interroga il
bus con un frame `0x40` e inoltra la risposta), che è esattamente ciò che il portale
interpreta. Serve a due cose:

- **A ogni cambiamento locale** (comando dall'interfaccia, ingresso, sequenza, profilo
  orario) il portale viene avvisato subito, così aggiorna le card e, se il canale ha la
  notifica attiva, la invia. Gli invii ravvicinati vengono accorpati (minimo 3 secondi).
- **Ogni 5 minuti**: il portale sa che il gateway è vivo anche quando non cambia nulla.

A ogni nuova connessione il gateway si ripresenta (`hello`) e, confermato dal portale, manda `online`
su `bridge/status` **prima** di ripubblicare configurazione e stati. Il portale usa quel messaggio, insieme
alla caduta della connessione (che rileva da sé), per capire che c'è stata un'interruzione: lo stato che arriva subito dopo lo adotta in **silenzio**, senza
inviare notifiche, perché è un riallineamento e non un elenco di eventi appena accaduti (dopo un
blackout, per esempio, il modulo riparte con i relè a riposo).

## Aggiornamento del firmware

I firmware stanno sul portale, agli indirizzi pubblici `/api/public/firmware/<scheda>` (il programma) e
`/api/public/firmware/<scheda>/info` (versione, dimensione, SHA-256): `<scheda>` è `cerebro-remote-c6-firmware.bin` o
`sheltr-esp-firmware.bin`. Il gateway li scarica con la sua rete.

Chi gestisce l'impianto lo avvia anche dal portale: arriva l'azione `firmware.update` e il gateway racconta come va con
eventi `{"type":"update","state":"downloading","installed":"0.8.0","version":"0.9.0","progress":40}`. Gli stati sono
`available`, `downloading` (ogni 10%), `done` (si riavvia), `current` (era già l'ultima) e `failed`, con il motivo in
`error`.

## Come vengono trattati i frame

Il bridge cloud è volutamente **trasparente**: il frame ricevuto viene inoltrato verbatim sul bus e la
risposta della scheda viene ripubblicata senza reinterpretazioni. In questo modo qualsiasi comando
supportato dal portale (anche futuro) funziona senza aggiornare il firmware. Se il frame è un polling
`0x40`, il gateway ne approfitta per aggiornare anche il proprio stato interno, così interfaccia locale e
Home Assistant restano allineati ai comandi arrivati dal cloud.

## Notifiche quando il portale non c'e'

Le notifiche le manda **il portale**: conosce gli indirizzi e le preferenze di ogni utente e le
recapita via push, email e Telegram. Se pero' il gateway lavora da solo — cloud non configurato,
oppure configurato ma irraggiungibile — e ha comunque una connessione a internet, puo' mandarle lui
**via email**, agli indirizzi impostati in *Sistema → Avvisi via email*.

La regola e' una sola, cosi' non arrivano doppioni e non si resta scoperti:

| Situazione | Chi manda la notifica |
|---|---|
| Gateway collegato a Smart Domo Cerebro | il portale (push, email, Telegram) |
| Portale non configurato o irraggiungibile, ma c'e' internet | il gateway, via email |
| Nessuna connessione a internet | nessuno (il gateway continua comunque a funzionare in locale) |

Il gateway aspetta 45 secondi che il portale torni prima di passare all'email. Se non c'è nessuna delle due strade,
l'avviso resta in coda e parte appena se ne apre una: il testo dice già l'ora in cui è successo.

Cosa fa scattare una email dal gateway: il cambio di stato di un canale con **Notifica cambio stato**
attiva (lo stesso flag che si sincronizza col portale) e lo scatto di un **ingresso** con la notifica
attiva, col suo testo personalizzato, e la **corrente che manca o torna** (Cerebro Remote con batteria). I cambiamenti ravvicinati finiscono in un'unica email.

### Cosa impostare

*Sistema → Avvisi via email*: server SMTP, porta, utente e password, indirizzo del mittente e i
destinatari (uno o piu', separati da virgola). Il pulsante **Invia prova** salva e prova subito,
riportando per intero l'errore del server di posta.

> **Serve SSL/TLS diretto** (di solito porta 465). STARTTLS non c'e': vorrebbe dire cifrare una
> connessione gia' aperta, e la libreria TLS dell'ESP32 non lo permette. Il certificato del server non
> viene verificato (sul dispositivo non c'e' un archivio di autorita' da aggiornare): il traffico e'
> cifrato, ma conviene usare credenziali dedicate a questo gateway.

L'invio avviene in un task separato con una piccola coda: una sessione SMTP con TLS puo' durare
qualche secondo e il loop principale deve restare libero per bus, web e MQTT. Se la coda si riempie la
notifica viene scartata (meglio perderne una che bloccare il gateway) e il contatore lo segnala in
*Sistema → Avvisi via email*.

Il dialogo SMTP sta in [`src/smtp_session.cpp`](../src/smtp_session.cpp), scritto senza dipendenze
Arduino apposta: si compila sull'host e si prova contro un vero server di posta.

```bash
python3 test/fake_smtp_server.py --auth &
g++ -std=c++17 -O2 -I src test/smtp_session_host_test.cpp src/smtp_session.cpp -o /tmp/smtp_test && /tmp/smtp_test
```

## Diagnostica

- *Configurazione → Portale Smart Domo Cerebro* mostra il codice del gateway e lo stato: non collegato, collegamento
  in corso (con l'ultimo errore), in attesa di essere aggiunto, collegato alla casa, rifiutato.
- *Sistema* riporta trame inviate e ricevute, errori CRC e da quanto tempo è arrivata l'ultima risposta
  del portale.
- Se il portale non vede il gateway: controlla l'indirizzo e che la porta **7700** in uscita sia aperta
  sulla rete del gateway.
