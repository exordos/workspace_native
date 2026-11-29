#!/usr/bin/env bash
# Issue #856 probe: measure whether the outer edge of a decorated Qt Wayland
# window shows a soft shadow. Starts nested weston (X11 backend) with a flat
# output background, runs a decorated Qt Quick window whose client is painted
# a measurable mid grey, captures the weston output window, anchors the client
# area on the grey rect (the client colour is far from both the backdrop and
# the decoration ink), derives the frame edges from the known bradient
# decoration geometry, and samples pixels outside the frame.
# See docs/NATIVE_DESKTOP_WINDOW_SHADOW.md. Requires: weston, Qt6 (dev), ImageMagick, python3+PIL.
set -euo pipefail

WORKDIR="${1:-${TMPDIR:-/tmp}/weston-shadow-probe}"
DISPLAY="${DISPLAY:-:31}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
rm -rf "$WORKDIR"; mkdir -p "$WORKDIR"; cd "$WORKDIR"

cat > main.cpp <<'EOF'
#include <QGuiApplication>
#include <QQuickView>
#include <QUrl>
int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    QQuickView view;
    view.setTitle(QStringLiteral("ShadowProbe856"));
    view.setColor(QColor(QStringLiteral("#7f7f7f")));
    view.resize(600, 400);
    view.setSource(QUrl::fromLocalFile(QString::fromLocal8Bit(argv[1])));
    view.setTitle(QStringLiteral("ShadowProbe856"));
    view.show();
    return app.exec();
}
EOF
printf 'import QtQuick\nRectangle { width: 600; height: 400; color: "#7f7f7f" }\n' > Main.qml
g++ -O1 main.cpp -o probe $(pkg-config --cflags --libs Qt6Quick)

magick -size 1200x760 xc:'#fafafa' flat.png
cat > weston.ini <<EOF
[core]
backend=x11-backend.so
[shell]
background-type=scale-crop
background-image=$PWD/flat.png
EOF

# Reject unsupported decoration overrides before launching anything: the
# sampler derives the frame edges from bradient geometry only (see the
# sampler comments below for the measured adwaita false-positive).
DECOR="${QT_WAYLAND_DECORATION:-bradient}"
if [ "$DECOR" != bradient ]; then
    echo "ERROR: QT_WAYLAND_DECORATION=$DECOR is not supported: the sampler derives the frame edges from the bradient QMargins(3,30,3,3) only; any other decoration's ink fakes a SHADOW PRESENT verdict. Unset the variable (the script pins bradient itself)." >&2
    exit 2
fi

SOCKET="shadowprobe$$"
DISPLAY="$DISPLAY" weston --backend=x11-backend.so --socket="$SOCKET" \
    --width=1200 --height=760 -c "$PWD/weston.ini" > weston.log 2>&1 &
WESTON_PID=$!
cleanup() { kill "${PROBE_PID:-}" "$WESTON_PID" 2>/dev/null || true; }
trap cleanup EXIT
for _ in $(seq 1 40); do [ -S "$XDG_RUNTIME_DIR/$SOCKET" ] && break; sleep 0.25; done
[ -S "$XDG_RUNTIME_DIR/$SOCKET" ] || { echo "weston socket never appeared"; tail weston.log; exit 1; }
WIN_ID=$(sed -n 's/.*window id \([0-9]*\).*/\1/p' weston.log | head -1)

# Pin the client-side decoration key: on Ubuntu 26.04 both the qtwayland
# adwaita plugin and the qtbase bradient plugin ship as wayland-decoration-client
# plugins, and on this host's probe environment with QT_WAYLAND_DECORATION
# unset the factoryloader resolved to adwaita (measured 2026-11-29 via
# QT_DEBUG_PLUGINS: libadwaita.so loaded), whose 40 px titlebar does not match
# the 3/30/3 frame geometry the sampler below derives. The witness target is
# the decoration the issue measures (bradient, see
# docs/NATIVE_DESKTOP_WINDOW_SHADOW.md). The override is deliberately not
# accepted for any other value: the sampler below derives the frame edges from
# bradient's geometry only, so another decoration's ink (e.g. adwaita's 40 px
# titlebar) would be counted as shadow and fake a SHADOW PRESENT verdict
# (reproduced 2026-11-29: QT_WAYLAND_DECORATION=adwaita reports 10 darkened
# "shadow" pixels on an unpatched build).
WAYLAND_DISPLAY="$SOCKET" QT_QPA_PLATFORM=wayland QT_WAYLAND_DECORATION="bradient" ./probe "$PWD/Main.qml" > probe.log 2>&1 &
PROBE_PID=$!
sleep 3
DISPLAY="$DISPLAY" magick import -window "$WIN_ID" shot.png

