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
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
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

# Issue #1056: the backdrop is deliberately distinct from the stock light
# bradient ink (250,249,248 vs the old #fafafa: within two channels, which
# the classifier could not separate). The verdict script MEASURES the
# backdrop from the capture, so this colour only has to be separable from
# the decoration ink and the grey client; the analyzer reports what it saw.
magick -size 1200x760 xc:'#506070' flat.png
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

# The verdict logic lives in weston-shadow-verdict.py next to this script so
# it is unit-testable without weston (packages/native/tests/weston-shadow-probe-test.py).
# Issue #1009: only pixels that darken beyond the backdrop tolerance count as
# shadow evidence; brighter-than-backdrop samples make the verdict INCONCLUSIVE
# instead of a false SHADOW PRESENT. Exit codes: 0 verdict, 1 PROBE FAILED,
# 3 INCONCLUSIVE.
set +e
python3 "$SCRIPT_DIR/weston-shadow-verdict.py" shot.png
VERDICT_RC=$?
set -e
exit "$VERDICT_RC"
