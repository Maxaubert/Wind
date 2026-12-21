#!/bin/zsh
# Copyright (c) 2026 Max Aubert. All rights reserved.
# Proprietary source-available software; see LICENSE. SPDX-License-Identifier: LicenseRef-Wind-Proprietary
# The public Mac release: build/Wind.app with the licence and notices inside, zipped with ditto to
# dist/Wind-mac-<version>.zip. Run by .github/workflows/mac.yml on a macOS runner; works the same locally.
#
# Two ways, written to dist/signing.txt for the release notes (and so the app's updater can tell):
# - developer-id: WIND_RELEASE_IDENTITY names a "Developer ID Application" identity (in WIND_KEYCHAIN when
#   set) and notarization credentials are given: an App Store Connect API key (WIND_NOTARY_KEY = path of
#   the .p8, WIND_NOTARY_KEY_ID, WIND_NOTARY_ISSUER) or an Apple ID (WIND_NOTARY_APPLE_ID,
#   WIND_NOTARY_TEAM_ID, WIND_NOTARY_PASSWORD, an app-specific password). WindGuard and Wind.app are signed
#   with the hardened runtime and a timestamp, zipped, notarized (notarytool --wait), stapled and zipped again.
# - adhoc: without them, signed ad hoc as before (Gatekeeper asks once; the app cannot update itself).
# Never prints a secret: credentials go to notarytool as arguments only.
set -euo pipefail
cd "${0:A:h}/.."
VERSION=$(cat VERSION)
WIND_SIGN=adhoc scripts/build.sh
APP=build/Wind.app
cp ../LICENSE "$APP/Contents/Resources/LICENSE.txt"
cp ../THIRD-PARTY-NOTICES.md "$APP/Contents/Resources/THIRD-PARTY-NOTICES.md"
# The test-only command channel must never ship (CLAUDE.md). Its short literals are inlined (strings
# cannot see them); this log text is in a test build only (checked both ways 2026-11-02).
if strings "$APP/Contents/MacOS/Wind" | grep -q 'settoggle result'; then
  echo "release build contains the test command channel"; exit 1
fi
mkdir -p dist
ZIP="dist/Wind-mac-$VERSION.zip"
rm -f "$ZIP" dist/signing.txt

ID="${WIND_RELEASE_IDENTITY:-}"
NOTARY=()
if [[ -n "${WIND_NOTARY_KEY:-}" && -n "${WIND_NOTARY_KEY_ID:-}" && -n "${WIND_NOTARY_ISSUER:-}" ]]; then
  NOTARY=(--key "$WIND_NOTARY_KEY" --key-id "$WIND_NOTARY_KEY_ID" --issuer "$WIND_NOTARY_ISSUER")
elif [[ -n "${WIND_NOTARY_APPLE_ID:-}" && -n "${WIND_NOTARY_TEAM_ID:-}" && -n "${WIND_NOTARY_PASSWORD:-}" ]]; then
  NOTARY=(--apple-id "$WIND_NOTARY_APPLE_ID" --team-id "$WIND_NOTARY_TEAM_ID" --password "$WIND_NOTARY_PASSWORD")
fi
if [[ -n "$ID" && "$ID" != "Developer ID Application: "* ]]; then
  echo "WIND_RELEASE_IDENTITY must be a Developer ID Application identity"; exit 1
fi
if [[ -n "$ID" && ${#NOTARY[@]} -eq 0 ]]; then
  echo "a Developer ID identity but no notarization credentials: refusing to publish a signed, unnotarized build"; exit 1
fi

KC=()
[[ -n "${WIND_KEYCHAIN:-}" ]] && KC=(--keychain "$WIND_KEYCHAIN")
sign() { codesign --force "$@" "$APP/Contents/MacOS/WindGuard" && codesign --force "$@" "$APP"; }

if [[ -n "$ID" ]]; then
  # WindGuard first, then the bundle (the copies above changed it).
  sign --options runtime --timestamp "${KC[@]}" -s "$ID"
  codesign --verify --deep --strict "$APP"
  TEAM=$(codesign -dv "$APP" 2>&1 | sed -n 's/^TeamIdentifier=//p')
  for f in "$APP" "$APP/Contents/MacOS/WindGuard"; do
    codesign --verify --strict -R "=anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists and certificate leaf[field.1.2.840.113635.100.6.1.13] exists and certificate leaf[subject.OU] = \"$TEAM\"" "$f"
  done
  ditto -c -k --keepParent "$APP" "$ZIP"
  echo "notarizing (team $TEAM)..."
  OUT=$(xcrun notarytool submit "$ZIP" "${NOTARY[@]}" --wait --output-format json)
  STATUS=$(python3 -c 'import json,sys; print(json.loads(sys.argv[1]).get("status",""))' "$OUT")
  SUB=$(python3 -c 'import json,sys; print(json.loads(sys.argv[1]).get("id",""))' "$OUT")
  if [[ "$STATUS" != "Accepted" ]]; then
    echo "notarization: $STATUS (submission $SUB)"
    [[ -n "$SUB" ]] && xcrun notarytool log "$SUB" "${NOTARY[@]}" || true
    exit 1
  fi
  xcrun stapler staple "$APP"
  xcrun stapler validate "$APP"
  spctl --assess --type execute -vv "$APP"
  rm -f "$ZIP"
  ditto -c -k --keepParent "$APP" "$ZIP"
  echo developer-id > dist/signing.txt
else
  sign --options runtime -s -
  codesign --verify --deep --strict "$APP"
  ditto -c -k --keepParent "$APP" "$ZIP"
  echo adhoc > dist/signing.txt
fi
shasum -a 256 "$ZIP"
echo "released $ZIP ($(cat dist/signing.txt))"
