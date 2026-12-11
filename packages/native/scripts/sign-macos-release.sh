#!/bin/bash
set -euo pipefail

for name in MACOS_CERTIFICATE_P12_BASE64 MACOS_CERTIFICATE_PASSWORD \
  APPLE_API_PRIVATE_KEY_P8_BASE64 APPLE_API_KEY_ID APPLE_API_ISSUER_ID; do
  if [[ -z "${!name:-}" ]]; then
    echo "::error::Missing macOS release secret: $name" >&2
    exit 1
  fi
done

input=$1
output=$2
image="${output%.zip}.dmg"
version=$3
entitlements="$(dirname "$0")/../packaging/macos-release.entitlements"

umask 077
work=$(mktemp -d "$RUNNER_TEMP/workspace-signing.XXXXXX")
keychain="$work/signing.keychain-db"
trap 'security delete-keychain "$keychain" 2>/dev/null || true; rm -rf "$work"' EXIT
keychain_password=$(openssl rand -hex 32)
printf '%s' "$MACOS_CERTIFICATE_P12_BASE64" | base64 -D > "$work/certificate.p12"
printf '%s' "$APPLE_API_PRIVATE_KEY_P8_BASE64" | base64 -D > "$work/AuthKey.p8"
security create-keychain -p "$keychain_password" "$keychain"
security set-keychain-settings -lut 3600 "$keychain"
security unlock-keychain -p "$keychain_password" "$keychain"
security import "$work/certificate.p12" -f pkcs12 -k "$keychain" \
  -P "$MACOS_CERTIFICATE_PASSWORD" -T /usr/bin/codesign
security set-key-partition-list -S apple-tool:,apple: -k "$keychain_password" "$keychain"
security list-keychains -d user -s "$keychain"
identity=$(security find-identity -v -p codesigning "$keychain" |
  awk '/"Developer ID Application: / { print $2 }')
if [[ ! "$identity" =~ ^[[:xdigit:]]{40}$ ]]; then
  echo '::error::The P12 must contain exactly one valid Developer ID Application identity' >&2
  exit 1
fi

stage="$work/stage"
ditto -x -k "$input" "$stage"
app="$stage/workspace-native.app"
test -x "$app/Contents/MacOS/workspace-native"
test "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")" = "$version"
helper="$app/Contents/Frameworks/QtWebEngineCore.framework/Helpers/QtWebEngineProcess.app"
helper_entitlements="$helper/Contents/Resources/QtWebEngineProcess.entitlements"
test -f "$helper_entitlements"
codesign_args=(--force --keychain "$keychain" --sign "$identity" --options runtime --timestamp)

# codesign_ts:begin
# codesign_ts ARGS... - runs codesign and retries (bounded, linear backoff)
# ONLY when it fails with the transient Apple timestamp-service outage
# ("The timestamp service is not available."). Issue #1481: the 0.83.0 tag
# lost its macOS assets when codesign died on that error mid-framework and
# nothing retried it - the workflow safety net only covers infra cancels, so
# a FAILED sign leg silently dropped the platform. Any other failure
# propagates immediately and unchanged.
codesign_ts() {
  local attempt=1 output status
  while :; do
    output=$(codesign "$@" 2>&1) && status=0 || status=$?
    printf '%s\n' "$output"
    if [ "$status" -eq 0 ]; then
      return 0
    fi
    if printf '%s\n' "$output" | grep -qi "timestamp service is not available"; then
      if [ "$attempt" -lt 3 ]; then
        echo "codesign: timestamp service unavailable, retry $attempt of 2 after backoff" >&2
        sleep $((attempt * 10))
        attempt=$((attempt + 1))
        continue
      fi
    fi
    return "$status"
  done
}
# codesign_ts:end

# Sign nested Mach-O code before sealing the enclosing bundles. The Qt
# WebEngine subprocess needs the entitlements supplied with its Qt build.
find "$app/Contents" -depth \( -type f -o -type d \( -name '*.framework' -o -name '*.app' \) \) \
  -print0 > "$work/signing-paths"
while IFS= read -r -d '' item; do
  case "$item" in
    */QtWebEngineProcess.app)
      codesign_ts "${codesign_args[@]}" --entitlements "$helper_entitlements" "$item"
      ;;
    *.framework|*.app)
      codesign_ts "${codesign_args[@]}" "$item"
      ;;
    *)
      if [[ "$(file -b "$item")" == Mach-O* ]]; then
        codesign_ts "${codesign_args[@]}" "$item"
      fi
      ;;
  esac
done < "$work/signing-paths"
codesign_ts "${codesign_args[@]}" --entitlements "$entitlements" "$app"
codesign --verify --deep --strict "$app"

notarize() {
  xcrun notarytool submit "$1" --wait --output-format json \
    --key "$work/AuthKey.p8" --key-id "$APPLE_API_KEY_ID" --issuer "$APPLE_API_ISSUER_ID" \
    | tee "$work/notary.json"
  jq -e '.status == "Accepted"' "$work/notary.json" > /dev/null
}

ditto -c -k --sequesterRsrc "$stage" "$work/submission.zip"
notarize "$work/submission.zip"
xcrun stapler staple "$app"
ditto -c -k --sequesterRsrc "$stage" "$output"

image_source="$work/image"
ditto "$stage" "$image_source"
ln -s /Applications "$image_source/Applications"
hdiutil create -srcfolder "$image_source" -volname 'Workspace Native' -format UDZO -o "$image"
bundle_id=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$app/Contents/Info.plist")
codesign_ts --keychain "$keychain" --sign "$identity" --timestamp --identifier "$bundle_id.dmg" "$image"
notarize "$image"
xcrun stapler staple "$image"
