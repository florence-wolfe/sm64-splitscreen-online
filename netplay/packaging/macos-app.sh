#!/usr/bin/env bash
# Builds "SM64 Splitscreen Online.app" in netplay/dist from the release build (cargo build --release -p sm64-online
# first): opened from the Finder, an app bundle runs on its own, where the bare program opens in a
# Terminal window. Signed ad hoc. The command line is still there, inside the bundle:
# "SM64 Splitscreen Online.app/Contents/MacOS/sm64-online" host ...
set -euo pipefail
cd "$(dirname "$0")/.."

version=$(cargo metadata --no-deps --format-version 1 | jq -r '.packages[] | select(.name == "sm64-online") | .version')
app="dist/SM64 Splitscreen Online.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp target/release/sm64-online "$app/Contents/MacOS/sm64-online"
cp packaging/SM64Online.icns "$app/Contents/Resources/SM64Online.icns"
sed "s/__VERSION__/$version/g" packaging/Info.plist > "$app/Contents/Info.plist"
codesign --force --sign - "$app"
codesign --verify --strict "$app"
echo "Built $app (v$version)"
