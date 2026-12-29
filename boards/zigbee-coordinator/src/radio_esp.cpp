#include "radio_esp.h"

#include <Arduino.h>
#include <freertos/queue.h>

#include <algorithm>

#include "aps/esp_zigbee_aps.h"
#include "esp_zigbee_core.h"

namespace zb {

namespace {

constexpr uint8_t LOCAL_ENDPOINT = 1;
constexpr uint8_t MAX_CHILDREN = 32;
constexpr size_t QUEUE_LENGTH = 64;
constexpr size_t MAX_ASDU = 256;
constexpr uint16_t TO_AWAKE_DEVICES = 0xFFFD;  // a tutti quelli sempre in ascolto

EspRadio *g_radio = nullptr;

uint32_t tagOf(void *context) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(context)); }
void *tag(uint32_t value) { return reinterpret_cast<void *>(static_cast<uintptr_t>(value)); }

// Le funzioni dello stack si chiamano solo col suo lucchetto.
class StackLock {
 public:
  StackLock() { esp_zb_lock_acquire(portMAX_DELAY); }
  ~StackLock() { esp_zb_lock_release(); }
};

}  // namespace

struct EspRadio::Event {
  enum class Type : uint8_t { Announce, Endpoints, Descriptor, Bound, Leave, Located, Refused, Message } type;
  Ieee ieee{};
  uint16_t shortAddress = 0;
  uint8_t endpoint = 0;
  uint8_t value = 0;  // capability, rejoin, lqi
  uint16_t cluster = 0;
  bool ok = false;
  std::vector<uint8_t> data;
  Endpoint descriptor;
};

