# 11 · Cerebro Remote

Versione del gateway per la scheda **Cerebro Remote** (PCB «USR_Backup»): display, RS485, orologio,
batteria di riserva e un secondo micro che fa da **coordinatore Zigbee**. Non ha l'Ethernet: sta in rete
via WiFi, e raggiunge il portale col WiFi oppure con un modulo 4G DR154. Tutto il resto (schede, stanze, sequenze, MQTT, portale) è identico a Cerebro ETH S3.

| Sigla | Componente | Compito |
|---|---|---|
| U1 | ESP32-C6-Zero o ESP32-S3-Zero | gateway: WiFi, interfaccia, bus, display |
| U6 | Seeed XIAO ESP32-C6 | coordinatore Zigbee |
| — | MAX13487 | bus RS485 (direzione automatica) |
| — | SH1106 128×64, DS3231 | display e orologio, sullo stesso I2C |

U1 e U6 si parlano su una seriale interna a 115200 baud.

Al posto di U1 vanno due moduli con la stessa impronta, ognuno col suo firmware: **Cerebro Remote C6** (ESP32-C6-Zero,
quello collaudato) e **Cerebro Remote S3** (ESP32-S3-Zero, stesse funzioni, **non ancora provato su una scheda vera**).

> La C3-Zero ha la stessa impronta ma **non** si può montare al posto loro: il relè K1 cadrebbe sul
> pin di BOOT (il chip resterebbe in download a ogni accensione) e l'I2C sui pin della USB.

## Installazione

I due micro si programmano **uno alla volta**, ciascuno dalla propria USB, dal
portale (*Tools → Firmware*, che aggiornando tiene la configurazione) oppure da riga di comando:

```bash
# U1, gateway: secondo il modulo montato
pio run -d boards/cerebro-remote -e cerebro-remote-c6 -t upload
pio run -d boards/cerebro-remote -e cerebro-remote-s3 -t upload

# U6, coordinatore Zigbee
pio run -d boards/zigbee-coordinator -t upload
```

Il gateway poi si aggiorna dal portale: da *Sistema → Aggiornamento firmware* o, a distanza, dalla sua pagina nel
portale. Il coordinatore no: si aggiorna dalla sua USB.

Sulla console USB di U1 (115200 baud) si leggono versione, ID del dispositivo e indirizzo dell'interfaccia.

Su quella di U6 si vede se i due micro si parlano: `Linea dal gateway: presente` vuol dire che U1 è acceso,
`Il gateway si e' presentato` che i suoi messaggi arrivano. Se questa riga si **ripete** ogni 3 secondi è U1 a
non ricevere le risposte.

## Display e tasti

