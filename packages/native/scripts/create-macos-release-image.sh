#!/bin/bash
set -euo pipefail

source_dir=$1
image=$2
work=$(mktemp -d "${image}.XXXXXX")
trap 'rm -rf -- "$work"' EXIT

# Hosted Intel runners can return Resource busy during image creation.
# Use a fresh path for each attempt so a partial image cannot block the retry.
for retry_delay in 2 5 10 0; do
  attempt="$work/attempt-$retry_delay.dmg"
  if output=$(LC_ALL=C hdiutil create -srcfolder "$source_dir" -volname 'Workspace Native' \
      -format UDZO -o "$attempt" 2>&1); then
    printf '%s\n' "$output"
    mv "$attempt" "$image"
    exit 0
  else
    status=$?
  fi

  printf '%s\n' "$output" >&2
  if (( retry_delay == 0 )) || [[ "$output" != *'hdiutil: create failed - Resource busy'* ]]; then
    exit "$status"
  fi
  echo "Retrying DMG creation in ${retry_delay}s" >&2
  sleep "$retry_delay"
done
