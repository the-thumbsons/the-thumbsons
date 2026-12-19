#!/bin/bash
# Makes the release disk image from the app make_app.sh built (dist/The Thumbsons.app): the app and a link to
# Applications, then its SHA-256 next to it.
#
#   dist/The-Thumbsons-VERSION.dmg          the disk image
#   dist/The-Thumbsons-VERSION.dmg.sha256   its checksum, as `shasum -a 256` writes it
#
# With SIGN_IDENTITY (the same "Developer ID Application" identity make_app.sh signed with) and NOTARY_PROFILE (a
# profile saved by `xcrun notarytool store-credentials`), the image is signed, notarized by Apple and stapled.
# Without them it's left unsigned, and the app inside stays signed ad hoc.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="$ROOT/dist"
APP="$OUT/The Thumbsons.app"
[ -d "$APP" ] || { echo "error: $APP isn't there: run host/package/make_app.sh first" >&2; exit 1; }
codesign --verify --deep --strict "$APP"
VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist")"
NAME="The-Thumbsons-$VERSION.dmg"
DMG="$OUT/$NAME"

STAGE="$(mktemp -d "${TMPDIR:-/tmp}/thumbsons-dmg.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT
ditto "$APP" "$STAGE/The Thumbsons.app"
ln -s /Applications "$STAGE/Applications"
rm -f "$DMG" "$DMG.sha256"
hdiutil create -quiet -volname "The Thumbsons" -srcfolder "$STAGE" -fs HFS+ -format UDZO -imagekey zlib-level=9 \
    "$DMG"

if [ -n "${NOTARY_PROFILE:-}" ]; then
    [ -n "${SIGN_IDENTITY:-}" ] && [ "$SIGN_IDENTITY" != "-" ] ||
        { echo "error: notarizing needs SIGN_IDENTITY, the Developer ID the app was signed with" >&2; exit 1; }
    codesign --force --sign "$SIGN_IDENTITY" --timestamp "$DMG"
    xcrun notarytool submit "$DMG" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$DMG"
    spctl --assess --type open --context context:primary-signature -vv "$DMG"
fi

hdiutil verify -quiet "$DMG"
(cd "$OUT" && shasum -a 256 "$NAME" > "$NAME.sha256")
echo "made $DMG ($(du -h "$DMG" | cut -f1))"
cat "$DMG.sha256"
