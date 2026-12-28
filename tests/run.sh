#!/bin/bash
# tests/run.sh          every test (each with its own settings and desktop bus, six at a time)
# tests/run.sh NAME...  just those
set -e
here=$(cd "$(dirname "$0")/.." && pwd); mkdir -p "$here/build/tests"
qmake6 -o "$here/build/tests/Makefile" "$here/tests/tests.pro"
make -C "$here/build/tests" -j"$(nproc)" >"$here/build/tests/log" 2>&1 || { grep -A3 -E 'error|undefined' "$here/build/tests/log"; exit 1; }
export QT_QPA_PLATFORM=offscreen QTEST_DISABLE_STACK_DUMP=1 T=$here/build/tests here
box=$(mktemp -d); export box; trap 'rm -rf "$box" 2>/dev/null || { sleep 1; rm -rf "$box"; }' EXIT
one() {
    mkdir -p "$box/$1"
    local go="dbus-run-session --"
    if command -v kwin_wayland >/dev/null; then case $1 in      # on a KWin desktop nobody sees; the tray is borrowed from yours
        desktopWindows) go="dbus-run-session -- env -u QT_QPA_PLATFORM TM_KWIN=1 $here/tests/desktop.sh tm-$$-$1" ;;
        tray) go="dbus-run-session -- env -u QT_QPA_PLATFORM TM_TRAY=1 TM_BUS=$DBUS_SESSION_BUS_ADDRESS $here/tests/desktop.sh tm-$$-$1" ;;
    esac; fi
    if XDG_CONFIG_HOME=$box/$1/config XDG_DATA_HOME=$box/$1/data timeout -k 3 40 $go "$T/tests" "$1" >"$T/$1.log" 2>&1 </dev/null; then echo "$(grep -q ^SKIP "$T/$1.log" && echo skipped || echo "ok     ") $1"
    else echo "FAILED  $1"; grep -A4 -E '^FAIL|QFATAL|signal' "$T/$1.log" | head -8; touch "$box/failed"; fi
}
export -f one
if [ $# -gt 0 ]; then printf '%s\n' "$@"; else "$T/tests" -functions 2>/dev/null | tr -d '()' | grep -vx shots; fi | xargs -P6 -I{} bash -c 'one {}'
[ ! -e "$box/failed" ] && echo "All passed."
