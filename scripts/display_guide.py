#!/usr/bin/env python3
"""La guida del display in PDF, formato A5: tasti, schermate, pairing Zigbee, riavvio.

    python3 scripts/display_guide.py guida-display.pdf [cartella di sheltr-cloud]

La rifa' scripts/publish.sh a ogni versione e la mette nel portale, in Tools -> Firmware. Le
schermate escono dal codice del display (scripts/display_screens.cpp); i testi sono qui sotto e
vanno aggiornati INSIEME a display e tasti: publish.sh si ferma se quelli sono cambiati dopo.
Dopo averla cambiata, guardare le pagine: quello che non sta nel foglio viene tagliato.

Serve Chrome (lo stampa lui; altrove si indica in CHROME). I caratteri sono quelli del portale,
se le sue librerie sono installate, altrimenti quelli di sistema.
"""
import base64
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
MONTHS = "gennaio febbraio marzo aprile maggio giugno luglio agosto settembre ottobre novembre dicembre".split()


def run(*command, **options):
    return subprocess.run(command, check=True, capture_output=True, text=True, **options).stdout


def screens(work):
    program = work / "screens"
    run(os.environ.get("CXX", "c++"), "-std=c++17", "-I", str(ROOT / "src"), str(ROOT / "scripts/display_screens.cpp"),
        str(ROOT / "src/display_layout.cpp"), "-o", str(program))
    lines = run(str(program)).splitlines()
    return {lines[at]: lines[at + 1:at + 65] for at in range(0, len(lines), 65)}


def drawing(rows):
    """I punti accesi, a strisce orizzontali."""
    path = []
    for y, row in enumerate(rows):
        for strip in re.finditer("1+", row):
            path.append(f"M{strip.start()} {y}h{len(strip.group())}v1h-{len(strip.group())}z")
    return "".join(path)


SCREENS = {}


def screen(name, cls=""):
    return (f'<svg class="screen {cls}" viewBox="-5 -5 138 74" role="img"><rect x="-5" y="-5" width="138" height="74" rx="3" fill="#0b0d10"/>'
            f'<path d="{drawing(SCREENS[name])}" fill="#e8f4ff"/></svg>')


def keys(pressed):
    """I tre tasti visti di fronte; quelli premuti sono pieni. `pressed`: s, c, d."""
    dots = "".join(f'<circle cx="{12 + 24 * i}" cy="12" r="8.5" fill="{"#0f62fe" if k in pressed else "#fff"}" '
                   f'stroke="{"#0f62fe" if k in pressed else "#8d8d8d"}" stroke-width="1.5"/>' for i, k in enumerate("scd"))
    return f'<svg class="keys" viewBox="0 0 72 24">{dots}</svg>'


def annotated(name, marks):
    """La schermata con i numeri attorno: (lato, y del numero, x e y a cui punta)."""
    out = [f'<svg class="annotated" viewBox="-22 -7 172 78"><rect x="-5" y="-5" width="138" height="74" rx="3" fill="#0b0d10"/>'
           f'<path d="{drawing(SCREENS[name])}" fill="#e8f4ff"/>']
    for number, (side, y, x) in enumerate(marks, 1):
        at = -15 if side == "s" else 143
        out.append(f'<path d="M{at} {y}H{x}" stroke="#4589ff" stroke-width=".7"/><circle cx="{at}" cy="{y}" r="5" fill="#0f62fe"/>'
                   f'<text x="{at}" y="{y + 2.2}" text-anchor="middle" font-size="6.4" font-weight="600" fill="#fff">{number}</text>')
    return "".join(out) + "</svg>"


def legend(*items):
    return '<ol class="legend">' + "".join(f"<li>{item}</li>" for item in items) + "</ol>"


def key_row(pressed, title, text):
    return f"<tr><td>{keys(pressed)}</td><td><b>{title}</b>{text}</td></tr>"


def step(number, name, title, text):
    return f'<div class="step">{screen(name)}<div><h3><i>{number}</i>{title}</h3><p>{text}</p></div></div>'


def small(name, title, text):
    return f'<div class="small">{screen(name)}<h3>{title}</h3><p>{text}</p></div>'


