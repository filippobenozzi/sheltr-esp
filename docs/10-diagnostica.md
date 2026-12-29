# 10 · Diagnostica

## Log seriale

Collega un adattatore USB-seriale ai pin `TXD` (GPIO43) e `RXD` (GPIO44) del connettore P3, oppure usa
l'USB nativo, e apri il monitor a **115200 baud**:

```bash
pio device monitor -b 115200
```

All'avvio il firmware stampa versione, ID dispositivo, stato di rete e indirizzo dell'interfaccia.

## Pannello Sistema

`http://cerebro.local` → **Sistema** riassume tutto quello che serve per capire dov'è il problema:

- **Prestazioni**: carico del task principale (percentuale di tempo speso a lavorare), media del minuto,
  picco dall'avvio, grafico degli ultimi 60 secondi, cicli al secondo, durata media e massima del ciclo,
  stack libero, heap minimo storico e blocco heap più grande;
- stato di Ethernet, WiFi, hotspot e orologio;
- stato dei due client MQTT con l'ultimo errore riportato;
- statistiche del bus: frame inviati, risposte valide, errori, ultimo errore;
- tabella delle schede con stato online, maschera delle uscite e temperatura letta;
- console per inviare frame grezzi.

## Problemi comuni

### Il dispositivo non risponde su `cerebro.local`

1. Verifica il led del connettore Ethernet e l'IP assegnato dal router.
2. Prova con l'indirizzo IP: `http://192.168.1.x`.
3. Android e alcune reti aziendali bloccano mDNS: usa l'IP o assegna un indirizzo statico.
4. Se hai cambiato hostname, il nome è `<hostname>.local`.

### L'hotspot non compare

L'hotspot parte solo se **non** c'è connettività (dopo 20 secondi, se c'è una rete configurata) e se «Apri l'hotspot se non c'è
connettività» è attivo. Con il cavo Ethernet collegato non si accende: scollegalo per farlo apparire, o
riattivalo dall'interfaccia.

### «Nessuna risposta dal bus»

In ordine di probabilità:

1. **Cablaggio invertito**: il TX del gateway va sull'RX della scheda.
2. **Indirizzo sbagliato**: controlla i dip-switch e il campo *Indirizzo* nella configurazione.
3. **Baudrate diverso**: il protocollo standard è 9600 8N1.
4. **RS485 senza pin DE/RE**: se il bus è RS485 il transceiver resta muto finché non abiliti DE/RE.
5. **Massa non comune** tra alimentatore del gateway e delle schede.

Prova con il polling grezzo (indirizzo 1):

```bash
curl -X POST http://cerebro.local/api/frame -H 'Content-Type: application/json' \
  -d '{"hex":"49 01 40 00 00 00 00 00 00 00 00 00 00 46"}'
```

Se `responseHex` è vuoto il problema è fisico o di indirizzo; se arriva una risposta ma i comandi
falliscono, controlla tipo di scheda e numero di canale.

### «Salvataggio configurazione fallito» / le impostazioni spariscono al riavvio

Vuol dire che il filesystem non è montato: in *Sistema → Stato* la voce **Filesystem** riporta
`NON montato`. Succedeva con i firmware precedenti alla 0.2.0, che cercavano la partizione dati con
l'etichetta sbagliata. Aggiorna il firmware; se il problema resta, riflasha `sheltr-esp-merged.bin` da
seriale (riscrive anche la tabella delle partizioni) oppure esegui un `erase_flash` prima del flash.

### Non riesco ad aprire Configurazione o Sistema

Sono protette dalla stessa password (di fabbrica `Algo1962`). Se l'hai cambiata e non la ricordi, l'unica
via è il ripristino: riflasha il firmware ed esegui `erase_flash` per cancellare la configurazione
salvata.

### Un dispositivo Zigbee rimosso non esce dalla sua rete

Se dormiva o era spento non ha sentito l'ordine di uscire: sparisce subito dal gateway, e appena si rifà vivo gli viene
ripetuto. Non rientra nell'elenco finché non si riapre l'abbinamento. Per usarlo subito altrove, fai il suo ripristino.

### Lo stato nell'interfaccia non cambia

- Il polling ciclico è a 60 s: premi **Aggiorna** per forzarlo.
- Se il polling è impostato a 0 il gateway aggiorna lo stato solo dopo i comandi.
- Se una scheda risulta `offline` le sue tile restano all'ultimo valore noto.

### Home Assistant non vede le entità

1. In *Sistema* verifica «MQTT locale: connesso».
2. Controlla che il prefisso discovery coincida con quello dell'integrazione MQTT (default
   `homeassistant`).
3. Ascolta i topic: `mosquitto_sub -t 'homeassistant/#' -v`.
4. Se avevi entità vecchie, cancella i retained di discovery non più validi.

### Il gateway non compare nel portale

- *Configurazione → Portale Smart Domo Cerebro* mostra lo stato: **Collegamento…** con l'ultimo errore vuol dire che il
  portale non è raggiungibile (indirizzo, porta 7700 chiusa da un firewall, rete senza internet).
- **la linea RS485 del modulo è ferma** (Cerebro Remote): a riposo sta a 0 invece che a 1, e il gateway non sente nessuno.
  Controlla prima che ci siano i 12 V (dalla sola USB il modulo non si accende), poi i fili A e B: se sono scambiati il
  portale vede il modulo, che ci arriva con la sua SIM, ma non le schede né il gateway. A corrente tolta scambia i piedini
  1 e 2 del connettore bianco, mai il 3 e il 4 (12 V). Lo stesso succede con una scheda al contrario sul connettore verde.
- Con il modulo DR154: il modulo deve avere la configurazione unica del portale e la stessa velocità
  seriale impostata qui (9600 di default; nel portale, pagina del DR154 → *Diagnostica* → *Seriale del
  modulo*). Sul Cerebro Remote controlla che sia sul **connettore bianco**, non sul verde.
- **Rifiutato**: il portale conosce questo gateway con un'altra chiave (per esempio dopo un ripristino di
  fabbrica). Nel portale apri il gateway e premi *Impostazioni → Abbina di nuovo*.

### OTA fallito

- Carica il file `-firmware.bin` del tuo modello (`sheltr-esp-…` per Cerebro ETH S3, `cerebro-remote-c6-…` o
  `cerebro-remote-s3-…` per Cerebro Remote, secondo il modulo), non il `-merged.bin`.
- Controlla lo spazio libero della partizione OTA in *Sistema*.
- Se il dispositivo si riavvia senza aggiornarsi, riflasha da seriale: la configurazione resta salvata su
  LittleFS.

### Ripartire da zero

*Sistema → Manutenzione → Ripristino configurazione* riporta ai valori di fabbrica mantenendo la rete.
Per cancellare davvero tutto (inclusa la configurazione salvata):

```bash
esptool.py --chip esp32s3 --port /dev/ttyUSB0 erase_flash
```

## Segnalare un problema

Apri una issue su <https://github.com/filippobenozzi/sheltr-esp/issues> allegando:

- versione firmware (in *Sistema*),
- output di `curl http://cerebro.local/api/system`,
- log seriale dell'avvio,
- descrizione del bus (TTL o RS485, numero e tipo di schede).
