#!/bin/bash
# Solo witness for #1017: warm-navigation traffic pin with the sweep parked.
set -u
export DISPLAY=:31
export XDG_RUNTIME_DIR=/run/user/$(id -u)
run_case() {
  dbus-run-session -- bash -c "
    export DISPLAY=:31 XDG_RUNTIME_DIR=/run/user/$(id -u)
    export XAUTHORITY= QT_QPA_PLATFORM=xcb NO_AT_BRIDGE=1
    export XDG_CURRENT_DESKTOP=Openbox QT_QPA_PLATFORMTHEME=gtk3
    /usr/libexec/xdg-desktop-portal-gtk >/dev/null 2>&1 &
    /usr/libexec/xdg-desktop-portal >/dev/null 2>&1 &
    sleep 1
    cd /home/ubuntu/dev/gate/current/build/gate
    ./native-window-test $1 >/tmp/w3-$1.log 2>&1
    rc=\$?
    grep -E '^(PASS|FAIL|FAIL!|Totals|QFATAL|QWARN)' /tmp/w3-$1.log
    echo RC_\${rc}_for_$1
  "
}
for i in 1 2; do run_case warmNavigationUsesVerifiedSavedPagesWithoutExtraHttpRequests; done
echo WITNESS-DONE
