#!/usr/bin/env bash
# Plays a lockstep game between two NET=1 builds (VIEW=1 and VIEW=2) in two Ares instances, each with
# its own tools/netplay.py, the two talking UDP over localhost, as two computers would over the
# internet. The two windows stack on the second display. Logs go to OUTDIR/player1 and OUTDIR/player2
# (ares.log, netplay.log; compare the ares.logs with tools/compare_sums.py). STOP_AT_TICK and
# SHOT_AT_TICKS apply to both instances (see tools/run_ares.sh).
# usage: tools/net_test.sh ROM1 ROM2 SECONDS OUTDIR [netplay.py option...]
# for example --sim-latency-ms 20 --sim-jitter-ms 10 --sim-loss 0.05 (applied by both sides).
set -euo pipefail

rom1=$1
rom2=$2
seconds=$3
out=$4
shift 4
tools="$(cd "$(dirname "$0")" && pwd)"
port1=9301
port2=9302
udp1=46401
udp2=46402

mkdir -p "$out"
debug="--setting DebugServer/Enabled=true --setting DebugServer/Port"
ARES_SETTINGS="$debug=$port1" ARES_WINDOW_SLOT=0 "$tools/run_ares.sh" "$rom1" "$seconds" "$out/player1" &
run1=$!
ARES_SETTINGS="$debug=$port2" ARES_WINDOW_SLOT=1 "$tools/run_ares.sh" "$rom2" "$seconds" "$out/player2" &
run2=$!
trap 'kill $run1 $run2 2>/dev/null || true' EXIT

# A debugger attached before the emulated console powers on halts it again at power-on, so netplay.py
# connects once the consoles are waiting for each other.
for p in player1 player2; do
    for _ in $(seq 300); do
        grep -q '^net: player' "$out/$p/ares.log" 2>/dev/null && break
        sleep 0.2
    done
done
python3 "$tools/netplay.py" --ares-port $port1 --port $udp1 --peer 127.0.0.1:$udp2 --no-stun "$@" \
    > "$out/player1/netplay.log" 2>&1 &
net1=$!
python3 "$tools/netplay.py" --ares-port $port2 --port $udp2 --peer 127.0.0.1:$udp1 --no-stun "$@" \
    > "$out/player2/netplay.log" 2>&1 &
net2=$!
trap 'kill $run1 $run2 $net1 $net2 2>/dev/null || true' EXIT

# Until both runs end. A netplay.py that fails while its Ares still runs (for example the console was
# reset) leaves the consoles waiting for each other until the timeout, so stop there. One whose Ares
# reached STOP_AT_TICK and closed exits with an error too, which is expected.
running=" 1 2 "
while kill -0 $run1 2>/dev/null || kill -0 $run2 2>/dev/null; do
    for i in 1 2; do
        net=net$i run=run$i
        if [[ $running == *" $i "* ]] && ! kill -0 ${!net} 2>/dev/null; then
            running=${running/ $i / }
            if ! wait ${!net} && kill -0 ${!run} 2>/dev/null; then
                for p in player1 player2; do
                    echo "net_test.sh: $p netplay: $(tail -1 "$out/$p/netplay.log")" >&2
                done
                exit 1
            fi
        fi
    done
    sleep 0.5
done