namespace {

using Event = EspRadio::Event;

Ieee toIeee(const uint8_t *address) {
  Ieee out;
  std::copy(address, address + 8, out.begin());
  return out;
}

bool onApsData(esp_zb_apsde_data_ind_t ind) {
  if (ind.status != 0 || ind.profile_id == 0x0000 || ind.asdu == nullptr) return false;
  if (ind.dst_endpoint != LOCAL_ENDPOINT && ind.dst_endpoint != 0xFF) return false;
  if (ind.asdu_length < 3 || ind.asdu_length > MAX_ASDU) return false;
  zcl::Header header;
  if (!zcl::parseHeader(ind.asdu, ind.asdu_length, header)) return false;
  // Chi legge i nostri attributi (Basic, ora...) riceve risposta dallo stack.
  if (!header.clusterSpecific && header.command == zcl::CMD_READ) return false;

  Event *event = new (std::nothrow) Event{Event::Type::Message};
  if (event == nullptr) return true;
  event->shortAddress = ind.src_short_addr;
  event->endpoint = ind.src_endpoint;
  event->cluster = ind.cluster_id;
  event->value = static_cast<uint8_t>(std::max(0, std::min(255, ind.lqi)));
  event->data.assign(ind.asdu, ind.asdu + ind.asdu_length);
  g_radio->push(event);
  return true;
}

void onActiveEndpoints(esp_zb_zdp_status_t status, uint8_t count, uint8_t *list, void *context) {
  Event *event = new (std::nothrow) Event{Event::Type::Endpoints};
  if (event == nullptr) return;
  event->shortAddress = static_cast<uint16_t>(tagOf(context));
  event->ok = status == ESP_ZB_ZDP_STATUS_SUCCESS;
  if (event->ok && list != nullptr) event->data.assign(list, list + count);
  g_radio->push(event);
}

void onSimpleDescriptor(esp_zb_zdp_status_t status, esp_zb_af_simple_desc_1_1_t *desc, void *context) {
  Event *event = new (std::nothrow) Event{Event::Type::Descriptor};
  if (event == nullptr) return;
  event->shortAddress = static_cast<uint16_t>(tagOf(context) >> 8);
  event->ok = status == ESP_ZB_ZDP_STATUS_SUCCESS && desc != nullptr;
  if (event->ok) {
    event->descriptor.id = desc->endpoint;
    event->descriptor.profile = desc->app_profile_id;
    event->descriptor.deviceId = desc->app_device_id;
    const size_t in = desc->app_input_cluster_count;
    const size_t out = desc->app_output_cluster_count;
    for (size_t i = 0; i < in + out; i++) {
      (i < in ? event->descriptor.in : event->descriptor.out).push_back(desc->app_cluster_list[i]);
    }
  }
  g_radio->push(event);
}

void onBind(esp_zb_zdp_status_t status, void *context) {
  Event *event = new (std::nothrow) Event{Event::Type::Bound};
  if (event == nullptr) return;
  event->shortAddress = static_cast<uint16_t>(tagOf(context));
  event->ok = status == ESP_ZB_ZDP_STATUS_SUCCESS;
  g_radio->push(event);
}

void onLeaveSent(esp_zb_zdp_status_t, void *) {}

void onAddress(esp_zb_zdp_status_t status, esp_zb_zdo_nwk_addr_rsp_t *response, void *) {
  if (status != ESP_ZB_ZDP_STATUS_SUCCESS || response == nullptr) return;
  Event *event = new (std::nothrow) Event{Event::Type::Located};
  if (event == nullptr) return;
  event->ieee = toIeee(response->ieee_addr);
  event->shortAddress = response->nwk_addr;
  g_radio->push(event);
}

void onNodeDescriptor(esp_zb_zdp_status_t status, uint16_t address, esp_zb_af_node_desc_t *node, void *) {
  esp_zb_ieee_addr_t ieee;
  if (status != ESP_ZB_ZDP_STATUS_SUCCESS || node == nullptr || esp_zb_ieee_address_by_short(address, ieee) != ESP_OK) return;
  Event *event = new (std::nothrow) Event{Event::Type::Announce};
  if (event == nullptr) return;
  event->ieee = toIeee(ieee);
  event->shortAddress = address;
  event->value = node->mac_capability_flags;
  g_radio->push(event);
}

void startCommissioning(uint8_t mode) { esp_zb_bdb_start_top_level_commissioning(mode); }

void registerEndpoint() {
  esp_zb_cluster_list_t *clusters = esp_zb_zcl_cluster_list_create();

  static uint8_t manufacturer[] = "\x07" "Cerebro";
  static uint8_t model[] = "\x0E" "Cerebro Remote";
  esp_zb_attribute_list_t *basic = esp_zb_basic_cluster_create(nullptr);
  esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, manufacturer);
  esp_zb_basic_cluster_add_attr(basic, ESP_ZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model);
  esp_zb_cluster_list_add_basic_cluster(clusters, basic, ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
  esp_zb_cluster_list_add_identify_cluster(clusters, esp_zb_identify_cluster_create(nullptr),
                                           ESP_ZB_ZCL_CLUSTER_SERVER_ROLE);
  // Cluster che comandiamo o ascoltiamo: compaiono nel descrittore del gateway.
  const uint8_t client = ESP_ZB_ZCL_CLUSTER_CLIENT_ROLE;
  auto list = [](uint16_t cluster) { return esp_zb_zcl_attr_list_create(cluster); };
  esp_zb_cluster_list_add_on_off_cluster(clusters, list(zcl::CL_ONOFF), client);
  esp_zb_cluster_list_add_level_cluster(clusters, list(zcl::CL_LEVEL), client);
  esp_zb_cluster_list_add_window_covering_cluster(clusters, list(zcl::CL_WINDOW), client);
  esp_zb_cluster_list_add_thermostat_cluster(clusters, list(zcl::CL_THERMOSTAT), client);
  esp_zb_cluster_list_add_temperature_meas_cluster(clusters, list(zcl::CL_TEMPERATURE), client);
  esp_zb_cluster_list_add_humidity_meas_cluster(clusters, list(zcl::CL_HUMIDITY), client);
  esp_zb_cluster_list_add_occupancy_sensing_cluster(clusters, list(zcl::CL_OCCUPANCY), client);
  esp_zb_cluster_list_add_ias_zone_cluster(clusters, list(zcl::CL_IAS_ZONE), client);

  esp_zb_ep_list_t *endpoints = esp_zb_ep_list_create();
  esp_zb_endpoint_config_t config = {};
  config.endpoint = LOCAL_ENDPOINT;
  config.app_profile_id = ESP_ZB_AF_HA_PROFILE_ID;
  config.app_device_id = ESP_ZB_HA_HOME_GATEWAY_DEVICE_ID;
  config.app_device_version = 0;
  esp_zb_ep_list_add_ep(endpoints, clusters, config);
  esp_zb_device_register(endpoints);
}

void zigbeeTask(void *) {
  esp_zb_cfg_t config = {};
  config.esp_zb_role = ESP_ZB_DEVICE_TYPE_COORDINATOR;
  config.install_code_policy = false;
  config.nwk_cfg.zczr_cfg.max_children = MAX_CHILDREN;
  esp_zb_init(&config);
  // I dispositivi Zigbee 1.2 non fanno lo scambio della chiave: senza questa riga lo
  // stack li caccerebbe dalla rete pochi secondi dopo l'aggancio.
  esp_zb_secur_link_key_exchange_required_set(false);
  registerEndpoint();
  esp_zb_aps_data_indication_handler_register(onApsData);
  esp_zb_set_primary_network_channel_set(ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK);
  if (esp_zb_start(false) != ESP_OK) {
    g_radio->onNetwork(EspRadio::Network::Failed);
    vTaskDelete(nullptr);
    return;
  }
  esp_zb_stack_main_loop();
}

}  // namespace

