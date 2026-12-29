#pragma once

// Radio Zigbee dell'ESP32-C6, attraverso lo stack di Espressif (ZBOSS).
//
// Allo stack si chiede solo di tenere in piedi la rete e trasportare i messaggi: le trame
// ZCL le compone e le legge il coordinatore. Le callback dello stack arrivano dal suo task
// e finiscono in una coda, svuotata da poll() nel loop principale.

#include <vector>

#include "coordinator.h"

namespace zb {

class EspRadio : public Radio {
 public:
  enum class Network : uint8_t { Starting, Ready, Failed };

  void begin();
  // Consegna al coordinatore gli eventi arrivati dallo stack.
  void poll(Coordinator &coordinator);

  Network network() const { return network_; }
  uint8_t channel() const { return channel_; }
  uint16_t panId() const { return panId_; }
  uint32_t lostEvents() const { return lostEvents_; }
  // Cancella la rete e tutti i dispositivi agganciati, poi riavvia.
  [[noreturn]] void factoryReset();

  void permitJoin(uint8_t seconds) override;
  void requestEndpoints(uint16_t shortAddress) override;
  void requestDescriptor(uint16_t shortAddress, uint8_t endpoint) override;
  void bind(uint16_t shortAddress, const Ieee &device, uint8_t endpoint, uint16_t cluster) override;
  void leave(uint16_t shortAddress, const Ieee &device) override;
  void send(uint16_t shortAddress, uint8_t endpoint, uint16_t cluster,
            const zcl::Bytes &data) override;
  Ieee localAddress() override;
  bool ownerOf(uint16_t shortAddress, Ieee &ieee) override;
  void locate(const Ieee &ieee) override;
  void introduce(uint16_t shortAddress) override;

  // Uso interno delle callback dello stack.
  struct Event;
  void push(Event *event);
  void onNetwork(Network state);

 private:
  void *queue_ = nullptr;
  volatile Network network_ = Network::Starting;
  volatile uint8_t channel_ = 0;
  volatile uint16_t panId_ = 0;
  volatile uint32_t lostEvents_ = 0;
};

}  // namespace zb
