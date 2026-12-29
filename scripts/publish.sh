#!/usr/bin/env bash
# I firmware sul portale: i gateway li cercano li', non piu' su GitHub.
#
#   scripts/publish.sh [cartella di sheltr-cloud]     (di solito ../sheltr-cloud)
#
# Fa le prove, compila i quattro firmware da questo commit e li copia in backend/firmware del
# portale, con versione, dimensioni e impronte (manifest.json) e con la guida del display in PDF
# (scripts/display_guide.py). Escono alla prossima versione
# del portale: si salva il commit di la' e si lancia  scripts/release.sh.
#
# I gateway confrontano la versione: per proporre un aggiornamento va alzata SHELTR_FW_VERSION
# in platformio.ini e in boards/*/platformio.ini. PlatformIO: quello installato, quello indicato
# in PIO, oppure uno preparato qui in .pio/venv.
set -euo pipefail

cd "$(dirname "$0")/.."
portal="$(cd "${1:-../sheltr-cloud}" 2>/dev/null && pwd)" || { echo "Portale non trovato: indica la cartella di sheltr-cloud." >&2; exit 1; }
[ -d "$portal/backend" ] || { echo "$portal non e' il portale." >&2; exit 1; }
target="$portal/backend/firmware"

if [ -n "$(git status --porcelain)" ]; then
  echo "Ci sono modifiche non salvate: prima il commit, cosi' si sa da cosa viene il firmware." >&2
  exit 1
fi

version_of() { sed -n "s/.*SHELTR_FW_VERSION='\"\([^\"]*\)\"'.*/\1/p" "$1" | head -n 1; }
version="$(version_of platformio.ini)"
for file in boards/*/platformio.ini; do
  [ "$(version_of "$file")" = "$version" ] || { echo "$file ha una versione diversa da platformio.ini ($version)." >&2; exit 1; }
done
commit="$(git rev-parse --short HEAD)"
if [ -f "$target/manifest.json" ]; then
  # Stessa versione da un altro commit: chi l'ha gia' non se ne accorgerebbe.
  python3 - "$target/manifest.json" "$version" "$commit" <<'PY' || exit 1
import json, sys
old = json.load(open(sys.argv[1]))
if old.get("version") == sys.argv[2] and old.get("commit") != sys.argv[3]:
    print(f"Il portale ha gia' la {sys.argv[2]} (commit {old.get('commit')}): alza SHELTR_FW_VERSION.", file=sys.stderr)
    sys.exit(1)
PY
fi

# La guida del display va riletta ogni volta che cambiano schermate o tasti.
last() { git log -1 --format=%ct -- "$@"; }
if [ "$(last src/display_layout.cpp src/panel.cpp src/panel_controls.h src/pairing_screen.h src/restart_chord.h)" -gt "$(last scripts/display_guide.py)" ] \
  && [ "${GUIDA_OK:-}" != 1 ]; then
  echo "Display o tasti sono cambiati dopo la guida: aggiorna i testi in scripts/display_guide.py." >&2
  echo "Se non c'e' niente da cambiare: GUIDA_OK=1 scripts/publish.sh" >&2
  exit 1
fi

pio="${PIO:-$(command -v pio || true)}"
if [ -z "$pio" ]; then
  pio="$PWD/.pio/venv/bin/pio"
  if [ ! -x "$pio" ]; then
    echo "PlatformIO non c'e': lo preparo in .pio/venv."
    python3 -m venv .pio/venv
    .pio/venv/bin/pip install -q --upgrade pip platformio
  fi
fi

echo "==> $version ($commit): prove"
scripts/test.sh

work="$(mktemp -d "${TMPDIR:-/tmp}/cerebro-publish.XXXXXX")"
trap 'rm -rf "$work"' EXIT
python3 scripts/display_guide.py "$work/guida-display.pdf" "$portal"
build() { # cartella, ambiente
  echo "==> $2"
  "$pio" run -d "$1" -e "$2" >"$work/log" 2>&1 || { tail -n 40 "$work/log" >&2; exit 1; }
}
build boards/cerebro-remote cerebro-remote-c6
build boards/cerebro-remote cerebro-remote-s3
build boards/zigbee-coordinator zigbee-coordinator
build . t-eth-lite-esp32s3

python3 - "$target" "$version" "$commit" "$(git log -1 --format=%s)" <<'PY'
import datetime, hashlib, json, pathlib, sys

target, version, commit, notes = pathlib.Path(sys.argv[1]), *sys.argv[2:5]
APP = 0x10000  # dove comincia il programma nell'immagine completa
builds = {
    "remote": ("boards/cerebro-remote/.pio/build/cerebro-remote-c6", "cerebro-remote-c6-merged.bin", True),
    "remote-s3": ("boards/cerebro-remote/.pio/build/cerebro-remote-s3", "cerebro-remote-s3-merged.bin", True),
    "zigbee": ("boards/zigbee-coordinator/.pio/build/zigbee-coordinator", "cerebro-remote-zigbee-merged.bin", False),
    "lite": (".pio/build/t-eth-lite-esp32s3", "sheltr-esp-merged.bin", True),
}
images, files = {}, {}
for key, (folder, merged, updates) in builds.items():
    image = (pathlib.Path(folder) / merged).read_bytes()
    app = (pathlib.Path(folder) / "firmware.bin").read_bytes()
    if image[APP:] != app or version.encode() not in app and key != "zigbee":
        sys.exit(f"{merged}: non contiene il programma appena compilato.")
    images[key] = {"size": len(image)}
    if updates:  # il coordinatore Zigbee si aggiorna solo dalla sua USB
        images[key]["app"] = {"size": len(app), "sha256": hashlib.sha256(app).hexdigest()}
    files[f"{key}.bin"] = image
target.mkdir(exist_ok=True)
for name, data in files.items():
    (target / name).write_bytes(data)
manifest = {
    "version": version,
    "commit": commit,
    "publishedAt": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
    "notes": notes,
    "images": images,
}
(target / "manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
for key, image in images.items():
    print(f"{key}: {image['size'] // 1024} KB")
PY
cp "$work/guida-display.pdf" "$target/guida-display.pdf"
echo "==> $version in $target: ora il commit nel portale e scripts/release.sh."
