#!/bin/bash
set -euo pipefail

script="$(dirname "$0")/../../scripts/create-macos-release-image.sh"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/bin" "$work/stage"

cat > "$work/bin/hdiutil" <<'EOF'
#!/bin/bash
set -eu
test "$#" -eq 9
test "$1 $2 $4 $6 $7 $8" = 'create -srcfolder -volname -format UDZO -o'
test -d "$3"
test "$5" = 'Workspace Native'
test ! -e "$9"
echo create >> "$TEST_CALLS"
if [[ "$TEST_MODE" == busy || ( "$TEST_MODE" == transient && $(wc -l < "$TEST_CALLS") -eq 1 ) ]]; then
  printf 'partial\n' > "$9"
  echo 'hdiutil: create failed - Resource busy' >&2
  exit 1
fi
if [[ "$TEST_MODE" == invalid ]]; then
  echo 'hdiutil: create failed - Invalid argument' >&2
  exit 2
fi
printf 'complete\n' > "$9"
EOF
printf '#!/bin/bash\nexit 0\n' > "$work/bin/sleep"
chmod +x "$work/bin/hdiutil" "$work/bin/sleep"
export PATH="$work/bin:$PATH"
export TEST_CALLS="$work/calls"

TEST_MODE=transient bash "$script" "$work/stage" "$work/Workspace Native.dmg"
test "$(wc -l < "$TEST_CALLS")" -eq 2
test "$(cat "$work/Workspace Native.dmg")" = complete
rm -f -- "$work/Workspace Native.dmg"

: > "$TEST_CALLS"
status=0
TEST_MODE=invalid bash "$script" "$work/stage" "$work/Workspace Native.dmg" || status=$?
test "$status" -eq 2
test "$(wc -l < "$TEST_CALLS")" -eq 1
test ! -e "$work/Workspace Native.dmg"

: > "$TEST_CALLS"
status=0
TEST_MODE=busy bash "$script" "$work/stage" "$work/Workspace Native.dmg" || status=$?
test "$status" -eq 1
test "$(wc -l < "$TEST_CALLS")" -eq 4
test ! -e "$work/Workspace Native.dmg"
