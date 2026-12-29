# 01 · Installazione

## Flash dal browser (consigliato)

1. Apri <https://filippobenozzi.github.io/sheltr-esp/> con **Chrome**, **Edge** o **Opera** su desktop
   (Web Serial non è disponibile su Safari, Firefox e browser mobili).
2. Collega la T-ETH-Lite ESP32S3 al computer.
3. Premi **Installa Cerebro ETH S3**, scegli la porta seriale e conferma.
4. Al termine la scheda si riavvia da sola: la pagina mostra anche il log seriale se lasci la porta aperta.

La pagina scrive l'immagine completa (`bootloader` + tabella partizioni + applicazione) a offset `0x0`,
quindi funziona anche su una scheda vergine.

## La scheda non compare tra le porte

La T-ETH-Lite ESP32S3 **non ha un convertitore USB-seriale a bordo**. Hai due strade:

| Metodo | Come |
|---|---|
| **USB nativo dell'ESP32-S3** | Collega `USB_D+` / `USB_D-` / `GND` / `5V` del connettore P2 a una presa USB. L'S3 espone il proprio USB-Serial/JTAG e appare come porta seriale. |
| **Programmatore esterno** | CH340 / CP2102 / FT232 sui pin `TXD` (GPIO43), `RXD` (GPIO44), `GND`, `5V` del connettore P3. |

Se il chip non entra in modalità download: tieni premuto `IO0`, premi e rilascia `RST`, poi rilascia `IO0`.

## Flash da riga di comando

```bash
pip install esptool
esptool.py --chip esp32s3 --port /dev/tty.usbserial-0001 --baud 921600 write_flash 0x0 sheltr-esp-merged.bin
```

Il file `sheltr-esp-merged.bin` si scarica dalla pagina di flash
(`/firmware/sheltr-esp-merged.bin`) o dalle [release](https://github.com/filippobenozzi/sheltr-esp/releases).

Per partire da una flash pulita:

```bash
esptool.py --chip esp32s3 --port /dev/tty.usbserial-0001 erase_flash
```

## Aggiornamento dal portale (consigliato)

I firmware nuovi stanno sul portale, `smartdomocerebro.it`. Un gateway con una rete sua (Wi-Fi o cavo) si aggiorna in
due modi:

- **da qui**: *Sistema → Aggiornamento firmware* mostra la versione installata e **Controlla aggiornamenti**; se sul
  portale ce n'è una più nuova compare **Scarica e aggiorna**, con l'avanzamento e il riavvio alla fine;
- **dal portale**, anche a distanza: nella pagina del gateway, il pulsante **Aggiorna**.

- Si confronta il **numero di versione**: si propone solo una versione più nuova di quella installata.
- Il controllo automatico gira ogni 12 ore (configurabile, 0 = solo manuale) e non installa niente da solo.
- Il download scrive nella partizione OTA inattiva da un task dedicato: l'interfaccia resta raggiungibile. Prima di
  usarlo il gateway ne controlla dimensione e impronta SHA-256. La configurazione salvata non viene toccata.
- Chi ospita un portale suo ne scrive l'indirizzo in `update.server` (di fabbrica `smartdomocerebro.it`; con `http://`
  davanti si usa una connessione in chiaro, per le prove).
- Un gateway che esce **solo attraverso il DR154** non può scaricarlo (dalla seriale passano solo i messaggi del
  portale): si collega al Wi-Fi per il tempo dell'aggiornamento, oppure si usa la USB.

> La connessione è HTTPS **senza verifica del certificato**: senza orologio sincronizzato la validazione fallirebbe al
> primo avvio. L'impronta protegge da un file rovinato o incompleto, non da qualcuno che si metta in mezzo alla rete:
> se la rete non è affidabile, usa la USB o il caricamento a mano.

**Dalla 0.7.1 o precedenti**: quei firmware cercano ancora gli aggiornamenti nelle release di GitHub. Il primo passaggio
alla 0.8.0 si fa quindi da *Sistema → Aggiornamento firmware* del gateway, o via USB; da lì in poi vale quanto sopra.

## Aggiornamento OTA manuale

Dall'interfaccia web: **Sistema → Aggiornamento firmware**, seleziona `sheltr-esp-firmware.bin`
(**non** il file `merged`) e premi *Aggiorna*. Il dispositivo scrive la partizione OTA inattiva e si
riavvia; la configurazione salvata resta intatta.

> **Nessuna sequenza di tasti**: BOOT+RST serve solo al flash da seriale. L'aggiornamento OTA passa dalla
> rete e non tocca la modalità download. La pagina mostra la **barra di avanzamento**, poi «scrittura
> della flash», quindi attende il riavvio e **si ricarica da sola** sulla nuova versione.

Se invece stai flashando **da seriale** e vuoi evitare la sequenza manuale a ogni upload, l'unica strada è
cablare le due linee di controllo del convertitore USB-seriale: **DTR → IO0** e **RTS → RST**. Con quelle
collegate, `esptool` e la pagina di flash mettono la scheda in download mode da sole. Senza, la sequenza va
fatta a mano perché la T-ETH-Lite non ha il circuito di auto-reset a bordo.

Da riga di comando:

```bash
curl -F "firmware=@sheltr-esp-firmware.bin" http://cerebro.local/api/system/ota
```

Con autenticazione attiva aggiungi `-H "Authorization: Bearer <token>"`.

## Layout della flash

| Partizione | Offset | Dimensione | Uso |
|---|---|---|---|
| `nvs` | `0x9000` | 20 kB | dati di sistema |
| `otadata` | `0xe000` | 8 kB | selezione partizione attiva |
| `app0` | `0x10000` | 4 MB | applicazione |
| `app1` | `0x410000` | 4 MB | applicazione OTA |
| `littlefs` | `0x810000` | ~7,9 MB | `config.json` |
| `coredump` | `0xFF0000` | 64 kB | dump in caso di crash |

L'interfaccia web non occupa spazio nel filesystem: viene compressa in gzip e incorporata nel binario
dell'applicazione, così un solo file basta per avere firmware e UI aggiornati insieme.