python3 - "$SOCKET" <<'EOF'
import sys
from PIL import Image
im = Image.open("shot.png").convert("RGB")
w, h = im.size
px = im.load()
bg = lambda p: all(abs(c - 250) <= 2 for c in p)
grey = lambda p: all(abs(c - 127) <= 14 for c in p)
# The #7f7f7f client rect is the only large grey object in the capture; it pins
# the client-area bounds regardless of decoration or palette. Tiny grey specks
# (caption text anti-aliasing) are excluded by requiring solid rows/columns.
# A shadow of any colour then falls OUTSIDE the frame derived from it.
grey_count = lambda y: sum(1 for x in range(0, w, 2) if grey(px[x, y]))
runs, cur = [], []
for y in range(h):
    if grey_count(y) > 100:
        cur.append(y)
    elif cur:
        runs.append(cur); cur = []
if cur:
    runs.append(cur)
if not runs:
    print("PROBE FAILED: grey client rect not found in the capture")
    sys.exit(1)
cyr = max(runs, key=len)
cy0, cy1 = cyr[0], cyr[-1]
colrun = lambda x: sum(1 for y in range(cy0, cy1 + 1, 2) if grey(px[x, y]))
cruns, cur = [], []
for x in range(w):
    if colrun(x) > (cy1 - cy0) // 4:
        cur.append(x)
    elif cur:
        cruns.append(cur); cur = []
if cur:
    cruns.append(cur)
cxr = max(cruns, key=len)
cx0, cx1 = cxr[0], cxr[-1]
if cx1 - cx0 < 100 or cy1 - cy0 < 100:
    print("PROBE FAILED: grey client rect too small to be the probe window")
    sys.exit(1)
midY, midX = (cy0 + cy1) // 2, (cx0 + cx1) // 2
# Frame edges come from KNOWN decoration geometry, not colour similarity to
# the margin (review #1002 finding): a soft shadow whose colours stay within
# walk tolerance of the margin (#EFEFEF margin vs #E8E8E8..#F9F9F9 shadow)
# would absorb the walk and report no shadow. The probe environment resolves
# xdg-decoration to Qt's client-side bradient fallback, whose Full margins
# are QMargins(3, 30, 3, 3) with a zero shadow margin (qtbase
# src/plugins/platforms/wayland/plugins/decorations/bradient/main.cpp:149;
# docs/NATIVE_DESKTOP_WINDOW_SHADOW.md). Any real shadow must therefore fall
# strictly outside the geometry-derived frame edges.
# These margins are DEVICE pixels at any Qt scale factor: the decoration
# margins are added to the window geometry in surface (device) coordinates
# with no device-pixel-ratio factor (bradient main.cpp:340 computes the
# surface size as geometry().marginsAdded(clientSideMargins()); qtbase
# qwaylandwindow.cpp windowContentGeometry() does the same). Measured under
# QT_SCALE_FACTOR=1.5 on this Qt build: client rect scaled to exactly
# 900x600 px while the decoration bands stayed 3/30/3 px ink. The effective
# scale is printed below so every capture carries that audit evidence.
BORDER_L, TITLE_T, BORDER_R, BORDER_B = 3, 30, 3, 3
CLIENT_W_LOGICAL = 600  # must match view.resize/Main.qml in the probe app
scale = (cx1 - cx0 + 1) / CLIENT_W_LOGICAL
xL, xR = cx0 - BORDER_L, cx1 + BORDER_R
yT, yB = cy0 - TITLE_T, cy1 + BORDER_B
# Sanity: the band just outside the client rect must be decoration ink, not
# the backdrop, or this is not a bradient-decorated capture.
if bg(px[cx0 - 1, midY]) or bg(px[midX, cy0 - 1]):
    print("PROBE FAILED: no decoration band outside the client rect")
    sys.exit(1)
print(f"client rect: x {cx0}..{cx1} y {cy0}..{cy1} "
      f"(effective scale {scale:.2f}; bradient margins are device px at any scale) ; "
      f"frame edges from bradient geometry: x {xL}..{xR} y {yT}..{yB}")
bad = []
for n in range(1, 17):
    for (sx, sy, where) in ((xL - n, midY, "left"),
                            (xR + n, midY, "right"),
                            (midX, yB + n, "below"),
                            (midX, yT - n, "above")):
        if where == "above" and sy < 32:
            continue  # never sample the host weston caption band
        if 0 <= sx < w and 0 <= sy < h and not bg(px[sx, sy]):
            bad.append((where, n, tuple(px[sx, sy])))
if bad:
    print(f"SHADOW PRESENT: {len(bad)} darkened pixels outside the frame, e.g. {bad[:4]}")
else:
    print("NO SHADOW: all sampled pixels outside the frame equal the #FAFAFA backdrop")
EOF
