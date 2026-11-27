#!/bin/bash
# Compile+witness #968 replay on gate tree @0704b4b9
set -x
cd /home/ubuntu/dev/gate/current || exit 91
git checkout -- docs packages 2>&1 | tail -1
git checkout 0704b4b9 2>&1 | tail -2
for f in docs/NATIVE_DESKTOP_MAIL_FOLDERS.md packages/native/qml/NativeMailReader.qml packages/native/src/mail-store.cpp packages/native/src/mail-store.h packages/native/tests/native-mail-test.cpp packages/native/translations/workspace_ru.ts; do
  cp "/home/ubuntu/dev/lanes/968/$f" "/home/ubuntu/dev/gate/current/$f" || exit 92
done
cmake --build build/gate --target native-mail-test --parallel 6
BUILD_RC=$?
echo "BUILD_RC=$BUILD_RC"
if [ $BUILD_RC -eq 0 ]; then
  BIN=$(find build/gate -name 'native-mail-test' -type f -perm -u+x | head -1)
  echo "BIN=$BIN"
  env -u DISPLAY -u QT_DEBUG_PLUGINS -u QT_QPA_PLATFORMTHEME -u QT_QPA_PLATFORM -u QT_PLUGIN_PATH -u WAYLAND_DISPLAY \
    QT_QPA_PLATFORM=offscreen NO_AT_BRIDGE=1 HOME=/home/ubuntu XDG_RUNTIME_DIR=/run/user/$(id -u) \
    "$BIN" 2>&1 | grep -E '^(PASS|FAIL|XPASS|QWARN|Totals)' 
  echo "TEST_RC=${PIPESTATUS[0]}"
fi
# restore overlays (leave tree checked at tip)
cd /home/ubuntu/dev/gate/current && git checkout -- docs packages
echo WITNESS-DONE
