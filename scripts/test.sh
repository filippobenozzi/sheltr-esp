#!/usr/bin/env bash
# Prove del firmware sul computer, senza scheda: compila ed esegue tutto quello che c'e' in test/.
#
#   scripts/test.sh
#
# Serve un compilatore C++17. ArduinoJson si prende da PlatformIO se c'e', altrimenti si scarica.
set -euo pipefail

cd "$(dirname "$0")/.."
work="$(mktemp -d "${TMPDIR:-/tmp}/cerebro-test.XXXXXX")"
trap 'rm -rf "$work"' EXIT

flags="-std=c++17 -Wall -Wextra -O1 -g -fsanitize=undefined -fno-sanitize-recover=undefined"
# Su macOS l'analisi della memoria si blocca all'avvio: la si fa dove funziona.
if [ "$(uname)" = Linux ]; then flags="$flags -fsanitize=address"; fi
cxx="${CXX:-c++}"

json="$(ls -d boards/*/.pio/libdeps/*/ArduinoJson/src .pio/libdeps/*/ArduinoJson/src 2>/dev/null | head -n 1 || true)"
if [ -z "$json" ]; then
  git clone -q --depth 1 --branch v7.4.3 https://github.com/bblanchon/ArduinoJson.git "$work/ArduinoJson"
  json="$work/ArduinoJson/src"
fi

zigbee=boards/zigbee-coordinator/src
# Da una copia: cosi' gli #include trovano le controfigure in test/stubs.
mkdir "$work/schedules" "$work/settings" "$work/zigbee_link" "$work/remote" "$work/relays"
cp src/schedules.* "$work/schedules"
cp src/settings.* src/json_utils.h src/board_pins.h "$work/settings"
cp src/zigbee_link.* src/link_codec.* src/protocol.* src/settings.* src/json_utils.h src/board_pins.h "$work/zigbee_link"

cp src/remote_* src/settings.* src/gateway_apply.h src/json_utils.h src/board_pins.h "$work/remote"

cp src/onboard.* src/onboard_unit.h src/protocol.* src/settings.* src/json_utils.h src/board_pins.h "$work/relays"

names="link orders smtp display panel onboard relays zigbee schedules settings zigbee_link remote"
sources() {
  case "$1" in
    link) echo "-I src test/link_codec_host_test.cpp src/link_codec.cpp src/link_stream.cpp" ;;
    orders) echo "-I src test/cloud_orders_host_test.cpp src/cloud_orders.cpp" ;;
    smtp) echo "-I src test/smtp_session_host_test.cpp src/smtp_session.cpp" ;;
    display) echo "-I src test/display_host_test.cpp src/display_layout.cpp" ;;
    panel) echo "-I src test/panel_host_test.cpp" ;;
    onboard) echo "-I src test/onboard_host_test.cpp" ;;
    relays) echo "-DCEREBRO_REMOTE -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I $work/relays -I test/stubs/onboard -I test/stubs/zigbee -I test/stubs/esp32 -I $json test/relays_host_test.cpp $work/relays/onboard.cpp $work/relays/protocol.cpp $work/relays/settings.cpp" ;;
    zigbee) echo "-I $zigbee test/zigbee_coordinator_host_test.cpp $zigbee/zcl.cpp $zigbee/device.cpp $zigbee/tuya.cpp $zigbee/coordinator.cpp $zigbee/menu.cpp" ;;
    schedules) echo "-I $work/schedules -I test/stubs test/schedules_host_test.cpp $work/schedules/schedules.cpp" ;;
    settings) echo "-DCEREBRO_REMOTE -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I $work/settings -I test/stubs/esp32 -I $json test/settings_host_test.cpp $work/settings/settings.cpp" ;;
    zigbee_link) echo "-DCEREBRO_REMOTE -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I $work/zigbee_link -I test/stubs/zigbee -I test/stubs/esp32 -I $json test/zigbee_link_host_test.cpp $work/zigbee_link/zigbee_link.cpp $work/zigbee_link/link_codec.cpp $work/zigbee_link/protocol.cpp $work/zigbee_link/settings.cpp" ;;
    remote) echo "-DCEREBRO_REMOTE -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -I $work/remote -I test/stubs/remote -I test/stubs/esp32 -I $json test/remote_admin_host_test.cpp $work/remote/remote_admin.cpp $work/remote/remote_config.cpp $work/remote/settings.cpp" ;;
  esac
}

# Ogni prova si compila e gira per conto suo, con un tempo massimo.
for name in $names; do
  (
    # shellcheck disable=SC2046
    "$cxx" $flags $(sources "$name") -o "$work/$name.test" && perl -e 'alarm 60; exec @ARGV' "$work/$name.test"
  ) >"$work/$name.log" 2>&1 &
  echo $! >"$work/$name.pid"
done
failed=0
for name in $names; do
  if wait "$(cat "$work/$name.pid")"; then
    echo "$name: $(tail -n 1 "$work/$name.log")"
  else
    failed=1
    echo "$name: NON riuscita" >&2
    grep -E "error|ERRORE|runtime error" "$work/$name.log" | head -n 20 >&2 || true
    tail -n 5 "$work/$name.log" >&2
  fi
done
exit "$failed"
