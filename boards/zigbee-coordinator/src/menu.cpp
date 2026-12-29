#include "menu.h"

#include <cstdio>
#include <cstdlib>

namespace zb {

namespace {

constexpr uint32_t IDLE_MS = 3UL * 60UL * 1000UL;
constexpr uint32_t ENTER_MS = 300;
constexpr size_t MAX_TYPED = 16;
constexpr uint16_t PAIRING_S = 180;

std::string degrees(int16_t hundredths) {
  char text[12];
  snprintf(text, sizeof(text), "%.1f", hundredths / 100.0);
  return text;
}

// Com'e' adesso, in parole.
std::string describe(const Device &device) {
  const State &state = device.state;
  std::string out;
  auto add = [&out](const std::string &text) { out += (out.empty() ? "" : ", ") + text; };
  if (device.kind == Kind::Light || device.kind == Kind::Dimmer) {
    for (size_t i = 0; i < device.channels.size(); i++) {
      const std::string on = (state.outputs >> i) & 1 ? "acceso" : "spento";
      add(device.channels.size() > 1 ? std::to_string(i + 1) + " " + on : on);
    }
  }
  if (device.kind == Kind::Dimmer && (state.outputs & 1)) add("livello " + std::to_string(levelFromRaw(state.rawLevel)));
  if (device.kind == Kind::Thermostat) {
    if (state.systemMode == 0) add("spento");
    else add("setpoint " + degrees(device.setpoint()) + (state.heating ? ", in funzione" : ", fermo"));
  }
  if (state.hasTemperature) add(degrees(state.temperature) + " gradi");
  if (state.humidity >= 0) add("umidita' " + std::to_string(state.humidity / 100) + "%");
  if (state.hasPower) add(std::to_string(state.powerW) + " W");
  if (state.position >= 0) add("chiusa al " + std::to_string(state.position) + "%");
  if (state.battery >= 0) add("pila " + std::to_string(state.battery) + "%");
  return out;
}

}  // namespace

void Menu::key(char value, uint32_t now) {
  const bool enter = value == '\r' || value == '\n';
  const bool follows = afterKey_ && now - lastKey_ < ENTER_MS;
  lastKey_ = now;
  if (enter && follows) return;  // chi manda la riga intera aggiunge l'invio al tasto
  afterKey_ = false;

  if (page_ == Page::Live) {
    open(Page::Main);
    show();
    afterKey_ = true;
    return;
  }
  if (value == 27) {  // Esc
    afterKey_ = true;
    if (page_ != Page::Main) back("");
    return;
  }
  if (page_ == Page::Main || page_ == Page::Antenna) {
    afterKey_ = true;
    if (!enter) console_.print(std::string(1, value) + "\r\n");
    choose(enter ? 0 : value);
    return;
  }
  if (enter) {
    console_.print("\r\n");
    afterKey_ = true;
    line();
    return;
  }
  if (value == 8 || value == 127) {
    if (typed_.empty()) return;
    typed_.pop_back();
    console_.print("\b \b");
    return;
  }
  if (value < 32 || value > 126 || typed_.size() >= MAX_TYPED) return;
  typed_ += value;
  console_.print(std::string(1, value));
}

void Menu::tick(uint32_t now) {
  if (page_ == Page::Live || now - lastKey_ < IDLE_MS) return;
  open(Page::Live);
  console_.print("\r\nMenu chiuso. Messaggi dal vivo; un tasto per riaprirlo.\r\n");
}

void Menu::show() {
  std::string out = "\r\n--- Cerebro Remote, coordinatore Zigbee " + console_.version() + " ---\r\n";
  out += console_.network() + "\r\n\r\n";
  out += " 1  Dispositivi (" + std::to_string(coordinator_.devices().size()) + ")\r\n";
  const uint16_t left = coordinator_.pairingLeft();
  out += left > 0 ? " 2  Chiudi il pairing (ancora " + std::to_string(left) + " s)\r\n" : " 2  Apri il pairing per 3 minuti\r\n";
  out += std::string(" 3  Antenna: ") + (console_.externalAntenna() ? "esterna" : "interna") + "\r\n";
  out += " 4  Rileggi lo stato di tutti\r\n";
  out += " 5  Prova di consegna ai termostati a batteria\r\n";
  out += " 6  Togli un dispositivo\r\n";
  out += " 7  Messaggi dal vivo\r\n";
  out += " 8  Riavvia\r\n";
  out += " 9  Rifai la rete da zero\r\n\r\nScelta: ";
  console_.print(out);
}

void Menu::back(const std::string &message) {
  open(Page::Main);
  if (!message.empty()) console_.print("\r\n" + message + "\r\n");
  show();
}

void Menu::devices() {
  if (coordinator_.devices().empty()) {
    console_.print("\r\nNessun dispositivo.\r\n");
    return;
  }
  size_t number = 0;
  for (const Device &device : coordinator_.devices()) {
    std::string out = "\r\n" + std::to_string(++number) + ") " + (device.name.empty() ? "Senza nome" : device.name);
    if (device.address > 0) out += ", indirizzo " + std::to_string(device.address);
    out += "\r\n   " + ieeeText(device.ieee) + " " + device.manufacturer + " " + device.model + "\r\n   ";
    if (!device.ready) {
      out += std::string(coordinator_.stage(device)) == "failed" ? "non riconosciuto" : "riconoscimento in corso";
    } else {
      out += device.online ? "presente, segnale " + std::to_string(device.lqi) + " su 255" : "assente";
      const std::string state = describe(device);
      if (!state.empty()) out += ": " + state;
    }
    console_.print(out + "\r\n");
  }
}

void Menu::choose(char value) {
  if (page_ == Page::Antenna) {
    if (value != '1' && value != '2') {
      back("");
      return;
    }
    console_.setExternalAntenna(value == '2');
    back(std::string("Antenna ") + (console_.externalAntenna() ? "esterna" : "interna") + ", gia' in uso.");
    return;
  }
  const bool needsNetwork = value == '1' || value == '2' || (value >= '4' && value <= '6');
  if (needsNetwork && !console_.ready()) {
    back("La rete Zigbee non e' ancora pronta.");
    return;
  }
  switch (value) {
    case '1':
      devices();
      back("");
      break;
    case '2': {
      const bool opened = coordinator_.pairingLeft() == 0;
      coordinator_.pair(opened ? PAIRING_S : 0, {});
      back(opened ? "Pairing aperto: metti il dispositivo in abbinamento." : "Pairing chiuso.");
      break;
    }
    case '3':
      open(Page::Antenna);
      console_.print("\r\n 1  Interna\r\n 2  Esterna (solo con l'antenna collegata al connettore)\r\n\r\nScelta: ");
      break;
    case '4':
      back("Richiesta mandata a " + std::to_string(coordinator_.refreshAll()) + " dispositivi. Chi dorme risponde quando si sveglia.");
      break;
    case '5': {
      const int count = coordinator_.rehearse();
      if (count == 0) {
        back("Nessun termostato a batteria a cui mandarla.");
        break;
      }
      open(Page::Live);  // l'esito si legge li'
      console_.print("\r\nProva mandata a " + std::to_string(count) + " termostati. Un tasto riapre il menu.\r\n");
      break;
    }
    case '6':
      if (coordinator_.devices().empty()) {
        back("Nessun dispositivo.");
        break;
      }
      devices();
      open(Page::Remove);
      console_.print("\r\nNumero da togliere, poi Invio (vuoto = annulla): ");
      break;
    case '7':
      open(Page::Live);
      console_.print("\r\nMessaggi dal vivo. Un tasto riapre il menu.\r\n");
      break;
    case '8':
      console_.print("\r\nRiavvio...\r\n");
      open(Page::Live);
      console_.restart();
      break;
    case '9':
      open(Page::ConfirmReset);
      console_.print("\r\nTutti i dispositivi vanno abbinati di nuovo. Scrivi CANCELLA e premi Invio (vuoto = annulla): ");
      break;
    default:
      show();
  }
}

void Menu::line() {
  const std::string typed = typed_;
  if (page_ == Page::Remove) {
    char *end = nullptr;
    const unsigned long number = strtoul(typed.c_str(), &end, 10);
    if (typed.empty() || *end != '\0' || number < 1 || number > coordinator_.devices().size()) {
      back(typed.empty() ? "Annullato." : "Numero non valido.");
      return;
    }
    const Device &device = coordinator_.devices()[number - 1];
    chosen_ = device.ieee;  // l'elenco puo' cambiare prima della conferma
    open(Page::ConfirmRemove);
    console_.print("Tolgo \"" + device.name + "\"? Scrivi SI e premi Invio: ");
    return;
  }
  if (page_ == Page::ConfirmRemove) {
    const bool yes = typed == "SI" || typed == "si" || typed == "Si";
    if (yes) coordinator_.remove(chosen_);
    back(yes ? "Tolto." : "Annullato.");
    return;
  }
  if (typed != "CANCELLA") {
    back("Annullato.");
    return;
  }
  console_.print("Rete cancellata, riavvio...\r\n");
  open(Page::Live);
  console_.resetNetwork();
}

}  // namespace zb
