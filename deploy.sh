#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# osrsnx: builds, checks and sends osrsnx.nro to the console with hbmenu's
# NetLoader, and receives its live log on this PC until the run ends.
#   On the console: hold R while opening a game, then press Y in hbmenu.
#   In WSL:  bash deploy.sh <console IP> [osrsnx arguments]
# Results, next to this script: console.log, console-samples.log and
# console-flight.txt.
set -e
DIR=$(dirname "$(readlink -f "$0")")
IP="$1"
shift || true   # anything after the IP goes to osrsnx (e.g. crashtest)
[ -n "$IP" ] || { echo "usage: bash $DIR/deploy.sh <console IP shown by hbmenu's NetLoader>"; exit 1; }
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
cd "$DIR"
make
python3 "$DIR/nro_check.py" "$DIR/osrsnx.nro"
# The listener runs on Windows, which the console can reach (WSL's own
# network is behind NAT).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w "$DIR/netlog_receiver.ps1")" -Dir "$(wslpath -w "$DIR")" &
RECEIVER=$!
sleep 2
echo "Sending osrsnx.nro with arguments: ${*:-(none)}"
"$DEVKITPRO/tools/bin/nxlink" -a "$IP" -r 5 "$DIR/osrsnx.nro" "$@"
wait $RECEIVER || true
echo "Done. The run's log is in $DIR (console.log, console-samples.log, console-flight.txt)."