void EspRadio::push(Event *event) {
  if (xQueueSend(static_cast<QueueHandle_t>(queue_), &event, 0) != pdTRUE) {
    lostEvents_ = lostEvents_ + 1;
    delete event;
  }
}

void EspRadio::onNetwork(Network state) {
  if (state == Network::Ready) {
    channel_ = esp_zb_get_current_channel();
    panId_ = esp_zb_get_pan_id();
  }
  network_ = state;
}

void EspRadio::begin() {
  g_radio = this;
  queue_ = xQueueCreate(QUEUE_LENGTH, sizeof(Event *));
  esp_zb_platform_config_t platform = {};
  platform.radio_config.radio_mode = ZB_RADIO_MODE_NATIVE;
  platform.host_config.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE;
  if (esp_zb_platform_config(&platform) != ESP_OK) {
    network_ = Network::Failed;
    return;
  }
  xTaskCreate(zigbeeTask, "zigbee", 8192, nullptr, 5, nullptr);
}

void EspRadio::poll(Coordinator &coordinator) {
  Event *event = nullptr;
  while (xQueueReceive(static_cast<QueueHandle_t>(queue_), &event, 0) == pdTRUE) {
    switch (event->type) {
      case Event::Type::Announce:
        coordinator.onAnnounce(event->ieee, event->shortAddress, event->value);
        break;
      case Event::Type::Endpoints:
        coordinator.onEndpoints(event->shortAddress, event->ok, event->data);
        break;
      case Event::Type::Descriptor:
        coordinator.onDescriptor(event->shortAddress, event->ok, event->descriptor);
        break;
      case Event::Type::Bound:
        coordinator.onBound(event->shortAddress, event->ok);
        break;
      case Event::Type::Leave:
        coordinator.onLeave(event->ieee, event->value != 0);
        break;
      case Event::Type::Located:
        coordinator.onLocated(event->ieee, event->shortAddress);
        break;
      case Event::Type::Refused:
        coordinator.onRefused(event->ieee);
        break;
      case Event::Type::Message:
        coordinator.onMessage(event->shortAddress, event->endpoint, event->cluster,
                              event->data.data(), event->data.size(), event->value);
        break;
    }
    delete event;
  }
}

