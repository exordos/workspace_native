#!/bin/bash
# Repro for #1149 hover flake: solo runs then optional CPU-hog load runs of one window case
BIN=/home/ubuntu/dev/gate/current/build/gate/native-window-test
CASE=stickerRetryKeyboardActivatesAndPaintsInteractionStates
OUTDIR=/home/ubuntu/dev/lanes/1149
RUNS="${1:-2}"
LOAD="${2:-0}"

export DISPLAY=:31
export XDG_RUNTIME_DIR=/run/user/$(id -u)

if [ "$LOAD" = "1" ]; then
  HOGS=""
  for i in 1 2 3 4 5 6 7 8; do
    (while :; do :; done) & HOGS="$HOGS $!"
  done
  echo "hogs:$HOGS"
fi

for i in $(seq 1 "$RUNS"); do
  export CASE XMLOUT="$OUTDIR/witness-solo-$i.xml"
  dbus-run-session -- bash -c '
    export DISPLAY=:31 XDG_RUNTIME_DIR=/run/user/'"$(id -u)"' XDG_CURRENT_DESKTOP=Openbox QT_QPA_PLATFORMTHEME=gtk3 QT_QPA_PLATFORM=xcb XAUTHORITY= NO_AT_BRIDGE=1
    eval "$(gnome-keyring-daemon --start --components=secrets)"
    /usr/libexec/xdg-desktop-portal-gtk >/dev/null 2>&1 & /usr/libexec/xdg-desktop-portal >/dev/null 2>&1 &
    sleep 1
    "'"$BIN"'" "$CASE" -o "$XMLOUT",xml 2>&1 | grep -E "^(PASS|FAIL|FAIL!|Totals)"
  '
  echo "run $i rc=$?"
done

if [ "$LOAD" = "1" ]; then
  for pid in $HOGS; do kill "$pid" 2>/dev/null; done
fi
