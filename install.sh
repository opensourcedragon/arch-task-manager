#!/bin/bash
# Builds Task Manager and installs it for you only (no sudo).
#   ./install.sh            build, install, and open it with Ctrl+Shift+Esc
#   ./install.sh --remove   uninstall
set -e
cd "$(dirname "$(readlink -f "$0")")"
bin=$HOME/.local/bin/task-manager data=${XDG_DATA_HOME:-$HOME/.local/share} id=task-manager.desktop
keys() { busctl --user call org.kde.kglobalaccel /kglobalaccel org.kde.KGlobalAccel "$@"; }
me=("$id" _launch "Task Manager" "Task Manager")
combo=117440512   # Ctrl+Shift+Esc: 0x04000000 + 0x02000000 + 0x01000000
if [ "$1" = --remove ]; then
    systemctl --user disable --now task-manager-history.service 2>/dev/null || true
    rm -f "${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user/task-manager-history.service"
    keys unregister ss "$id" _launch >/dev/null 2>&1 || true
    rm -f "$bin" "$data/applications/$id" "$data/icons/hicolor/scalable/apps/task-manager.svg"
    kbuildsycoca6 2>/dev/null || true
    echo "Removed. Settings are still in ~/.config/task-manager, and app history in ~/.local/share/task-manager."; exit
fi
mkdir -p build
qmake6 -o build/Makefile task-manager.pro
make -C build -j"$(nproc)" >build/log 2>&1 || { tail -30 build/log; exit 1; }
install -Dm755 build/task-manager "$bin"
install -Dm644 data/task-manager.svg "$data/icons/hicolor/scalable/apps/task-manager.svg"
mkdir -p "$data/applications"
sed "s|@BIN@|$bin|" data/$id >"$data/applications/$id"
kbuildsycoca6 2>/dev/null || true
owner=$(keys getGlobalShortcutsByKey i $combo 2>/dev/null || true)
if [[ $owner == *'"'* && $owner != *"$id"* ]]; then echo "Ctrl+Shift+Esc already does something else, so it was left alone."
elif keys doRegister as 4 "${me[@]}" >/dev/null 2>&1 && keys setForeignShortcutKeys "asa(ai)" 4 "${me[@]}" 1 4 $combo 0 0 0 >/dev/null 2>&1; then echo "Ctrl+Shift+Esc opens it."; fi
echo "Installed: look for Task Manager in the application menu."