def pages(version, date):
    device = (f'<svg class="device" viewBox="0 0 200 178"><rect x="2" y="2" width="196" height="174" rx="8" fill="#fff" stroke="#c6c6c6" stroke-width="1.5"/>'
              f'<svg x="21" y="16" width="158" height="85" viewBox="-5 -5 138 74"><rect x="-5" y="-5" width="138" height="74" rx="3" fill="#0b0d10"/><path d="{drawing(SCREENS["termostato-pagine"])}" fill="#e8f4ff"/></svg>'
              + "".join(f'<circle cx="{x}" cy="130" r="13" fill="#f4f4f4" stroke="#525252" stroke-width="1.5"/><text x="{x}" y="160" text-anchor="middle" font-size="8.5" fill="#525252">{t}</text>'
                        for x, t in ((45, "sinistro"), (100, "centrale"), (155, "destro"))) + "</svg>")
    yield f'''<div class="cover"><p class="brand">Smart Domo Cerebro</p><h1>Display e tasti</h1><p class="lead">Guida rapida del Cerebro Remote</p>
{device}<p class="edition">Firmware {version} · {date}</p></div>'''

    yield f'''<h2>I tre tasti</h2>
<p>Stanno sotto il display. Che cosa fanno dipende da che cosa mostra: si sceglie nella pagina del gateway, in <b>Configurazione → Display e tasti</b>.</p>
<h4>Con le pagine a scelta</h4>
<table>{key_row("c", "Accende e spegne", "Il termostato, la presa, la luce o il relè della pagina.")}
{key_row("s", "Abbassa, o pagina prima", "Sui termostati mezzo grado a ogni tocco, e tenendolo premuto scorre. Sulle altre pagine torna indietro.")}
{key_row("d", "Alza, o pagina dopo", "Sui termostati mezzo grado a ogni tocco. Sulle altre pagine va avanti.")}
{key_row("sd", "Pagina dopo", "Insieme, da qualunque pagina.")}</table>
<h4>Quando il display mostra solo la rete</h4>
<table>{key_row("", "Avviano una sequenza", "Un tocco avvia quella scelta per il tasto in Configurazione → Display e tasti: destro ingresso 3, centrale ingresso 4, sinistro ingresso 5.")}</table>
<h4>Sempre</h4>
<table>{key_row("c", "Tenuto premuto: pairing Zigbee", "Il display conta da 10 a 0. Lasciandolo prima mostra rete e indirizzo.")}
{key_row("scd", "Tutti insieme per 10 secondi: riavvio", "Lasciandone uno prima, non succede niente.")}</table>'''

    yield f'''<h2>Primo avvio</h2>
<div class="step wide">{screen("hotspot")}<div><p>Senza una rete il gateway ne crea una sua. Il display mostra <b>nome</b>, <b>password</b> e <b>indirizzo</b>.</p></div></div>
<ol class="todo"><li>Collega il telefono a quella rete WiFi.</li><li>Si apre da sola la pagina del gateway; se non succede, apri <b>http://192.168.4.1</b>.</li>
<li>Metti la password di Configurazione: la dà chi ha installato il gateway.</li><li>In <b>Rete</b> scegli il WiFi di casa, scrivi la password e premi <b>Collega</b>.</li></ol>
<h3 class="gap">Collegato alla rete di casa</h3>
{annotated("rete", [("s", 4, -1), ("d", 12, 106), ("s", 23, 16), ("d", 36, 114), ("s", 44, 5), ("s", 60, -1), ("d", 60, 128)])}
{legend("Giorno e ora", "Nome del WiFi", "<b>Indirizzo IP</b>: si apre dal browser", "Nome, utile al posto dell’IP", "Dispositivi Zigbee abbinati", "Corrente: rete, batteria o USB", "Temperatura della sonda")}'''

    yield f'''<h2>Il termostato</h2>
<p>In <b>Configurazione → Display e tasti</b> scegli <b>Pagine a scelta</b> e spunta i termostati da comandare: Zigbee, sul bus, o i relè a bordo.</p>
{annotated("termostato-pagine", [("s", 4, -1), ("d", 4, 128), ("s", 22, 28), ("d", 24, 126), ("s", 41, 22), ("d", 47, 127), ("s", 60, 0), ("d", 60, 128)])}
{legend("Nome", "Giorno e ora", "<b>Temperatura</b> della stanza", "<b>Fiamma</b>: riscalda. <b>Fiocco di neve</b>: raffresca. Niente: è in pausa", "Temperatura scelta", "− e + ricordano i tasti", "Indirizzo IP del gateway", "Pagine: quella piena è quella che guardi")}
<h3 class="gap">Cambiare pagina</h3>
<div class="two">{screen("termostato-pagine")}{screen("termostato-seconda")}</div>
<p class="keyline">{keys("sd")}<span>Premi <b>sinistro e destro insieme</b> per passare alla pagina dopo. Dall’ultima si torna alla prima.</span></p>'''

    yield f'''<h2>Prese, sonde e informazioni</h2>
<p>Si scelgono nello stesso elenco dei termostati. Dove in basso ci sono <b>‹</b> e <b>›</b>, il tasto sinistro torna alla pagina prima e il destro va a quella dopo.</p>
<div class="step wide">{screen("presa-accesa")}<div><h3>Presa, luce o relè</h3><p>Un tocco del tasto <b>centrale</b> accende e spegne. Il comando parte subito.</p></div></div>
<div class="step wide">{screen("presa-spenta")}<div><h3>Spenta</h3><p>Se in basso c’è scritto <b>Non collegato</b> la presa non si sente: controlla che abbia corrente e che non sia troppo lontana.</p></div></div>
<div class="step wide">{screen("sonda")}<div><h3>Sonda di temperatura</h3><p>Quella sulla scheda o una Zigbee. Si legge soltanto: il tasto centrale non fa niente.</p></div></div>
<div class="step wide">{screen("informazioni")}<div><h3>Informazioni</h3><p>È sempre l’ultima pagina: rete, indirizzo IP, collegamento al portale, dispositivi Zigbee, corrente e versione del firmware.</p></div></div>'''

    yield f'''<h2>Regolare la temperatura</h2>
<div class="step wide">{screen("termostato-invio")}<div><h3>Parte dopo 3 secondi</h3><p>Finché tocchi i tasti in basso c’è scritto <b>Invio tra poco</b>: il comando parte una volta sola, quando hai finito. Si va da 5 a 30 °C.</p></div></div>
<div class="step wide">{screen("termostato-spento")}<div><h3>Spento</h3><p>Un tocco del tasto centrale lo riaccende. Se intanto hai scelto un’altra temperatura parte subito con quella.</p></div></div>
<div class="step wide">{screen("termostato-nascosto")}<div><h3>Temperatura nascosta</h3><p>Se in Configurazione la temperatura è nascosta, dal display si può solo accendere e spegnere.</p></div></div>
<h4>Avvisi nella riga in basso</h4>
<table class="plain"><tr><td><b>Invio tra poco</b></td><td>Aspetta che tu finisca di regolare.</td></tr>
<tr><td><b>Non risponde</b></td><td>Il comando non è arrivato: riprova. Se succede ancora, controlla corrente o pile.</td></tr>
<tr><td><b>Non collegato</b></td><td>Il dispositivo non si sente più: è spento o troppo lontano.</td></tr>
<tr><td><b>Pila a sinistra</b></td><td>Manca la corrente: il gateway va a batteria.</td></tr></table>'''

    yield f'''<h2>Aggiungere un dispositivo Zigbee</h2>
<p>Prese, luci, valvole, sensori e pulsanti si abbinano dal display, senza telefono.</p>
{step(1, "conto-pairing", "Tieni premuto il tasto centrale", "Dopo un secondo parte il conto da 10 a 0. Se lo lasci prima vedi rete e indirizzo, e il pairing non si apre.")}
{step(2, "pairing", "Metti il dispositivo in abbinamento", "La rete resta aperta 3 minuti. Di solito si tiene premuto il pulsante del dispositivo per 5–10 secondi, finché la spia lampeggia. Tienilo vicino al gateway.")}
{step(3, "pairing-trovato", "Aspetta che venga riconosciuto", "Bastano pochi secondi. Se è a batteria, premi ogni tanto un suo pulsante per tenerlo sveglio.")}
{step(4, "pairing-indirizzo", "Leggi il nome e l’indirizzo", "È l’indirizzo AlgoDomo con cui il dispositivo si riconosce sul bus e nel portale. Un tocco al tasto centrale chiude.")}
<p class="note">Nome, stanza e indirizzo si cambiano nella pagina del gateway, in <b>Dispositivi Zigbee</b> e in <b>Schede</b>.</p>'''

    yield f'''<h2>Che cosa può comparire</h2>
<div class="three">{small("pairing-pulsante", "Pulsante o sensore", "Non ha un indirizzo: quando scatta manda uno scenario, che si sceglie dalla pagina.")}
{small("pairing-sconosciuto", "Non riconosciuto", "Se è a batteria, sveglialo e premi Riprova nella pagina. Alcuni modelli non sono supportati.")}
{small("pairing-niente", "Nessun dispositivo", "Riportalo alle impostazioni di fabbrica e riprova a meno di un metro.")}</div>
<h4>Che cosa diventa</h4>
<table class="plain"><tr><td><b>Presa</b></td><td>Un interruttore on / off, che si può mettere anche sul display. Una multipresa ha un canale per ogni presa.</td></tr>
<tr><td><b>Luce, relè</b></td><td>Un interruttore on / off.</td></tr><tr><td><b>Luce regolabile</b></td><td>Un dimmer.</td></tr><tr><td><b>Tapparella</b></td><td>Su, giù e stop.</td></tr>
<tr><td><b>Termostato, valvola</b></td><td>Un termostato, che si può mettere anche sul display.</td></tr><tr><td><b>Sensore di temperatura</b></td><td>Una sonda, solo da leggere, anche sul display.</td></tr></table>
<h4>Gli indirizzi</h4>
<p>Ogni dispositivo prende da solo il primo indirizzo libero a partire da <b>200</b>. Relè e sonda a bordo usano <b>251</b>, <b>252</b> e <b>253</b>. Se rifai il pairing di un dispositivo senza averlo rimosso, ritrova il suo.</p>'''

    yield f'''<h2>Riavviare il gateway</h2>
<div class="step wide">{screen("conto-riavvio")}<div><h3>{keys("scd")}</h3><p>Tieni premuti <b>tutti e tre i tasti</b> per 10 secondi. Allo zero il gateway si riavvia. Lasciandone uno prima, si annulla.</p></div></div>
<p>Le impostazioni e i dispositivi restano. I relè a bordo si aprono per qualche secondo; poi quelli con <b>Ricorda lo stato</b> tornano com'erano, gli altri restano spenti.</p>
<h2 class="second">Se qualcosa non va</h2>
<table class="plain"><tr><td><b>collegamento…</b></td><td>Cerca il WiFi. Se non lo trova, dopo un po’ mostra la sua rete: vedi «Primo avvio».</td></tr>
<tr><td><b>Zigbee: avvio</b></td><td>Il modulo Zigbee sta partendo: aspetta mezzo minuto.</td></tr>
<tr><td><b>Zigbee: assente</b></td><td>Il modulo Zigbee non risponde: riavvia. Se resta così, chiama chi ha installato il gateway.</td></tr>
<tr><td><b>Zigbee: guasto</b></td><td>La rete Zigbee non è partita: riprova da sola fra poco.</td></tr>
<tr><td><b>- -:- -</b> al posto dell’ora</td><td>Il gateway non ha ancora l’ora: la prende da internet.</td></tr>
<tr><td>Il conto del pairing non parte</td><td>Il modulo Zigbee non è pronto: al suo posto si vede la schermata di rete.</td></tr>
<tr><td>I tasti non regolano</td><td>Se è aperto il pairing, chiudilo col tasto centrale.</td></tr></table>'''


