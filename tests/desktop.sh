#!/bin/bash
# Runs a program on an invisible KWin desktop:  desktop.sh SOCKET PROGRAM ARGS...
socket=$1; shift
if [ -n "$TM_INSIDE" ]; then
    [ -n "$TM_BUS" ] && export DBUS_SESSION_BUS_ADDRESS=$TM_BUS
    QT_QPA_PLATFORM=wayland "$@"; echo $? >"$TM_INSIDE"; exit
fi
export TM_INSIDE=$(mktemp)
kwin_wayland --virtual --width 1280 --height 860 --no-lockscreen --socket "$socket" --exit-with-session "$(printf '%q ' "$0" "$socket" "$@")"
code=$(cat "$TM_INSIDE"); rm -f "$TM_INSIDE"; exit "${code:-1}"