| Situazione | Cosa mostra |
|---|---|
| Nessuna rete configurata, o rete non raggiungibile | nome e **password dell'hotspot**, indirizzo `192.168.4.1` |
| In rete | nome del WiFi, **IP locale**, `cerebro.local`, dispositivi Zigbee |
| Tasto centrale tenuto premuto | conto alla rovescia, poi il [pairing Zigbee](#pairing-coi-tasti) |
| Pairing Zigbee | tempo che resta, poi dispositivo trovato e **indirizzo AlgoDomo** che ha preso |
| Pagine a scelta | [termostati, prese, sonde e informazioni](#pagine-del-display), una per pagina |
| Tre tasti premuti insieme | conto alla rovescia del [riavvio](#riavvio-coi-tasti) |

Una **guida in PDF** con tutte le schermate, in formato A5, si scarica dal portale (*Tools → Firmware*) e dalla pagina del
gateway (*Configurazione → Display e tasti*).

Nelle schermate di rete ci sono in alto giorno e ora, in basso alimentazione (`RETE`, `BATTERIA` o `USB`) e temperatura della sonda sulla scheda.

La password dell'hotspot è in chiaro sul display: quando il dispositivo è senza rete chi vede il quadro può comandare la
casa; per il resto, WiFi compreso, serve la password di Configurazione. Quella dell'hotspot si cambia in *Configurazione → Rete*.

### Pagine del display

In *Configurazione → Display e tasti* scegli **Pagine a scelta** e spunta che cosa vedere, fra schede sul bus, dispositivi
Zigbee, relè e sonda a bordo. Ognuno ha la sua **pagina**; in fondo se ne aggiunge una con le informazioni.

| Pagina | Cosa mostra | Centrale | Sinistro e destro |
|---|---|---|---|
| **Termostato** | temperatura in grande, setpoint, fiamma o fiocco di neve | accende e spegne | − e + di mezzo grado (tenuti premuti, scorrono) |
| **Presa, luce, relè** (dalla 0.9.6) | interruttore, *ACCESO* o *SPENTO* | accende e spegne | pagina prima e pagina dopo |
| **Sonda** (dalla 0.9.6) | temperatura in grande | — | pagina prima e pagina dopo |
| **Informazioni** (dalla 0.9.6) | rete, nome e IP, portale, dispositivi Zigbee, corrente, versione | — | pagina prima e pagina dopo |

Sinistro e destro **insieme** passano sempre alla pagina dopo; tenendone premuto uno, ogni tocco dell'altro ne passa una.
Dove i due tasti cambiano pagina, in basso ci sono **‹** e **›** al posto di − e +.

Sui termostati una **fiamma** dice che sta riscaldando, un **fiocco di neve** che sta raffrescando; in pausa non c'è niente.
A sinistra compare una pila quando manca la corrente e si va a batteria. In fondo c'è l'**indirizzo di rete**, che lascia il
posto agli avvisi (*Invio tra poco*, *Non risponde*, *Non collegato*), e a destra i pallini delle pagine. Dopo un riavvio
si riparte dalla prima.

La temperatura scelta parte **dopo 3 secondi** di pausa, come dall'interfaccia web, fra 5 e 30 °C. Accendendo con un
valore appena scelto parte subito quello; spegnendo lo si annulla; cambiando pagina parte subito. Una presa cambia subito.

Con le pagine attive i tasti non fanno scattare gli ingressi 3–5.

### Pairing coi tasti

Tieni premuto il **tasto centrale**: dopo un secondo il display conta da 10 a 0 e apre il pairing Zigbee per 3 minuti
(dalla 0.9.4). Vale con qualunque schermata.

- **Lasciandolo prima** dello zero il pairing non si apre, e per 15 secondi si vedono rete e indirizzo IP. Se la rete Zigbee
  non è pronta si vedono subito.
- Quando un dispositivo si collega compare **Trovato!**; appena è riconosciuto si leggono il **nome** e l'**indirizzo
  AlgoDomo**. Un pulsante o un sensore non ha indirizzo, ma uno scenario. Se se ne abbina più di uno, resta l'ultimo.
- Un tocco al tasto centrale chiude. Altrimenti il risultato resta un minuto dopo la fine del pairing.
- Intanto − e + non cambiano il termostato. Le stesse schermate compaiono aprendo il pairing dalla pagina web.

Per questo, col display sulla rete, la sequenza del tasto centrale parte quando lo si lascia, entro un secondo.

### Riavvio coi tasti

Premi i tre tasti insieme e tienili **10 secondi**: il display conta da 10 a 0 e il gateway si riavvia, coordinatore
Zigbee compreso (dalla 0.9.0). Lasciandone uno prima, non succede niente. Funziona con qualunque schermata, e anche se
il display non risponde. Intanto i tasti non comandano il termostato né fanno partire sequenze: per questo la sequenza
di un tasto parte quando lo si lascia, o dopo mezzo secondo se lo si tiene premuto.

Col riavvio i relè a bordo si aprono per qualche secondo; poi quelli con [**Ricorda lo stato**](#ricorda-lo-stato) tornano
com'erano, gli altri restano spenti.

## Alimentazione e batteria

La scheda sente se ci sono i 12 V, ma non se una batteria è collegata: se c'è, dillo in *Configurazione →
Alimentazione* con **Batteria di riserva montata**. La barra in alto mostra **Rete**, **Batteria** o, senza batteria
dichiarata e senza 12 V, **USB**.

Con **Avvisami quando manca la corrente e quando torna** il gateway manda una notifica se l'interruzione dura almeno
10 secondi, e un'altra quando la corrente torna, con la durata. La manda il portale (push, email, Telegram); se il
portale non si raggiunge entro 45 secondi parte via email, se è configurata. Se non c'è nessuna strada (col blackout si
spegne anche il router) l'avviso resta in coda e parte appena si può, con l'ora giusta. Col **DR154**, che la scheda
alimenta anche a batteria, arriva subito.

I due interruttori ci sono anche nel portale (pagina del gateway → *Impostazioni → Mancanza di corrente*): si cambiano da
una parte o dall'altra.

## Connettori del bus e del DR154

I due connettori portano lo stesso RS485, ma **12 V e GND sono scambiati**:

| Piedino | J6, bianco (sotto la USB di U1): DR154 | J5, verde (vicino allo XIAO): schede |
|---|---|---|
| 1 | B | B |
| 2 | A | A |
| 3 | GND | +12 V |
| 4 | +12 V | GND |

> Un cavo dritto fra il bianco e il verde mette in **corto** l'alimentazione.

Il DR154 e le schede stanno quindi sulla stessa linea, a **9600 8N1**: il gateway li fa parlare uno alla volta
([come](07-portale-cerebro.md#sullo-stesso-bus-delle-schede)).

## Primo avvio

1. Il display mostra l'hotspot `Cerebro-XXXX` e la sua password: collegati col telefono.
2. Si apre da sola la pagina: metti la [password di Configurazione](03-configurazione.md#password-di-configurazione-e-sistema)
   e si apre la sezione **Rete**, sul WiFi.
3. Scegli la rete, scrivi la password, premi **Collega**.
4. Il display passa a mostrare l'IP sulla rete di casa e l'hotspot si spegne.

## Zigbee

In *Configurazione → Dispositivi Zigbee*:

1. premi **Aggiungi dispositivo**, o tieni premuto il [tasto centrale](#pairing-coi-tasti): la rete resta aperta 3 minuti;
2. metti il dispositivo in abbinamento (di solito tenendo premuto il suo pulsante per 5–10 secondi);
3. quando compare nell'elenco è già una **scheda del protocollo**: dagli un nome, e assegna la stanza
   nella sezione *Schede*. Il suo **indirizzo AlgoDomo** si legge accanto al nome.

**Rimuovi** toglie il dispositivo e la sua scheda. Prima di farlo dice a che cosa è collegato e che fine fa:

| Collegamento | Che cosa succede |
|---|---|
| pagina del display | viene tolta; se era l'unica torna la schermata di rete e i tasti tornano ingressi |
| azioni in una sequenza | spariscono; le attese restano, così il resto parte agli stessi tempi |
| sequenza che comandava solo quello | resta, ma vuota: non fa più niente |
| orari del dispositivo | eliminati |
| pulsante o sensore che avvia una sequenza | la sequenza resta, ma da lì non parte più |

Un dispositivo a batteria che dorme può non sentire l'ordine di uscire: sparisce subito dall'elenco, e quando si sveglia
gli viene ripetuto. Rientra solo riabbinandolo. Se l'abbinamento era aperto, rimuovendo un dispositivo si chiude.

### Come viene convertito

Ogni dispositivo prende un indirizzo libero a partire da **200** (modificabile) e da lì in poi risponde ai
frame AlgoDomo come una scheda vera.

| Dispositivo Zigbee | Scheda | Comandi |
|---|---|---|
| Lampadina on/off, relè (fino a 8 canali) | Luci | `0x51`–`0x54`, `0x65`–`0x68`, `0x57` |
| **Presa**, multipresa (un canale per presa) | Luci: si usa come un interruttore | come sopra |
| Lampadina o modulo dimmerabile | Dimmer | `0x5B`, livelli 0–9 |
| Tapparella, tenda | Tapparelle | `0x5C` |
| Termostato, valvola termostatica (Zigbee standard o [Tuya](#termostati-tuya)) | Termostato | `0x5A`, `0x6B` |
| Sensore di temperatura | Sonda | solo lettura nel polling `0x40` |
| Pulsante, telecomando, contatto, movimento, allagamento | — | invia lo scenario `AAnn` scelto |

Una presa resta un interruttore anche se dichiara la luminosità, come fanno quelle IKEA e Innr; diventa un dimmer solo se è
davvero una presa regolabile. Prima della 0.9.4 quelle finivano fra i dimmer: aggiornato il coordinatore Zigbee, che si
aggiorna solo dalla sua USB, si riconoscono da sole. Il nome che avevano già resta.

I comandi arrivano da ovunque: interfaccia, Home Assistant, portale, sequenze, profili orari e anche dal
**bus RS485**, dove il gateway risponde per conto dei dispositivi Zigbee.

**Conferma e polling** (dalla 0.9.5). Un comando risulta confermato quando il dispositivo lo conferma, oppure quando il suo
stato è quello richiesto: non tutti mandano la conferma, quindi dopo 0,4 secondi il coordinatore lo rilegge, fino a tre
volte. Se entro 2,5 secondi non risulta eseguito, il comando è fallito. Il polling (`0x40`) non risponde a memoria: chiede lo
stato al dispositivo e risponde al massimo in 0,4 secondi. Fanno eccezione i dispositivi a batteria, che dormono, i Tuya, che
raccontano da soli ogni cambiamento, e le tapparelle, che nel polling non hanno uno stato.

Un pulsante o un sensore non ha indirizzo: quando scatta manda sul bus lo scenario `AAnn` impostato e fa
partire le sequenze con lo stesso «Comando bus».

### Termostati Tuya

I termostati che si presentano come `TS0601` non usano i comandi Zigbee standard ma un protocollo proprietario
(cluster `0xEF00`) in cui ogni modello numera le grandezze a modo suo. Il coordinatore conosce oltre cento
modelli, che riconosce dal nome del produttore (`_TZE204_…`): la tabella è in
[`tuya.cpp`](../boards/zigbee-coordinator/src/tuya.cpp) e segue le definizioni pubbliche di Zigbee2MQTT.

Fra gli altri: Beok BOT-R9V-ZB (`_TZE204_wc2w9t1s`), Moes/Beca BHT-002, Beca BHT-209, Avatto ZWT100, ZWT198,
TGM50, Engo E25/E40, e le valvole Avatto ME168, TRV601/602, TR-M2Z/TR-M3Z.

- Il setpoint **0** spegne il termostato, un valore qualsiasi lo riaccende.
- Se sul termostato è attivo il programma settimanale, il setpoint inviato dal gateway lo porta in **manuale**:
  altrimenti durerebbe solo fino alla fascia oraria successiva.
- Alcuni modelli (BHT-002) lavorano a gradi interi: 21,5 diventa 22.
- *Estate* è accettato solo dai modelli che comandano anche il freddo. Negli altri il selettore
  INVERNO/ESTATE non compare, né sulla tile né nei profili orari.
- L'icona di accensione sulla tile è verde quando il termostato è acceso e grigia quando è spento; da spento la
  tile mostra in grigio la temperatura a cui si riaccenderà.
- L'orologio del termostato viene regolato dal gateway, se il gateway ha l'ora (internet o DS3231).

**Termostati a batteria.** Dormono quasi sempre e si svegliano ogni pochi secondi, quindi il coordinatore
risponde subito al gateway e cura la consegna per conto suo:

- ogni comando si ripete finché il termostato non lo conferma ripetendo il valore: dopo 4 secondi, poi 8, poi
  una volta al minuto per un quarto d'ora. Sul BOT-R9V la conferma arriva di solito in 1-2 secondi;
- i comandi partono uno alla volta (acceso, modo, setpoint) e quello nuovo sostituisce quello vecchio;
- se il termostato rifiuta il valore, o non conferma mai, l'interfaccia torna a mostrare quello vero;
- **appena rientra in rete** (pile cambiate, blackout) racconta tutto da solo per una decina di secondi. In quel
  momento non gli si invia niente: il BOT-R9V, se disturbato, può riavviarsi in continuazione. Un comando dato
  allora parte appena ha finito, al massimo dopo un minuto o poco più;
- se si riavvia più di tre volte in dieci minuti lo si lascia tranquillo per cinque;
- le ultime letture sono salvate, così dopo un'interruzione di corrente si vedono subito. Dalla 0.9.5 anche se **stava
  scaldando**: circa un minuto dopo il riavvio gli si chiede com'è adesso, e se in dieci minuti non lo dice risulta fermo.

Per provare il collegamento senza cambiare niente usa **Prova di consegna** nel [menu seriale](#menu-seriale): a
ogni termostato a batteria viene riscritto il setpoint che ha già, e la console dice dopo quanti millisecondi e
quanti invii ha confermato.

Un modello fuori tabella resta «Non riconosciuto», ma l'interfaccia mostra il suo nome e i dati che invia
(per esempio `1=1 16=205 24=198`): di solito bastano per aggiungerlo. Gli altri dispositivi Tuya proprietari
(tapparelle, sensori, interruttori `TS0601`) non sono ancora supportati.

### Antenna

Lo XIAO ESP32-C6 ha un'antenna sulla scheda e un connettore per una esterna. Si sceglie in *Sistema → Rete Zigbee → Antenna*
o dal menu seriale. Vale subito, senza riavviare, e resta anche rifacendo la rete. Prima di scegliere **Esterna** collega
l'antenna: senza, i dispositivi si perdono. Per confrontarle guarda il segnale dei dispositivi (da 0 a 255).

### Menu seriale

Collega la USB dello XIAO al computer e apri la porta con un terminale seriale a **115200 baud**, per esempio:

```bash
pio device monitor -b 115200
```

All'inizio scorrono i messaggi dei dispositivi. Un tasto apre il menu:

| Tasto | Cosa fa |
|---|---|
| 1 | dispositivi: indirizzo, modello, segnale e stato attuale |
| 2 | apre il pairing per 3 minuti, o lo chiude |
| 3 | antenna interna o esterna |
| 4 | rilegge lo stato di tutti |
| 5 | prova di consegna ai termostati a batteria |
| 6 | toglie un dispositivo (chiede conferma) |
| 7 | torna ai messaggi dal vivo |
| 8 | riavvia il coordinatore |
| 9 | rifà la rete da zero (chiede di scrivere `CANCELLA`) |

Esc annulla. Dopo tre minuti senza toccarlo il menu si chiude da solo.

### Limiti

- Fino a 32 dispositivi.
- Il protocollo ha 10 livelli di dimmer e un dimmer per indirizzo.
- Dei dispositivi **Tuya proprietari** (`TS0601`) sono supportati solo i termostati in tabella: niente prese o interruttori.
- Colore e tonalità del bianco delle lampadine non hanno un comando nel protocollo 1.6.
- I dispositivi a batteria dormono: i comandi arrivano in genere in un paio di secondi, ma se il segnale è debole
  o il termostato è appena rientrato in rete possono volerci uno o due minuti.

### Problemi

| Cosa si vede | Cosa fare |
|---|---|
| «Coordinatore assente» | U6 non è programmato o non è alimentato |
| Il dispositivo non compare | riportalo alle impostazioni di fabbrica e riprova a meno di un metro: se è ancora legato a un'altra rete non cerca la nuova |
| «Non riconosciuto» | se è a batteria premi un suo pulsante e poi **Riprova**; se compaiono dei dati come `1=1 16=205` è un Tuya non ancora in tabella |
| Un termostato a batteria torna da solo al valore di prima | non ha confermato il comando in un quarto d'ora, o l'ha rifiutato: controlla pile e distanza con la prova di consegna qui sopra |
| «Non raggiungibile» | è spento o troppo lontano: i dispositivi alimentati dalla rete fanno da ripetitore |

*Sistema → Rete Zigbee → Rifai la rete* scollega tutto e ricomincia da capo.

## Relè e sonda a bordo

*Configurazione → Schede → Relè e sonda a bordo*. Ciascuno dei due relè può essere:

| Uso | Nel controllo |
|---|---|
| **Non usato** | non compare e resta aperto |
| **On / off** | una tile con ON e OFF, come una luce |
| **Termostato** | un termostato che chiude il relè con la temperatura della **sonda a bordo** |

**Mostrala fra i dispositivi** aggiunge anche la sola temperatura, senza comandi. Gli ingressi si mostrano dalla loro
sezione. Tutto compare nelle stanze, fra i preferiti, nei profili orari, nelle sequenze, in Home Assistant e **nel portale**,
con nome e stanza a scelta, sotto a ciascuno dopo aver salvato. Per il bus e per il portale sono schede agli indirizzi 251 (relè 1), 252 (relè 2) e
253 (sonda); se uno è già di una scheda vera, si prende il primo libero sotto. L'**indirizzo AlgoDomo** è scritto accanto a
ogni relè in uso e alla sonda.

Come regola il termostato:

- d'inverno chiude il relè quando la temperatura scende sotto quella scelta del **differenziale** (0,3 °C di fabbrica) e lo
  apre quando la raggiunge; d'estate al contrario;
- fra una commutazione automatica e l'altra passa almeno **un minuto**; un comando vale subito;
- se la **sonda non risponde** il relè si apre e resta aperto finché non torna;
- temperatura scelta e stagione restano sempre, anche senza corrente.

### Ricorda lo stato

Dalla 0.9.8 ogni relè in uso, on / off o termostato, ha l'interruttore **Ricorda lo stato**; c'è anche nel portale, nella
scheda *ESP* del gateway. Vale per un riavvio e per una mancanza di corrente, anche di giorni:

| | Era acceso | Era spento |
|---|---|---|
| **Attivo** | torna acceso (un termostato riprende a regolare) | resta spento |
| **Non attivo** | riparte spento | resta spento |

Di fabbrica è attivo per un termostato e non attivo per un on / off, com'era prima. Lo stato si scrive quando è fermo da due
secondi: un **impulso breve**, come quello di un cancello, non resta mai scritto come «acceso». Un riavvio voluto scrive subito
quello che manca. Cambiando l'uso di un relè si riparte da spento.

> Lascialo spento per i carichi che non devono ripartire da soli quando torna la corrente: pompe, serrature, stufe.


Se la sonda è dentro il quadro legge più caldo della stanza: in *Avanzate* c'è la **correzione** in gradi.

> I relè comandano carichi veri: controlla che portata e collegamento siano adatti, e che la caldaia abbia le sue
> protezioni. Il gateway non sostituisce un termostato di sicurezza.

## Pin (U1)

| Funzione | GPIO su C6-Zero | GPIO su S3-Zero |
|---|---|---|
| RS485 TX / RX | 17 / 16 | 44 / 43 |
| Verso U6 TX / RX | 4 / 5 | 5 / 6 |
| I2C SDA / SCL (display, DS3231) | 15 / 14 | 12 / 13 |
| Sonda Dallas | 20 | 9 |
| Presenza rete elettrica | 0 | 1 |
| Ingressi 1 / 2 (optoisolati) | 2 / 1 | 3 / 2 |
| Tasti 1 / 2 / 3 | 3 / 22 / 21 | 4 / 7 / 8 |
| Relè 1 / 2 | 19 / 18 | 10 / 11 |

I due ingressi e i tasti sono gli ingressi digitali 1–5 e si assegnano come su Cerebro ETH S3 (i tasti, finché il display
non mostra le pagine a scelta). Sul pannello, da sinistra, i tasti sono 3, 2 e 1. I relè si usano da
[Relè e sonda](#relè-e-sonda-a-bordo).

Sul PCB attuale RX del transceiver, sonda Dallas e I2C hanno le resistenze o l'uscita a **5 V**, mentre i pin
dei due moduli reggono 3,3 V: funziona, ma va corretto nella prossima revisione (alimentazione a 3,3 V o
traslatori di livello).
