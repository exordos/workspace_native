#!/usr/bin/env bash
# Issue #856 probe: measure whether the outer edge of a decorated Qt Wayland
# window shows a soft shadow. Starts nested weston (X11 backend) with a flat
# #FAFAFA output background, runs a minimal decorated Qt Quick window,
# captures the weston output window and samples pixels outside the frame.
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
    view.setColor(QColor(QStringLiteral("#fafafa")));
    view.resize(600, 400);
    view.setSource(QUrl::fromLocalFile(QString::fromLocal8Bit(argv[1])));
    view.setTitle(QStringLiteral("ShadowProbe856"));
    view.show();
    return app.exec();
}
EOF
printf 'import QtQuick\nRectangle { width: 600; height: 400; color: "#fafafa" }\n' > Main.qml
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
bg = lambda p: all(abs(c - 250) <= 2 for c in p)
# locate the probe window: title bar + 1 px border are the non-#fafafa parts
ys = [y for y in range(h) if any(not bg(im.getpixel((x, y))) for x in range(40, w - 40, 6))
      and y > 50 and y < h - 50]
xs = [x for x in range(w) if not bg(im.getpixel((x, (ys[0] + ys[-1]) // 2)))]
x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)
print(f"window bbox: x {x0}..{x1} y {y0}..{y1} (titlebar top at y0)")
bad = []
for n in range(1, 17):
    for (px, py, where) in ((x0 - n, (y0 + y1) // 2, "left"),
                            (x1 + n, (y0 + y1) // 2, "right"),
                            ((x0 + x1) // 2, y1 + n, "below"),
                            ((x0 + x1) // 2, y0 - n, "above")):
        if 0 <= px < w and 0 <= py < h and not bg(im.getpixel((px, py))):
            bad.append((where, n, im.getpixel((px, py))))
if bad:
    print(f"SHADOW PRESENT: {len(bad)} darkened pixels outside the frame, e.g. {bad[:4]}")
else:
    print("NO SHADOW: all sampled pixels outside the frame equal the #FAFAFA backdrop")
EOF
