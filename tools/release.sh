#!/usr/bin/env bash
# Publishes a release on GitHub: builds the release patch (which needs the game ROMs, so it can't be
# built on GitHub), checks it turns Super Mario 64 (USA) into the cartridge ROM, tags HEAD as VERSION
# and pushes the tag, then creates the release with the patch. The tag has GitHub Actions build the
# app for each platform and add it to the same release (.github/workflows/build.yml).
# usage: tools/release.sh VERSION    (like v0.1.0)
set -euo pipefail

version=${1:-}
[[ $version =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "usage: tools/release.sh VERSION (like v0.1.0)" >&2; exit 2; }
cd "$(dirname "$0")/.."
[[ -z $(git status --porcelain) ]] || { echo "release.sh: commit your changes first" >&2; exit 1; }
# The app's updater compares its version with the tag (netplay/app/src/update.rs).
app_version=$(cd netplay && cargo metadata --no-deps --format-version 1 | jq -r '.packages[] | select(.name == "sm64-online") | .version')
[[ "v$app_version" == "$version" ]] || { echo "release.sh: $version isn't the app's version, v$app_version (netplay/Cargo.toml)" >&2; exit 1; }

docker run --rm -v "$PWD":/src libdragon-sdk:latest make NET=1 LINK=sc64 patch
patch=build/net-sc64/sm64-online.bps
check=$(mktemp)
trap 'rm -f "$check"' EXIT
python3 tools/bps.py apply vanilla.z64 "$patch" "$check"
cmp -s "$check" build/net-sc64/sm64-splitscreen-online.z64 || { echo "release.sh: the patch doesn't make the ROM" >&2; exit 1; }

git tag -a "$version" -m "$version"
git push origin "$version"

notes=$(cat <<'EOF'
**To play** you need a console with a SummerCart64, the app for your computer, and your own Super Mario 64 (USA) ROM in `.z64` format (SHA-1 `9bef1128717f958171a4afac3ed78ee2bb4e86ce`).

1. Apply `sm64-online.bps` to the ROM with any BPS patcher, such as [ROM Patcher JS](https://www.marcrobledo.com/RomPatcher.js/) or Floating IPS, and put the result on the SummerCart64's SD card.
2. Download the app: `sm64-online-macos-arm64.zip` (Apple Silicon Macs: unzip it and open SM64 Splitscreen Online; the first time, right-click it and choose Open), `sm64-online-windows-x64.zip`, or `sm64-online-linux-x64.tar.gz` (also the Steam Deck).
3. Start the game from the SD card with the cartridge's USB plugged into the computer, open the app, and host or join.

The app offers new releases itself. If a release changes the ROM too, the app says so when it meets the console: patch your ROM again with that release's `sm64-online.bps`.
EOF
)
if gh release view "$version" > /dev/null 2>&1; then
    gh release upload "$version" "$patch" --clobber
else
    gh release create "$version" "$patch" --title "$version" --notes "$notes" --generate-notes
fi
gh release view "$version" --json url --jq .url