void EspRadio::factoryReset() {
  {
    StackLock lock;
    esp_zb_factory_reset();
  }
  delay(3000);
  ESP.restart();
  for (;;) delay(1000);
}

void EspRadio::permitJoin(uint8_t seconds) {
  if (network_ != Network::Ready) return;
  StackLock lock;
  if (seconds > 0) esp_zb_bdb_open_network(seconds);
  else esp_zb_bdb_close_network();
}

void EspRadio::requestEndpoints(uint16_t shortAddress) {
  StackLock lock;
  esp_zb_zdo_active_ep_req_param_t request = {};
  request.addr_of_interest = shortAddress;
  esp_zb_zdo_active_ep_req(&request, onActiveEndpoints, tag(shortAddress));
}

void EspRadio::requestDescriptor(uint16_t shortAddress, uint8_t endpoint) {
  StackLock lock;
  esp_zb_zdo_simple_desc_req_param_t request = {};
  request.addr_of_interest = shortAddress;
  request.endpoint = endpoint;
  esp_zb_zdo_simple_desc_req(&request, onSimpleDescriptor,
                             tag((static_cast<uint32_t>(shortAddress) << 8) | endpoint));
}

void EspRadio::bind(uint16_t shortAddress, const Ieee &device, uint8_t endpoint, uint16_t cluster) {
  const Ieee local = localAddress();
  StackLock lock;
  esp_zb_zdo_bind_req_param_t request = {};
  std::copy(device.begin(), device.end(), request.src_address);
  request.src_endp = endpoint;
  request.cluster_id = cluster;
  request.dst_addr_mode = ESP_ZB_ZDO_BIND_DST_ADDR_MODE_64_BIT_EXTENDED;
  std::copy(local.begin(), local.end(), request.dst_address_u.addr_long);
  request.dst_endp = LOCAL_ENDPOINT;
  request.req_dst_addr = shortAddress;
  esp_zb_zdo_device_bind_req(&request, onBind, tag(shortAddress));
}

void EspRadio::leave(uint16_t shortAddress, const Ieee &device) {
  StackLock lock;
  esp_zb_zdo_mgmt_leave_req_param_t request = {};
  std::copy(device.begin(), device.end(), request.device_address);
  request.dst_nwk_addr = shortAddress;
  esp_zb_zdo_device_leave_req(&request, onLeaveSent, nullptr);
}

void EspRadio::send(uint16_t shortAddress, uint8_t endpoint, uint16_t cluster,
                    const zcl::Bytes &data) {
  if (network_ != Network::Ready || shortAddress == 0xFFFF || data.empty()) return;
  zcl::Bytes copy = data;  // l'API vuole un buffer modificabile
  esp_zb_apsde_data_req_t request = {};
  request.dst_addr_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
  request.dst_addr.addr_short = shortAddress;
  request.dst_endpoint = endpoint;
  request.profile_id = zcl::PROFILE_HA;
  request.cluster_id = cluster;
  request.src_endpoint = LOCAL_ENDPOINT;
  request.asdu_length = copy.size();
  request.asdu = copy.data();
  request.tx_options = ESP_ZB_APSDE_TX_OPT_ACK_TX;
  request.radius = 30;
  StackLock lock;
  const esp_err_t error = esp_zb_aps_data_request(&request);
  if (error != ESP_OK) log_w("Invio a %04X fallito: %s", shortAddress, esp_err_to_name(error));
}

bool EspRadio::ownerOf(uint16_t shortAddress, Ieee &ieee) {
  StackLock lock;
  esp_zb_ieee_addr_t address;
  if (esp_zb_ieee_address_by_short(shortAddress, address) != ESP_OK) return false;
  ieee = toIeee(address);
  return true;
}

