#!/bin/bash
# Witness loop with proper failMsg capture: $1=runs $2=load(0/1) $3=tag
BIN=/home/ubuntu/dev/gate/current/build/gate/native-window-test
CASE=stickerRetryKeyboardActivatesAndPaintsInteractionStates
OUTDIR=/home/ubuntu/dev/lanes/1149/witness
mkdir -p "$OUTDIR"
RUNS="${1:-3}"
LOAD="${2:-0}"
TAG="${3:-solo}"
export DISPLAY=:31
export XDG_RUNTIME_DIR=/run/user/$(id -u)
if [ "$LOAD" = "1" ]; then
  HOGS=""
  for i in 1 2 3 4 5 6 7 8; do (while :; do :; done) & HOGS="$HOGS $!"; done
fi
for i in $(seq 1 "$RUNS"); do
  export CASE XMLOUT="$OUTDIR/$TAG-$i.xml"
  dbus-run-session -- bash -c '
    export DISPLAY=:31 XDG_RUNTIME_DIR=/run/user/'"$(id -u)"' XDG_CURRENT_DESKTOP=Openbox QT_QPA_PLATFORMTHEME=gtk3 QT_QPA_PLATFORM=xcb XAUTHORITY= NO_AT_BRIDGE=1
    eval "$(gnome-keyring-daemon --start --components=secrets 2>/dev/null)"
    /usr/libexec/xdg-desktop-portal-gtk >/dev/null 2>&1 & /usr/libexec/xdg-desktop-portal >/dev/null 2>&1 &
    sleep 1
    "'"$BIN"'" "$CASE" -o "$XMLOUT",xml >/dev/null 2>&1
  '
  python3 - "$XMLOUT" "$TAG" "$i" <<'PY'
import sys, xml.etree.ElementTree as ET
xmlf, tag, i = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    r = ET.parse(xmlf).getroot()
except Exception as e:
    print(f"{tag} {i} NO-XML {e}"); sys.exit()
msgs = [m.text for m in r.iter('Message') if m.get('type') == 'failMsg']
funcs = [f.get('name') for f in r.iter('TestFunction')]
ran = [f for f in funcs if 'sticker' in f]
if not ran:
    print(f"{tag} {i} CRASH (case not run)")
elif msgs:
    print(f"{tag} {i} FAIL: " + " | ".join((m or '')[:160] for m in msgs[:2]))
else:
    print(f"{tag} {i} PASS")
PY
done
if [ "$LOAD" = "1" ]; then for pid in $HOGS; do kill "$pid" 2>/dev/null; done; fi
