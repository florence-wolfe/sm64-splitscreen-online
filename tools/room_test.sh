#!/usr/bin/env bash
# Plays a lockstep game through a room, as two players would: a rendezvous node, two NET=1 builds
# (VIEW=1 and VIEW=2) in two Ares instances stacked on the second display, the host's sm64-online
# (accepting the first guest) and the guest's, which joins with the host's room code. Everything talks
# over localhost. Logs go to OUTDIR/node.log, OUTDIR/player1 and OUTDIR/player2 (ares.log, app.log);
# compare the ares.logs with tools/compare_sums.py. STOP_AT_TICK and SHOT_AT_TICKS apply to both
# instances (see tools/run_ares.sh). Build the apps first: cargo build --release in netplay/.
# usage: tools/room_test.sh ROM1 ROM2 SECONDS OUTDIR [sm64-online option...]
# for example --sim-latency-ms 20 --sim-jitter-ms 10 --sim-loss 0.05 (applied by both sides).
set -euo pipefail

rom1=$1
rom2=$2
seconds=$3
out=$4
shift 4
tools="$(cd "$(dirname "$0")" && pwd)"
bin="$tools/../netplay/target/release"
node_port=46499

mkdir -p "$out/player1" "$out/player2"
"$bin/sm64-online-node" --port $node_port > "$out/node.log" 2>&1 &
node=$!
debug="--setting DebugServer/Enabled=true --setting Input/Defocus=Allow --setting DebugServer/Port"
ARES_SETTINGS="$debug=9301" ARES_WINDOW_SLOT=0 "$tools/run_ares.sh" "$rom1" "$seconds" "$out/player1" &
run1=$!
ARES_SETTINGS="$debug=9302" ARES_WINDOW_SLOT=1 "$tools/run_ares.sh" "$rom2" "$seconds" "$out/player2" &
run2=$!
trap 'kill $node $run1 $run2 2>/dev/null || true' EXIT

# The apps start alongside Ares, as they will when they launch it.
common=(--node 127.0.0.1:$node_port "$@")
"$bin/sm64-online" host --yes --name Host --ares-port 9301 --port 46401 "${common[@]}" > "$out/player1/app.log" 2>&1 &
app1=$!
trap 'kill $node $run1 $run2 $app1 2>/dev/null || true' EXIT
code=
for _ in $(seq 600); do
    code=$(sed -n 's/^Room code: \([0-9A-Z-]*\).*/\1/p' "$out/player1/app.log")
    [[ -n $code ]] && break
    kill -0 $app1 2>/dev/null || { echo "room_test.sh: host: $(tail -1 "$out/player1/app.log")" >&2; exit 1; }
    sleep 0.1
done
[[ -n $code ]] || { echo "room_test.sh: no room code" >&2; exit 1; }
"$bin/sm64-online" join "$code" --name Guest --ares-port 9302 --port 46402 "${common[@]}" > "$out/player2/app.log" 2>&1 &
app2=$!
trap 'kill $node $run1 $run2 $app1 $app2 2>/dev/null || true' EXIT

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
                    echo "room_test.sh: $p: $(tail -1 "$out/$p/app.log")" >&2
                done
                exit 1
            fi
        fi
    done
    sleep 0.5
done
