#!/usr/bin/env bash
# Plays a lockstep game as two players would: a NET=1 ROM in two Ares instances stacked on the second
# display, and an sm64-online for each (player 1 hosts, player 2 joins). The apps swap codes as the
# players would: this script reads each app's code from its output and types it into the other app.
# With ROOM_SERVER=URL they meet in a room there instead (the host accepting the first guest), for
# example a local one from `npx wrangler dev` in netplay/worker. Everything else runs on this computer. Logs go to OUTDIR/player1 and OUTDIR/player2 (ares.log, app.log);
# compare the ares.logs with tools/compare_sums.py. STOP_AT_TICK and SHOT_AT_TICKS apply to both
# instances (see tools/run_ares.sh), and ARES_SETTINGS adds settings to both (for example
# "--setting Audio/Blocking=true" for real-time speed, which timings and the input delays need: unthrottled,
# the consoles go as fast as the network lets them and spend their time waiting; Video/Blocking keeps
# to the display's refresh, twice real time at 120 Hz). Build the apps first: cargo build --release in netplay/.
# usage: tools/online_test.sh ROM SECONDS OUTDIR [sm64-online option...]
# for example --sim-latency-ms 20 --sim-jitter-ms 10 --sim-loss 0.05 (applied by both sides).
set -euo pipefail

rom=$1
seconds=$2
out=$3
shift 3
tools="$(cd "$(dirname "$0")" && pwd)"
bin="$tools/../netplay/target/release"

mkdir -p "$out/player1" "$out/player2"
debug="--setting DebugServer/Enabled=true --setting Input/Defocus=Allow --setting DebugServer/Port"
ARES_SETTINGS="$debug=9301 ${ARES_SETTINGS:-}" ARES_WINDOW_SLOT=0 "$tools/run_ares.sh" "$rom" "$seconds" "$out/player1" &
run1=$!
ARES_SETTINGS="$debug=9302 ${ARES_SETTINGS:-}" ARES_WINDOW_SLOT=1 "$tools/run_ares.sh" "$rom" "$seconds" "$out/player2" &
run2=$!
trap 'kill $run1 $run2 2>/dev/null || true' EXIT

# Waits for a line "PREFIX CODE" in each named player's app.log and prints the codes.
codes() {
    local prefix=$1 found code missing p
    shift
    for _ in $(seq 600); do
        found=()
        missing=0
        for p in "$@"; do
            code=$(sed -n "s/^$prefix \([0-9A-Z-]*\).*/\1/p" "$out/$p/app.log" | tail -1)
            [[ -z $code ]] && missing=1
            found+=("$code")
        done
        (( missing == 0 )) && { echo "${found[@]}"; return; }
        for i in 1 2; do
            app=app$i
            [[ -n ${!app:-} ]] && ! kill -0 ${!app} 2>/dev/null && { echo "online_test.sh: player$i: $(tail -1 "$out/player$i/app.log")" >&2; exit 1; }
        done
        sleep 0.1
    done
    echo "online_test.sh: no codes" >&2
    exit 1
}

host=(--name Host --ares-port 9301 --port 46401)
guest=(--name Guest --ares-port 9302 --port 46402)
app1= app2=
if [[ -n ${ROOM_SERVER:-} ]]; then
    "$bin/sm64-online" host --server "$ROOM_SERVER" --yes "${host[@]}" "$@" > "$out/player1/app.log" 2>&1 &
    app1=$!
    trap 'kill $run1 $run2 $app1 2>/dev/null || true' EXIT
    room=$(codes "Room code:" player1)
    "$bin/sm64-online" join "$room" --server "$ROOM_SERVER" "${guest[@]}" "$@" > "$out/player2/app.log" 2>&1 &
    app2=$!
    trap 'kill $run1 $run2 $app1 $app2 2>/dev/null || true' EXIT
else
    # Each app reads the other's code from a pipe, held open here so it doesn't see the pipe end.
    rm -f "$out/player1/in" "$out/player2/in"
    mkfifo "$out/player1/in" "$out/player2/in"
    "$bin/sm64-online" host "${host[@]}" "$@" < "$out/player1/in" > "$out/player1/app.log" 2>&1 &
    app1=$!
    "$bin/sm64-online" join "${guest[@]}" "$@" < "$out/player2/in" > "$out/player2/app.log" 2>&1 &
    app2=$!
    trap 'kill $run1 $run2 $app1 $app2 2>/dev/null || true' EXIT
    exec 3> "$out/player1/in" 4> "$out/player2/in"
    both=$(codes "Your code:" player1 player2)
    read -r code1 code2 <<< "$both"
    echo "$code2" >&3
    echo "$code1" >&4
fi

# Until both runs end. An app that fails while its Ares still runs leaves the consoles waiting for
# each other, so stop there. One whose Ares reached STOP_AT_TICK and closed exits with an error too.
running=" 1 2 "
while kill -0 $run1 2>/dev/null || kill -0 $run2 2>/dev/null; do
    for i in 1 2; do
        app=app$i run=run$i
        if [[ $running == *" $i "* ]] && ! kill -0 ${!app} 2>/dev/null; then
            running=${running/ $i / }
            if ! wait ${!app} && kill -0 ${!run} 2>/dev/null; then
                for p in player1 player2; do
                    echo "online_test.sh: $p: $(tail -1 "$out/$p/app.log")" >&2
                done
                exit 1
            fi
        fi
    done
    sleep 0.5
done