STYLE = '''
@page { size: 148mm 210mm; margin: 0 }
* { box-sizing: border-box } html { -webkit-print-color-adjust: exact }
body { margin: 0; font: 9pt/1.42 "IBM Plex Sans", "Helvetica Neue", Arial, sans-serif; color: #161616 }
.page { position: relative; width: 148mm; height: 210mm; padding: 13mm 12mm 15mm; overflow: hidden; break-after: page } .page:last-child { break-after: auto }
footer { position: absolute; left: 12mm; right: 12mm; bottom: 7mm; display: flex; justify-content: space-between; font-size: 7pt; color: #6f6f6f; border-top: .25mm solid #e0e0e0; padding-top: 1.6mm }
h1 { margin: 0; font-size: 31pt; font-weight: 600; line-height: 1.1 } h2 { margin: 0 0 3mm; font-size: 17pt; font-weight: 600; line-height: 1.2 } h2.second { margin-top: 8mm }
h3 { margin: 0 0 1mm; font-size: 10pt; font-weight: 600 } h3.gap { margin: 6mm 0 2.5mm; font-size: 12pt } h4 { margin: 4.5mm 0 1.5mm; font-size: 8.5pt; font-weight: 600; color: #0f62fe }
p { margin: 0 0 2.5mm } b { font-weight: 600 } svg { display: block } .screen { width: 100% }
table { width: 100%; border-collapse: collapse } td { padding: 1.9mm 0; border-top: .25mm solid #e0e0e0; vertical-align: top } td:first-child { width: 25mm; padding-right: 4mm }
td b { display: block } .plain td:first-child { width: 37mm } .plain b { display: inline } .keys { width: 20mm; height: 6.7mm }
.step { display: grid; grid-template-columns: 51mm 1fr; gap: 5mm; align-items: center; margin-bottom: 4mm } .step p { margin: 0 } .step.wide { grid-template-columns: 56mm 1fr; margin-bottom: 4.5mm }
.step i { display: inline-block; width: 5mm; height: 5mm; margin-right: 1.8mm; border-radius: 50%; background: #0f62fe; color: #fff; font-style: normal; font-size: 8pt; line-height: 5mm; text-align: center }
.annotated { width: 100%; margin: 1mm 0 2.5mm } .legend { display: grid; grid-template: repeat(4, auto) / 1fr 1fr; grid-auto-flow: column; column-gap: 6mm; margin: 0; padding: 0; list-style: none; counter-reset: n; font-size: 8.5pt }
.legend li { position: relative; padding-left: 6mm; margin-bottom: 1.3mm; counter-increment: n } .legend li::before { content: counter(n); position: absolute; left: 0; top: .1mm; width: 4.2mm; height: 4.2mm; border-radius: 50%; background: #0f62fe; color: #fff; font-size: 7pt; font-weight: 600; line-height: 4.2mm; text-align: center }
.todo { margin: 0; padding-left: 5mm } .todo li { margin-bottom: 1.2mm } .two { display: grid; grid-template-columns: 1fr 1fr; gap: 5mm }
.three { display: grid; grid-template-columns: repeat(3, 1fr); gap: 4mm } .small h3 { margin-top: 2mm; font-size: 9pt } .small p { font-size: 8pt; margin: 0 }
.keyline { display: flex; gap: 5mm; align-items: center; margin-top: 4mm } .keyline .keys { flex: none } .note { border-left: .8mm solid #0f62fe; padding: 1mm 0 1mm 3mm; margin: 1mm 0 0 }
.cover { height: 100%; display: flex; flex-direction: column } .brand { color: #0f62fe; font-weight: 600; font-size: 11pt; margin: 0 0 24mm } .lead { font-size: 13pt; color: #525252; margin: 2mm 0 0 } .device { width: 104mm; margin: 16mm auto 0 } .edition { margin: auto 0 0; color: #525252 }
'''


