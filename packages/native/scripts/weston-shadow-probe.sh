#!/usr/bin/env bash
# Issue #856 probe: measure whether the outer edge of a decorated Qt Wayland
# window shows a soft shadow. Starts nested weston (X11 backend) with a flat
# #FAFAFA output background, runs a decorated Qt Quick window whose client is
# painted a measurable mid grey, captures the weston output window, anchors
# the decorated frame on the grey client rect (the client colour is far from
# both the backdrop and every plausible decoration border/shadow colour), and
# samples pixels outside the frame.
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

SOCKET="shadowprobe$$"
DISPLAY="$DISPLAY" weston --backend=x11-backend.so --socket="$SOCKET" \
    --width=1200 --height=760 -c "$PWD/weston.ini" > weston.log 2>&1 &
WESTON_PID=$!
cleanup() { kill "$PROBE_PID" "$WESTON_PID" 2>/dev/null || true; }
trap cleanup EXIT
for _ in $(seq 1 40); do [ -S "$XDG_RUNTIME_DIR/$SOCKET" ] && break; sleep 0.25; done
[ -S "$XDG_RUNTIME_DIR/$SOCKET" ] || { echo "weston socket never appeared"; tail weston.log; exit 1; }
WIN_ID=$(sed -n 's/.*window id \([0-9]*\).*/\1/p' weston.log | head -1)

WAYLAND_DISPLAY="$SOCKET" QT_QPA_PLATFORM=wayland ./probe "$PWD/Main.qml" > probe.log 2>&1 &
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
same = lambda p, q, t=10: all(abs(a - b) <= t for a, b in zip(p, q))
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
# Walk each side outward from the client edge while the pixels keep the colour
# of the decoration margin just outside the client (border/titlebar). The first
# colour change is the frame's outer edge: a soft shadow starts there.
def edge_x(x0, step, ymid):
    bc = px[x0 + step, ymid]
    x = x0 + step
    while 6 <= x + step <= w - 7 and same(px[x + step, ymid], bc):
        x += step
    return x
xL = edge_x(cx0, -1, midY)
xR = edge_x(cx1, +1, midY)
def edge_y(y0, step, xprobe):
    bc = px[xprobe, y0 + step]
    y = y0 + step
    while 6 <= y + step <= h - 7 and same(px[xprobe, y + step], bc):
        y += step
    return y
# Probe the top edge away from the window middle: centred title text would
# otherwise change the colour of the walk pixel.
yT = edge_y(cy0, -1, cx0 + 30)
yB = edge_y(cy1, +1, midX)
print(f"client rect: x {cx0}..{cx1} y {cy0}..{cy1}; "
      f"frame edges derived: x {xL}..{xR} y {yT}..{yB}")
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
