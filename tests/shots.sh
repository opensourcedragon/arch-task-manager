#!/bin/bash
# Pictures of every page, without touching your settings:  tests/shots.sh FOLDER
here=$(cd "$(dirname "$0")/.." && pwd); out=$(realpath -m "${1:-$here/build/shots}"); mkdir -p "$out"
box=$(mktemp -d); trap 'rm -rf "$box"' EXIT
XDG_CONFIG_HOME=$box/config XDG_DATA_HOME=$box/data QT_QPA_PLATFORM=offscreen TM_SHOTS=$out timeout 50 dbus-run-session -- "$here/build/tests/tests" shots