def fonts(portal):
    faces = []
    for weight, name in ((400, "Regular"), (600, "SemiBold")):
        file = portal / f"frontend/node_modules/@ibm/plex-sans/fonts/complete/woff2/IBMPlexSans-{name}.woff2"
        if file.is_file():
            data = base64.b64encode(file.read_bytes()).decode()
            faces.append(f'@font-face {{ font-family: "IBM Plex Sans"; font-weight: {weight}; src: url(data:font/woff2;base64,{data}) }}')
    return "\n".join(faces)


def chrome():
    for name in (os.environ.get("CHROME"), "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "google-chrome", "chromium", "chromium-browser"):
        found = name and shutil.which(name)
        if found:
            return found
    sys.exit("Per la guida del display serve Chrome: installalo, o indica il programma in CHROME.")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    target = pathlib.Path(sys.argv[1]).resolve()
    portal = pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else ROOT.parent / "sheltr-cloud").resolve()
    version = re.search(r"SHELTR_FW_VERSION='\"([^\"]+)\"'", (ROOT / "platformio.ini").read_text()).group(1)
    year, month = run("git", "-C", str(ROOT), "log", "-1", "--format=%cd", "--date=format:%Y %m").split()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        work = pathlib.Path(folder)
        SCREENS.update(screens(work))
        bodies = list(pages(version, f"{MONTHS[int(month) - 1]} {year}"))
        html = "".join(f'<section class="page">{body}' + (f"<footer><span>Display e tasti · Cerebro Remote · firmware {version}</span><span>{number}</span></footer>" if number > 1 else "") + "</section>"
                       for number, body in enumerate(bodies, 1))
        source = work / "guida.html"
        source.write_text(f'<!doctype html><html lang="it"><head><meta charset="utf-8"><title>Display e tasti - Cerebro Remote {version}</title><style>{fonts(portal)}{STYLE}</style></head><body>{html}</body></html>')
        printed = work / "guida.pdf"
        subprocess.run([chrome(), "--headless=new", "--disable-gpu", "--no-first-run", f"--user-data-dir={work / 'chrome'}", "--no-pdf-header-footer",
                        f"--print-to-pdf={printed}", source.as_uri()], check=True, capture_output=True, timeout=90)
        data = printed.read_bytes()
        if not data.startswith(b"%PDF-") or len(data) < 10000:
            sys.exit("Chrome non ha stampato la guida.")
        target.write_bytes(data)
    print(f"{target.name}: {len(bodies)} pagine A5, {len(data) // 1024} KB")


if __name__ == "__main__":
    main()
