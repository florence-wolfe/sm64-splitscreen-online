#!/usr/bin/env bash
# Runs a ROM in Ares for up to SECONDS with IS-Viewer output on, saving the log and screenshots of the
# Ares window (only that window) at the given seconds. With STOP_AT_TICK=N it stops as soon as the log
# has the state checksum for tick N, so runs end at the same game point however fast Ares goes.
# usage: tools/run_ares.sh ROM SECONDS OUTDIR [SCREENSHOT_SECOND...]
# ARES_SETTINGS="--setting Name=value ..." adds Ares settings (for example its debug server).
# ARES_WINDOW_SLOT=N puts the window N window heights down, for running two instances side by side.
set -euo pipefail

rom="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
seconds=$2
out=$3
shift 3
tools="$(cd "$(dirname "$0")" && pwd)"
ares=${ARES:-/Applications/ares.app/Contents/MacOS/ares}

mkdir -p "$out"
# Ares saves --setting values into its settings file on exit, so runs use a copy of the user's.
settings=$(mktemp -d)/settings.bml
cp "$HOME/Library/Application Support/ares/settings.bml" "$settings"
# Test runs are deterministic, so Ares runs unthrottled: no waiting on video or audio (muted), and SD
# rendering. Timings in the log come from the emulated CPU's counter and stay valid. Waiting on video
# presentation is what makes a covered Ares window crawl at a few frames a second.
"$ares" --settings-file "$settings" --system "Nintendo 64" --no-file-prompt \
    --setting General/HomebrewMode=true \
    --setting Video/Blocking=false --setting Video/Quality=SD \
    --setting Audio/Blocking=false --setting Audio/Mute=true \
    ${ARES_SETTINGS:-} "$rom" > "$out/ares.log" 2>&1 &
pid=$!
trap 'kill $pid 2>/dev/null || true' EXIT

# Put the window on the second display, in front, once it exists (see tools/ares_place_window.js).
for _ in $(seq 50); do
    [[ -n $(osascript -l JavaScript "$tools/ares_window_id.js" "$pid") ]] && break
    sleep 0.2
done
osascript -l JavaScript "$tools/ares_place_window.js" "$pid" "${ARES_WINDOW_SLOT:-0}" >/dev/null 2>&1 ||
    echo "run_ares.sh: couldn't move the Ares window (Accessibility permission?)" >&2

start=$SECONDS
# Done when Ares has exited (for example its window was closed) or the log reached STOP_AT_TICK.
done_yet() {
    ! kill -0 "$pid" 2>/dev/null && return 0
    [[ -n ${STOP_AT_TICK:-} ]] && grep -q "^sum $STOP_AT_TICK " "$out/ares.log"
}
shoot() {
    local wid
    wid=$(osascript -l JavaScript "$tools/ares_window_id.js" "$pid")
    if [[ -n $wid ]]; then
        screencapture -x -o -l "$wid" "$out/$1.png"
    fi
}
for t in "$@"; do
    while (( SECONDS - start < t )) && ! done_yet; do sleep 0.2; done
    done_yet && break
    shoot "shot-$t"
done
# SHOT_AT_TICKS="N M ..." also screenshots when the log reaches those logic ticks.
for tick in ${SHOT_AT_TICKS:-}; do
    while (( SECONDS - start < seconds )) && ! grep -q "^sum $tick " "$out/ares.log"; do
        kill -0 "$pid" 2>/dev/null || break 2
        sleep 0.1
    done
    shoot "tick-$tick"
done
# SHOT_ON=REGEX also screenshots SHOT_DELAY seconds (default 0.3) after each new log line matching it,
# for moments that aren't at a fixed tick, like a message over a stopped game.
shots_on=0
while (( SECONDS - start < seconds )) && ! done_yet; do
    if [[ -n ${SHOT_ON:-} ]]; then
        seen=$(grep -cE "$SHOT_ON" "$out/ares.log" || true)
        if (( seen > shots_on )); then
            shots_on=$seen
            sleep "${SHOT_DELAY:-0.3}"
            shoot "on-$(printf %03d "$seen")"
        fi
    fi
    sleep 0.1
done
