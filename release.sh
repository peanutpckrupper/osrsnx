#!/usr/bin/env bash
# Builds an osrsnx release: a clean console build, osrsnx Sign-in for Windows,
# and a zip laid out for the SD card. Run in WSL:
#   bash release.sh
# Result: release/osrsnx-<version>.zip, and release/osrsnx-<version>-notes.md
# (this version's CHANGELOG.md section, for the GitHub release).
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
ROOT=$(pwd)
SIGNIN="$ROOT/signin"
VERSION=$(sed -n 's/^APP_VERSION[[:space:]]*:=[[:space:]]*\([^[:space:]]*\).*/\1/p' Makefile)
CVERSION=$(sed -n 's/^#define OSRSNX_VERSION "\(.*\)"/\1/p' source/main.c)
if [ -z "$VERSION" ] || [ "$VERSION" != "$CVERSION" ]; then
    echo "Version mismatch: Makefile APP_VERSION '$VERSION', source/main.c OSRSNX_VERSION '$CVERSION'" >&2
    exit 1
fi
NAME="osrsnx-$VERSION"
OUT="$ROOT/release/$NAME"
echo "== osrsnx $VERSION"

# 1. The console build, from scratch (a stale .nacp keeps an old version/author).
make clean >/dev/null
make -j"$(nproc)"
[ -s osrsnx.nro ] || { echo "make produced no osrsnx.nro" >&2; exit 1; }

# 2. osrsnx Sign-in with the .NET Framework compiler that ships with Windows.
CSC=/mnt/c/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe
[ -x "$CSC" ] || CSC=/mnt/c/Windows/Microsoft.NET/Framework/v4.0.30319/csc.exe
[ -x "$CSC" ] || { echo "No .NET Framework 4 csc.exe under C:\\Windows\\Microsoft.NET" >&2; exit 1; }
( cd "$SIGNIN" && "$CSC" /nologo /target:winexe /optimize+ /r:System.Windows.Forms.dll /r:System.Drawing.dll \
      /out:osrsnx-signin.exe osrsnx-signin.cs )
[ -s "$SIGNIN/osrsnx-signin.exe" ] || { echo "osrsnx-signin.exe was not built" >&2; exit 1; }

# 3. The layout: SD card files under sd/, the PC app under pc/.
rm -rf "$OUT" "$OUT.zip"
mkdir -p "$OUT/sd/switch/osrsnx" "$OUT/pc"
cp osrsnx.nro "$OUT/sd/switch/osrsnx.nro"
cp "$ROOT/release-files/PUT-YOUR-APKS-HERE.txt" "$OUT/sd/switch/osrsnx/"
cp "$SIGNIN/osrsnx-signin.exe" "$OUT/pc/"
sed "s/@VERSION@/$VERSION/g" "$ROOT/release-files/README.txt" | sed 's/$/\r/' > "$OUT/README.txt"
sed -i 's/$/\r/' "$OUT/sd/switch/osrsnx/PUT-YOUR-APKS-HERE.txt"

# 4. Check the packed NRO against the build, then zip with checksums.
python3 nro_check.py osrsnx.nro "$OUT/sd/switch/osrsnx.nro"
( cd "$OUT" && sha256sum sd/switch/osrsnx.nro pc/osrsnx-signin.exe | sed 's/$/\r/' > SHA256SUMS.txt )
python3 - "$ROOT/release" "$NAME" <<'PY'
import os, sys, zipfile
base, name = sys.argv[1], sys.argv[2]
src = os.path.join(base, name)
with zipfile.ZipFile(os.path.join(base, name + ".zip"), "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for d, _, files in os.walk(src):
        for f in sorted(files):
            p = os.path.join(d, f)
            z.write(p, os.path.join(name, os.path.relpath(p, src)))
PY
# 5. The GitHub release notes: this version's section of CHANGELOG.md.
awk -v v="## $VERSION" '$0==v{on=1;next} /^## /{if(on)exit} on' CHANGELOG.md > "$ROOT/release/$NAME-notes.md"
[ -s "$ROOT/release/$NAME-notes.md" ] || { echo "CHANGELOG.md has no '## $VERSION' section" >&2; exit 1; }
echo
echo "Release: $ROOT/release/$NAME.zip"
echo "Notes:   $ROOT/release/$NAME-notes.md"
cat "$OUT/SHA256SUMS.txt"
