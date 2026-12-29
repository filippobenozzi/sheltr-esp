#pragma once

// Menu sulla console USB del coordinatore (115200 baud): stato, dispositivi, pairing, antenna.
//
// Appena collegati si vedono i messaggi dei dispositivi dal vivo; un tasto apre il menu. Va con
// i terminali che mandano un tasto alla volta e con quelli che mandano la riga intera.

#include <string>

#include "coordinator.h"

namespace zb {

class Console {
 public:
  virtual ~Console() = default;
  virtual void print(const std::string &text) = 0;
  virtual std::string version() = 0;
  virtual std::string network() = 0;  // una riga: stato, canale, PAN
  virtual bool ready() = 0;           // la rete c'e'
  virtual bool externalAntenna() = 0;
  virtual void setExternalAntenna(bool external) = 0;
  virtual void restart() = 0;
  virtual void resetNetwork() = 0;
};

class Menu {
 public:
  Menu(Coordinator &coordinator, Console &console) : coordinator_(coordinator), console_(console) {}
  void key(char value, uint32_t now);
  void tick(uint32_t now);
  // Si possono scrivere i messaggi dal vivo? Non mentre si sta usando il menu.
  bool live() const { return page_ == Page::Live; }

 private:
  enum class Page : uint8_t { Live, Main, Antenna, Remove, ConfirmRemove, ConfirmReset };

  void show();
  void choose(char value);
  void line();
  void open(Page page) { page_ = page; typed_.clear(); }
  void back(const std::string &message);
  void devices();

  Coordinator &coordinator_;
  Console &console_;
  Page page_ = Page::Live;
  std::string typed_;
  Ieee chosen_{};
  uint32_t lastKey_ = 0;
  bool afterKey_ = false;  // l'invio che segue un tasto non e' un'altra scelta
};

}  // namespace zb
