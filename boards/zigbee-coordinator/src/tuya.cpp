#include "tuya.h"

#include <cstring>

namespace tuya {

namespace {

constexpr uint8_t bits(uint8_t a) { return static_cast<uint8_t>(1 << a); }
constexpr uint8_t bits(uint8_t a, uint8_t b) { return static_cast<uint8_t>(bits(a) | bits(b)); }

}  // namespace

// Significato dei datapoint secondo le definizioni pubbliche di Zigbee2MQTT
// (zigbee-herdsman-converters); _TZE204_wc2w9t1s e' confermato anche da ZHA. Ci sono solo i
// termostati che si possono accendere, spegnere e regolare senza ambiguita': per gli altri
// e' meglio "non riconosciuto" che un comando di riscaldamento sbagliato.
const std::vector<Thermostat> &thermostats() {
  static const std::vector<Thermostat> table = {
      // --- da parete: 1 acceso, 16 setpoint, 24 temperatura
      // makers, acceso (dp, tipo, on, off), setpoint, temperatura, in funzione, modo, stagione, batteria
      {"_TZE204_wc2w9t1s",  // Beok BOT-R9V-ZB, AVATTO ZWT-100-16A
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(1), 2, 1, 0, 0, 0, 107, 71},
      {"_TZE200_g9a3awaj",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(1), 2, 1, 0, 0, 0, 0},
      {"_TZE204_zxkwaztm",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(1, 2), 2, 1, 0, 0, 0, 0},
      {"_TZE204_tagezcph",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(0), 2, 1, 0, 0, 0, 0},
      {"_TZE284_4cgmagba _TZE2841000000_smcqit2l",  // Beca BHT-209
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(0), 0, 0, 0, 0, 0, 0},
      {"_TZE204_jrtvxwvy",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 3, bits(1), 2, 0, 0, 0, 0, 0},
      {"_TZE200_spyvfeti",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 3, bits(0), 0, 0, 0, 0, 0, 0},
      {"_TZE200_0hg58wyk",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 0, 0, 2, 0, 0, 0, 0, 0},
      {"_TZE284_6kijc7nd _TZE204_6kijc7nd",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 0, 0, 0, 0, 0, 0, 0, 0},
      {"_TZE200_edl8pz1k _TZE204_edl8pz1k",  // da pavimento
       1, T_BOOL, 1, 0, 16, 10, 102, 10, 36, bits(0), 2, 1, 0, 0, 0, 0},
      {"_TZE204_6a4vxfnv _TZE204_0hhou4yj",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(0), 2, 1, 0, 0, 0, 0},
      {"_TZE204_e5hpkc6d _TZE200_4hbx5cvx _TZE200_e5hpkc6d _TZE204_p3lqqy2r",  // gradi interi
       1, T_BOOL, 1, 0, 16, 1, 24, 1, 104, bits(1), 2, 0, 0, 0, 0, 0},
      {"_TZE204_eaasry7v",
       1, T_BOOL, 1, 0, 16, 1, 24, 1, 0, 0, 0, 0, 0, 0, 0, 0},

      // Moes/Beca BHT-002 e simili: il setpoint e' in gradi interi
      {"_TZE200_aoclfnxz _TZE204_aoclfnxz _TZE200_u9bfwha0 _TZE204_u9bfwha0",
       1, T_BOOL, 1, 0, 16, 1, 24, 10, 36, bits(0), 0, 0, 0, 0, 0, 0},
      {"_TZE200_5toc8efa _TZE204_5toc8efa",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 36, bits(0), 0, 0, 0, 0, 0, 0},
      {"_TZE200_ztvwu4nk _TZE200_ye5jkfsb _TZE284_ye5jkfsb",
       1, T_BOOL, 1, 0, 16, 1, 24, 1, 36, bits(0), 0, 0, 0, 0, 0, 0},

      // --- da parete: 1 acceso, 2 setpoint, 3 temperatura
      {"_TZE200_viy9ihs7 _TZE204_xnbkhhdr _TZE284_xnbkhhdr _TZE204_oh8y8pv8 _TZE284_gops3slb "
       "_TZE284_zjhoqbrd _TZE204_zjhoqbrd",
       1, T_BOOL, 1, 0, 2, 10, 3, 10, 101, bits(1), 4, 1, 0, 0, 0, 0},
      {"_TZE204_lzriup1j _TZE204_gops3slb _TZE204_mwomyz5n _TZE204_cvub6xbb _TZE284_cvub6xbb "
       "_TZE28C1000000_cvub6xbb",
       1, T_BOOL, 1, 0, 2, 10, 3, 10, 101, bits(1), 4, 0, 0, 0, 0, 0},
      {"_TZE284_agcxaw3f",
       1, T_BOOL, 1, 0, 2, 10, 3, 10, 101, bits(1), 4, 0, 0, 0, 0, 113},
      {"_TZE204_aaeaifez _TZE284_aaeaifez _TZE28C1000000_aaeaifez",
       1, T_BOOL, 1, 0, 2, 10, 3, 10, 101, bits(1), 0, 0, 0, 0, 0, 0},
      {"_TZE204_atdqo4nj",
       1, T_BOOL, 1, 0, 2, 10, 3, 10, 102, bits(0), 4, 0, 0, 0, 0, 0},

      // --- da parete: 16 temperatura, 50 setpoint
      {"_TZE204_lpedvtvr",
       1, T_BOOL, 1, 0, 50, 10, 16, 10, 47, bits(0), 2, 0, 0, 0, 0, 0},
      {"_TZE204_xalsoe3m",
       1, T_BOOL, 1, 0, 50, 1, 16, 10, 47, bits(1), 0, 0, 0, 0, 0, 0},
      {"_TZE284_xr5yfele",
       1, T_BOOL, 1, 0, 50, 10, 16, 10, 118, bits(1), 2, 0, 0, 0, 0, 9},
      {"_TZE204_3regm3h6 _TZE204_0hcjew5p _TZE204_6vwfjkcj _TZE284_3regm3h6 _TZE204_ouy7vpm1",
       1, T_BOOL, 1, 0, 50, 10, 16, 10, 0, 0, 2, 7, 0, 0, 0, 0},
      {"_TZE284_khah2lkr _TZE284_48ye65rk",
       125, T_BOOL, 1, 0, 50, 10, 16, 10, 102, bits(1), 128, 0, 0, 0, 0, 0},
      {"_TZE200_khah2lkr",
       125, T_BOOL, 1, 0, 50, 10, 16, 10, 102, bits(1), 0, 0, 0, 0, 0, 0},
      {"_TZE284_rlytpmij",
       1, T_BOOL, 1, 0, 111, 10, 117, 10, 47, bits(0), 2, 1, 0, 0, 0, 0},

      // --- 101 acceso, 102 temperatura, 103 setpoint
      {"_TZE200_ne4pikwm _TZE284_ne4pikwm _TZE284_hcs66axl",
       101, T_BOOL, 1, 0, 103, 10, 102, 10, 3, bits(1), 0, 0, 0, 0, 0, 0},
      {"_TZE284_madl8ejv",
       101, T_BOOL, 1, 0, 103, 10, 102, 10, 0, 0, 0, 0, 0, 0, 0, 0},

      // --- valvole termostatiche: 4 setpoint, 5 temperatura. "Spento" e' uno dei modi
      {"_TZE200_ybsqljjg _TZE200_cxakecfo _TZE200_4aijvczq _TZE200_r5ksy7qo _TZE200_nhxzhga5",
       2, T_ENUM, 1, 2, 4, 10, 5, 10, 3, bits(0), 2, 1, 0, 0, 0, 6},
      {"_TZE200_bvu2wnxz _TZE200_p3dbf6qs",
       2, T_ENUM, 1, 2, 4, 10, 5, 10, 3, bits(0), 2, 1, 0, 0, 0, 0},
      {"_TZE204_vjpaih9f _TZE284_vjpaih9f _TZE284_k6rdmisz _TZE204_k6rdmisz",
       2, T_ENUM, 0, 6, 4, 10, 5, 10, 3, bits(1), 2, 0, 0, 0, 0, 6},
      {"_TZE204_m5r5nlxc",
       2, T_ENUM, 0, 4, 4, 10, 5, 10, 3, bits(0), 2, 0, 0, 0, 0, 6},
      {"_TZE284_16m4bgsv",
       2, T_ENUM, 0, 5, 4, 10, 5, 10, 3, bits(0), 2, 0, 0, 0, 0, 6},
      {"_TZE200_pbo8cj0z _TZE200_eo6xhfbo",
       2, T_ENUM, 0, 5, 4, 10, 5, 10, 49, bits(1), 2, 0, 0, 0, 0, 6},
      {"_TZE284_fziifcxj",
       2, T_ENUM, 3, 5, 4, 10, 5, 10, 0, 0, 2, 3, 0, 0, 0, 6},
      {"_TZE204_eekpf0ft _TZE284_eekpf0ft _TZE204_r7brscr6 _TZE204_p1qrtljn",
       101, T_BOOL, 1, 0, 4, 10, 5, 10, 3, bits(1), 2, 0, 0, 0, 0, 6},
      {"_TZE204_xdtnpp1a _TZE284_xdtnpp1a",
       49, T_ENUM, 1, 0, 4, 10, 5, 10, 3, bits(0), 2, 0, 0, 0, 0, 6},

      // --- valvole termostatiche: 1 modo, 2 setpoint, 3 temperatura
      {"_TZE200_a4bpgplm _TZE200_dv8abrrz _TZE200_z1tyspqw _TZE200_bvrlmajk _TZE204_9mjy74mp "
       "_TZE200_9mjy74mp _TZE200_rtrmfadk _TZE204_rtrmfadk _TZE204_cvcu2p6e",
       1, T_ENUM, 1, 2, 2, 10, 3, 10, 6, bits(1), 1, 1, 0, 0, 0, 13},

      // --- caldo e freddo
      {"_TZE204_cmyc8g5i",  // Engo
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 3, bits(2, 3), 58, 0, 2, 0, 1, 0},
      {"_TZE204_cg8hdnjv _TZE204_lnxdk2ch _TZE204_glk6viwg",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 3, bits(2, 3), 58, 0, 2, 0, 1, 35},
      {"_TZE204_q12rv9gj _TZE284_zgisddrg _TZE284_6l44ypoc _TZE284_ksqviprv _TZE284_qvmmpbye",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 0, 0, 101, 1, 2, 1, 0, 0},
      {"_TZE204_kejkymo4 _TZE204_hpkusvom",
       1, T_BOOL, 1, 0, 16, 10, 24, 10, 0, 0, 0, 0, 2, 1, 0, 0},
      {"_TZE200_dzuqwsyg _TZE204_dzuqwsyg _TZE200_d2nady2a _TZE204_d2nady2a",
       1, T_BOOL, 1, 0, 16, 1, 24, 10, 0, 0, 0, 0, 2, 1, 0, 0},
  };
  return table;
}

const Thermostat *thermostat(const std::string &manufacturer) {
  if (manufacturer.empty()) return nullptr;
  for (const Thermostat &item : thermostats()) {
    const char *found = item.makers;
    while ((found = strstr(found, manufacturer.c_str())) != nullptr) {
      // Il nome intero, non un pezzo.
      const char after = found[manufacturer.size()];
      const bool starts = found == item.makers || found[-1] == ' ';
      if (starts && (after == ' ' || after == '\0')) return &item;
      found++;
    }
  }
  return nullptr;
}

bool isReport(uint8_t command) {
  return command == 0x01 || command == 0x02 || command == 0x05 || command == 0x06 || command == 0x0A;
}

std::vector<Datapoint> parse(const uint8_t *payload, size_t length) {
  std::vector<Datapoint> out;
  size_t index = 2;  // sequenza
  while (index + 4 <= length) {
    Datapoint item;
    item.id = payload[index];
    item.type = payload[index + 1];
    item.length = static_cast<uint16_t>((payload[index + 2] << 8) | payload[index + 3]);
    index += 4;
    if (index + item.length > length) break;
    if (item.numeric()) {
      uint32_t raw = 0;
      for (size_t i = 0; i < item.length; i++) raw = (raw << 8) | payload[index + i];
      item.value = static_cast<int32_t>(raw);
    }
    index += item.length;
    out.push_back(item);
  }
  return out;
}

Bytes encode(uint16_t sequence, const Datapoint &item) {
  const uint8_t size = item.type == T_VALUE ? 4 : 1;
  Bytes out = {static_cast<uint8_t>(sequence >> 8), static_cast<uint8_t>(sequence), item.id,
               item.type, 0x00, size};
  const uint32_t raw = static_cast<uint32_t>(item.value);
  for (int shift = (size - 1) * 8; shift >= 0; shift -= 8) {
    out.push_back(static_cast<uint8_t>(raw >> shift));
  }
  return out;
}

std::string describe(const std::vector<Datapoint> &items) {
  std::string out;
  for (const Datapoint &item : items) {
    if (!out.empty()) out += ' ';
    out += std::to_string(item.id) + '=';
    out += item.numeric() ? std::to_string(item.value) : '[' + std::to_string(item.length) + ']';
  }
  return out;
}

}  // namespace tuya
