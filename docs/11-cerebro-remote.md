# 11 · Cerebro Remote

Versione del gateway per la scheda **Cerebro Remote** (PCB «USR_Backup»): display, RS485, orologio,
batteria di riserva e un secondo micro che fa da **coordinatore Zigbee**. Non ha l'Ethernet: sta in rete
via WiFi. Tutto il resto (schede, stanze, sequenze, MQTT, portale) è identico a Cerebro Lite.

| Sigla | Componente | Compito |
|---|---|---|
| U1 | ESP32-C6-Zero | gateway: WiFi, interfaccia, bus, display |
| U6 | Seeed XIAO ESP32-C6 | coordinatore Zigbee |
| — | MAX13487 | bus RS485 (direzione automatica) |
| — | SH1106 128×64, DS3231 | display e orologio, sullo stesso I2C |

U1 e U6 si parlano su una seriale interna a 115200 baud.

> La C3-Zero ha la stessa impronta ma **non** si può montare al posto della C6-Zero: il relè K1 cadrebbe sul
> pin di BOOT (il chip resterebbe in download a ogni accensione) e l'I2C sui pin della USB.

## Installazione

I due micro si programmano **uno alla volta**, ciascuno dalla propria USB, dalla
[pagina di flash](https://filippobenozzi.github.io/sheltr-esp/) oppure da riga di comando:

```bash
# U1, gateway
pio run -d boards/cerebro-remote -e cerebro-remote-c6 -t upload

# U6, coordinatore Zigbee
pio run -d boards/zigbee-coordinator -t upload
```

Il gateway poi si aggiorna da solo da *Sistema → Aggiornamento firmware*. Il coordinatore no: si aggiorna
dalla sua USB.

Sulla console USB di U1 (115200 baud) si leggono versione, ID del dispositivo e indirizzo dell'interfaccia.

Su quella di U6 si vede se i due micro si parlano: `Linea dal gateway: presente` vuol dire che U1 è acceso,
`Il gateway si e' presentato` che i suoi messaggi arrivano. Se questa riga si **ripete** ogni 3 secondi è U1 a
non ricevere le risposte.

## Display

| Situazione | Cosa mostra |
|---|---|
| Nessuna rete configurata, o rete non raggiungibile | nome e **password dell'hotspot**, indirizzo `192.168.4.1` |
| In rete | nome del WiFi, **IP locale**, `cerebro.local`, dispositivi Zigbee |
| Abbinamento in corso | conto alla rovescia e ultimo dispositivo trovato |

In alto data e ora, in basso alimentazione (`RETE` o `BATTERIA`) e temperatura della sonda sulla scheda.

La password dell'hotspot è in chiaro sul display: chi vede il quadro può entrare nella configurazione
quando il dispositivo è senza rete. Si cambia in *Sistema → Rete*.

## Primo avvio

1. Il display mostra l'hotspot `Cerebro-XXXX` e la sua password: collegati col telefono.
2. Si apre da sola la pagina di configurazione, col pannello **Collega il dispositivo al WiFi**.
3. Scegli la rete, scrivi la password, premi **Collega**.
4. Il display passa a mostrare l'IP sulla rete di casa e l'hotspot si spegne.

## Zigbee

In *Configurazione → Dispositivi Zigbee*:

1. premi **Aggiungi dispositivo**: la rete resta aperta 3 minuti;
2. metti il dispositivo in abbinamento (di solito tenendo premuto il suo pulsante per 5–10 secondi);
3. quando compare nell'elenco è già una **scheda del protocollo**: dagli un nome, e assegna la stanza
   nella sezione *Schede*.

### Come viene convertito

Ogni dispositivo prende un indirizzo libero a partire da **200** (modificabile) e da lì in poi risponde ai
frame AlgoDomo come una scheda vera.

| Dispositivo Zigbee | Scheda | Comandi |
|---|---|---|
| Lampadina on/off, presa, relè (fino a 8 canali) | Luci | `0x51`–`0x54`, `0x65`–`0x68`, `0x57` |
| Lampadina o modulo dimmerabile | Dimmer | `0x5B`, livelli 0–9 |
| Tapparella, tenda | Tapparelle | `0x5C` |
| Termostato, valvola termostatica (Zigbee standard o [Tuya](#termostati-tuya)) | Termostato | `0x5A`, `0x6B` |
| Sensore di temperatura | Sonda | solo lettura nel polling `0x40` |
| Pulsante, telecomando, contatto, movimento, allagamento | — | invia lo scenario `AAnn` scelto |

I comandi arrivano da ovunque: interfaccia, Home Assistant, portale, sequenze, profili orari e anche dal
**bus RS485**, dove il gateway risponde per conto dei dispositivi Zigbee. Un comando risulta confermato
solo quando il dispositivo ha risposto.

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
- le ultime letture sono salvate, così dopo un'interruzione di corrente si vedono subito.

Per provare il collegamento senza cambiare niente, apri la console USB dello XIAO (115200 baud) e premi `p`: a
ogni termostato a batteria viene riscritto il setpoint che ha già, e la console dice dopo quanti millisecondi e
quanti invii ha confermato.

Un modello fuori tabella resta «Non riconosciuto», ma l'interfaccia mostra il suo nome e i dati che invia
(per esempio `1=1 16=205 24=198`): di solito bastano per aggiungerlo. Gli altri dispositivi Tuya proprietari
(tapparelle, sensori, interruttori `TS0601`) non sono ancora supportati.

### Limiti

- Fino a 32 dispositivi.
- Il protocollo ha 10 livelli di dimmer e un dimmer per indirizzo.
- Dei dispositivi **Tuya proprietari** (`TS0601`) sono supportati solo i termostati in tabella.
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

## Pin (U1, ESP32-C6-Zero)

| Funzione | GPIO |
|---|---|
| RS485 TX / RX | 17 / 16 |
| Verso U6 TX / RX | 4 / 5 |
| I2C SDA / SCL (display, DS3231) | 15 / 14 |
| Sonda Dallas | 20 |
| Presenza rete elettrica | 0 |
| Ingressi 1 / 2 (optoisolati) | 2 / 1 |
| Tasti 1 / 2 / 3 | 3 / 22 / 21 |
| Relè 1 / 2 | 19 / 18 |

I tasti e i due ingressi sono gli ingressi digitali 1–5 e si assegnano come su Cerebro Lite. I relè sulla
scheda per ora restano spenti: nessuna funzione li usa.

Sul PCB attuale RX del transceiver, sonda Dallas e I2C hanno le resistenze o l'uscita a **5 V**, mentre i pin
del C6 reggono 3,3 V: funziona, ma va corretto nella prossima revisione (alimentazione a 3,3 V o
traslatori di livello).