void EspRadio::locate(const Ieee &ieee) {
  if (network_ != Network::Ready) return;
  StackLock lock;
  esp_zb_zdo_nwk_addr_req_param_t request = {};
  request.dst_nwk_addr = TO_AWAKE_DEVICES;
  std::copy(ieee.begin(), ieee.end(), request.ieee_addr_of_interest);
  esp_zb_zdo_nwk_addr_req(&request, onAddress, nullptr);
}

void EspRadio::introduce(uint16_t shortAddress) {
  if (network_ != Network::Ready) return;
  StackLock lock;
  esp_zb_zdo_node_desc_req_param_t request = {};
  request.dst_nwk_addr = shortAddress;
  esp_zb_zdo_node_desc_req(&request, onNodeDescriptor, nullptr);
}

Ieee EspRadio::localAddress() {
  StackLock lock;
  esp_zb_ieee_addr_t address;
  esp_zb_get_long_address(address);
  return toIeee(address);
}

}  // namespace zb

// Eventi di rete dello stack (nome imposto dalla libreria). Gira nel task Zigbee.
extern "C" void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal) {
  using zb::EspRadio;
  using zb::g_radio;
  uint32_t *p = signal->p_app_signal;
  const esp_err_t status = signal->esp_err_status;
  const auto type = static_cast<esp_zb_app_signal_type_t>(*p);
  switch (type) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
      esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION);
      break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
      if (status != ESP_OK) {
        log_w("Avvio Zigbee non riuscito (%s), riprovo", esp_err_to_name(status));
        esp_zb_scheduler_alarm(zb::startCommissioning, ESP_ZB_BDB_MODE_INITIALIZATION, 1000);
      } else if (esp_zb_bdb_is_factory_new()) {
        esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
      } else {
        g_radio->onNetwork(EspRadio::Network::Ready);
      }
      break;
    case ESP_ZB_BDB_SIGNAL_FORMATION:
      if (status == ESP_OK) {
        g_radio->onNetwork(EspRadio::Network::Ready);
      } else {
        esp_zb_scheduler_alarm(zb::startCommissioning, ESP_ZB_BDB_MODE_NETWORK_FORMATION, 1000);
      }
      break;
    case ESP_ZB_ZDO_SIGNAL_DEVICE_ANNCE: {
      const auto *params = static_cast<esp_zb_zdo_signal_device_annce_params_t *>(
          esp_zb_app_signal_get_params(p));
      auto *event = new (std::nothrow) EspRadio::Event{EspRadio::Event::Type::Announce};
      if (params == nullptr || event == nullptr) {
        delete event;
        break;
      }
      event->ieee = zb::toIeee(params->ieee_addr);
      event->shortAddress = params->device_short_addr;
      event->value = params->capability;
      g_radio->push(event);
      break;
    }
    case ESP_ZB_ZDO_SIGNAL_LEAVE_INDICATION: {
      const auto *params = static_cast<esp_zb_zdo_signal_leave_indication_params_t *>(
          esp_zb_app_signal_get_params(p));
      auto *event = new (std::nothrow) EspRadio::Event{EspRadio::Event::Type::Leave};
      if (params == nullptr || event == nullptr) {
        delete event;
        break;
      }
      event->ieee = zb::toIeee(params->device_addr);
      event->value = params->rejoin;
      g_radio->push(event);
      break;
    }
    case ESP_ZB_ZDO_SIGNAL_DEVICE_AUTHORIZED: {
      const auto *params = static_cast<esp_zb_zdo_signal_device_authorized_params_t *>(
          esp_zb_app_signal_get_params(p));
      if (params == nullptr || params->authorization_status == 0) break;
      auto *event = new (std::nothrow) EspRadio::Event{EspRadio::Event::Type::Refused};
      if (event == nullptr) break;
      event->ieee = zb::toIeee(params->long_addr);
      g_radio->push(event);
      break;
    }
    default:
      break;
  }
}
