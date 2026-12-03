#!/bin/bash
# Run the window bucket part3 (CI shard shape) on the fix build, twice.
export DISPLAY=:31
export XDG_RUNTIME_DIR=/run/user/$(id -u)
for i in 1 2; do
  dbus-run-session -- bash -c '
    export DISPLAY=:31 XDG_RUNTIME_DIR=/run/user/'"$(id -u)"' XDG_CURRENT_DESKTOP=Openbox QT_QPA_PLATFORMTHEME=gtk3 XAUTHORITY= NO_AT_BRIDGE=1
    eval "$(gnome-keyring-daemon --start --components=secrets 2>/dev/null)"
    /usr/libexec/xdg-desktop-portal-gtk >/dev/null 2>&1 & /usr/libexec/xdg-desktop-portal >/dev/null 2>&1 &
    sleep 1
    ctest --test-dir /home/ubuntu/dev/gate/current/build/gate -R "^native-native-window-part3$" --output-on-failure 2>&1 | grep -E "(Passed|Failed|Passed [0-9]+%|native-native-window-part3)"
  '
  echo "bucket run $i rc=$?"
done
