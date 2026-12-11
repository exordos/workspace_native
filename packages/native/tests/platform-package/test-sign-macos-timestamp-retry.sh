#!/usr/bin/env bash
# Guard the codesign timestamp-retry hardening from issue #1481.
#
# The 0.83.0 tag lost its macOS assets because the sign leg died mid-bundle on
# "The timestamp service is not available." - a transient Apple stamping
# outage. The workflow retry chain only covers infra cancels, so a FAILED sign
# leg publishes no assets and the run stays red until a human reruns it. The
# sign script must self-heal the transient shape: bounded retry with backoff
# when (and only when) the failure is the timestamp-service error.
#
# The helper is extracted from the shipped script between markers so this
# test exercises the exact production code with a stubbed `codesign`.
set -uo pipefail

here=$(cd "$(dirname "$0")" && pwd)
script="$here/../../scripts/sign-macos-release.sh"
if [ ! -f "$script" ]; then
  echo "FAIL: script not found: $script"
  exit 1
fi
helper=$(sed -n '/# codesign_ts:begin/,/# codesign_ts:end/p' "$script")
if [ -z "$helper" ]; then
  echo "FAIL: sign-macos-release.sh carries no codesign_ts helper block"
  exit 1
fi

fail=0
check() { # name expected actual
  if [ "$2" = "$3" ]; then
    echo "ok   $1"
  else
    echo "FAIL $1: expected [$2] got [$3]"
    fail=1
  fi
}

run_case() { # $1 = stub mode: last-ok | always-ts | other-error
  local counter
  counter=$(mktemp)
  HELPER_BLOCK="$helper" MODE="$1" COUNTER="$counter" bash -c '
    set -uo pipefail
    codesign() {
      echo $(( $(cat "$COUNTER") + 1 )) > "$COUNTER"
      case "$MODE" in
        last-ok)
          if [ "$(cat "$COUNTER")" -lt 3 ]; then
            echo "/tmp/App: The timestamp service is not available." >&2
            return 1
          fi
          echo "replacing existing signature"
          return 0 ;;
        always-ts)
          echo "/tmp/App: The timestamp service is not available." >&2
          return 1 ;;
        other-error)
          echo "/tmp/App: code object is not signed at all" >&2
          return 1 ;;
      esac
    }
    sleep() { :; }
    eval "$HELPER_BLOCK"
    codesign_ts --force --timestamp /tmp/App
    echo "rc=$?"
    echo "calls=$(cat "$COUNTER")"
  ' 2>/dev/null
  rm -f "$counter"
}

# A: timestamp error twice, then success -> wrapper succeeds after 3 calls.
out=$(run_case last-ok)
check "transient-recovers rc" "rc=0" "$(grep '^rc=' <<<"$out")"
check "transient-recovers calls" "calls=3" "$(grep '^calls=' <<<"$out")"

# B: unrelated codesign failure must NOT be retried.
out=$(run_case other-error)
check "other-error fails fast rc" "rc=1" "$(grep '^rc=' <<<"$out")"
check "other-error fails fast calls" "calls=1" "$(grep '^calls=' <<<"$out")"

# C: persistent timestamp outage is bounded (no endless loop) and still red.
out=$(run_case always-ts)
check "persistent-outage gives up rc" "rc=1" "$(grep '^rc=' <<<"$out")"
check "persistent-outage gives up calls" "calls=3" "$(grep '^calls=' <<<"$out")"

# D: every --timestamp codesign call site in the shipped script goes through
# the retry helper (a bare call would re-introduce the silent asset drop).
if grep -nE '(^|[^_[:alnum:]])codesign "\$\{codesign_args' "$script" | grep -v codesign_ts; then
  echo "FAIL: raw codesign call with codesign_args (--timestamp) outside the retry helper"
  fail=1
else
  echo "ok   all codesign_args call sites use codesign_ts"
fi
if grep -q 'codesign --keychain' "$script"; then
  echo "FAIL: the DMG codesign call must use the retry helper too"
  fail=1
else
  echo "ok   DMG signature call uses codesign_ts"
fi

exit "$fail"
