#!/usr/bin/env python3
"""Online play for NET=1 builds: links this computer's console to the other player's computer directly
over UDP, with no server in between. Python 3 standard library only, so it runs as is on macOS, Linux
(Steam Deck) and Windows.

1. Start the ROM (player 1 or player 2 build) in Ares with its debug server on: Settings, Debug, or
   --setting DebugServer/Enabled=true --setting DebugServer/Port=9123. The console waits at power-on.
2. Run this; it prints a connection code. Send it to the other player and paste theirs.
3. Both programs send to each other's addresses at once, which opens a path through most home routers
   (UDP hole punching). Then they ping each other and player 1's side picks the input delay: the
   fewest passes that cover the one-way ping and both console links. Both consoles start together.

During play, each packet carries every message the other side hasn't acknowledged yet, so a lost
packet is made up by the next one instead of a resend after a timeout. If the other computer goes quiet
(Wi-Fi or internet dropping out), both games freeze where they are and this keeps trying for up to 5
minutes; the games carry on when it gets through again. Both Ares and both netplay.py have to stay open.

If the routers won't let the packets through, use Tailscale (or forward the UDP port on one router)
and pass the other computer's address as the code: --peer 100.101.102.103:46464.

usage: tools/netplay.py [--ares-port N] [--port N] [--peer CODE] [--delay N] [--no-stun]
                        [--sim-latency-ms N] [--sim-jitter-ms N] [--sim-loss P]
"""
import argparse
import collections
import heapq
import itertools
import math
import os
import random
import select
import socket
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ares_gdb import Stopped  # noqa: E402
from ares_link import MSG, AresConsole  # noqa: E402

MAGIC = b"S64N"
VERSION = 1
HELLO, PING, PONG, DATA, BYE = 1, 2, 3, 4, 5
HEADER = struct.Struct(">4sBB")
HELLO_BODY = struct.Struct(">BBH")  # player, heard you, console link allowance in ms
DATA_BODY = struct.Struct(">IIB")  # next sequence number expected, first sequence number, count

NET_HELLO, NET_START = 1, 4  # src/link.h
MAX_DELAY = 8  # NET_MAX_INPUT_DELAY, src/net.h
PASS_SECONDS = 2 * 1001 / 60000  # a game-loop pass: two NTSC video frames
MARGIN_SECONDS = 0.003
MAX_PER_PACKET = 64  # 1 KiB of messages, well under a typical path MTU
RESEND_SECONDS = 0.010
KEEPALIVE_SECONDS = 0.25
PING_SECONDS = 1.0
TIMEOUT_SECONDS = 5.0  # quiet this long: the connection is lost, but keep trying
RECONNECT_SECONDS = 300.0  # quiet this long: give up
PUNCH_SECONDS = 60.0
STUN_SERVERS = [("stun.l.google.com", 19302), ("stun.cloudflare.com", 3478)]


def log(text):
    print(text, flush=True)


# --- Finding this computer's addresses -------------------------------------------------------------

def stun_public_address(sock, timeout=1.0):
    """This socket's address as the internet sees it (RFC 5389 binding request), or None."""
    for host, port in STUN_SERVERS:
        try:
            server = socket.getaddrinfo(host, port, socket.AF_INET, socket.SOCK_DGRAM)[0][4]
        except OSError:
            continue
        transaction = os.urandom(12)
        request = struct.pack(">HHI", 0x0001, 0, 0x2112A442) + transaction
        for _ in range(2):
            sock.sendto(request, server)
            deadline = time.monotonic() + timeout
            while (left := deadline - time.monotonic()) > 0:
                if not select.select([sock], [], [], left)[0]:
                    break
                try:
                    data, source = sock.recvfrom(2048)
                except ConnectionResetError:
                    continue
                if source != server or len(data) < 20 or data[8:20] != transaction:
                    continue
                i = 20
                while i + 4 <= len(data):
                    kind, length = struct.unpack_from(">HH", data, i)
                    value = data[i + 4:i + 4 + length]
                    if kind == 0x0020 and len(value) >= 8 and value[1] == 1:  # XOR-MAPPED-ADDRESS, IPv4
                        mapped_port = struct.unpack_from(">H", value, 2)[0] ^ 0x2112
                        ip = bytes(b ^ m for b, m in zip(value[4:8], b"\x21\x12\xa4\x42"))
                        return socket.inet_ntoa(ip), mapped_port
                    i += 4 + length + (-length % 4)
    return None


def lan_address():
    """The address of the interface that would reach the internet (connecting UDP sends nothing)."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(("8.8.8.8", 80))
        return probe.getsockname()[0]
    except OSError:
        return None
    finally:
        probe.close()


def parse_code(code):
    addresses = []
    for part in code.replace(",", " ").split():
        host, _, port = part.rpartition(":")
        try:
            addresses.append(socket.getaddrinfo(host, int(port), socket.AF_INET, socket.SOCK_DGRAM)[0][4])
        except (OSError, ValueError):
            sys.exit(f"can't read {part!r} in the code: expected address:port")
    if not addresses:
        sys.exit("the code is empty")
    return addresses


# --- UDP, with optional simulated latency and loss for tests -----------------------------------------

class Network:
    def __init__(self, sock, latency_ms, jitter_ms, loss, seed):
        self.sock = sock
        self.latency = latency_ms / 1000
        self.jitter = jitter_ms / 1000
        self.loss = loss
        self.rng = random.Random(seed)
        self.delayed = []  # heap of (send time, tiebreak, data, address)
        self.counter = itertools.count()

    def sendto(self, data, address):
        if self.loss and self.rng.random() < self.loss:
            return
        if not self.latency and not self.jitter:
            self._send(data, address)
            return
        due = time.monotonic() + self.latency + self.rng.uniform(0, self.jitter)
        heapq.heappush(self.delayed, (due, next(self.counter), data, address))

    def _send(self, data, address):
        try:
            self.sock.sendto(data, address)
        except OSError:
            pass  # unreachable for now; the next packet tries again

    def flush(self):
        now = time.monotonic()
        while self.delayed and self.delayed[0][0] <= now:
            _, _, data, address = heapq.heappop(self.delayed)
            self._send(data, address)

    def receive(self, timeout):
        """(data, address) pairs that arrive within timeout seconds; returns at the first arrivals."""
        if self.delayed:
            timeout = max(0.0, min(timeout, self.delayed[0][0] - time.monotonic()))
        packets = []
        if select.select([self.sock], [], [], timeout)[0]:
            while True:
                try:
                    packets.append(self.sock.recvfrom(2048))
                except BlockingIOError:
                    break
                except ConnectionResetError:  # Windows reports an earlier send's ICMP error here
                    continue
        self.flush()
        return packets


# --- The reliable, ordered stream of 16-byte console messages ----------------------------------------

class Stream:
    def __init__(self):
        self.next_seq = 0
        self.unacked = collections.deque()  # (sequence number, message)
        self.expected = 0  # next sequence number from the other side

    def push(self, message):
        self.unacked.append((self.next_seq, message))
        self.next_seq += 1

    def packet(self):
        first = self.unacked[0][0] if self.unacked else self.next_seq
        messages = [m for _, m in itertools.islice(self.unacked, MAX_PER_PACKET)]
        return HEADER.pack(MAGIC, VERSION, DATA) + DATA_BODY.pack(self.expected, first, len(messages)) + \
            b"".join(messages)

    def receive(self, body):
        """Returns the messages that are new, in order."""
        ack, first, count = DATA_BODY.unpack_from(body)
        while self.unacked and self.unacked[0][0] < ack:
            self.unacked.popleft()
        new = []
        for i in range(count):
            if first + i == self.expected:
                start = DATA_BODY.size + i * MSG
                new.append(body[start:start + MSG])
                self.expected += 1
        return new


def choose_delay(rtts, local_link_ms, peer_link_ms):
    one_way = max(rtts) / 2 + (local_link_ms + peer_link_ms) / 1000 + MARGIN_SECONDS
    return max(1, min(MAX_DELAY, math.ceil(one_way / PASS_SECONDS))), one_way


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--ares-port", type=int, default=9123, help="Ares's debug server port")
    parser.add_argument("--port", type=int, default=46464, help="this computer's UDP port")
    parser.add_argument("--peer", help="the other player's code (or address:port); asked for if missing")
    parser.add_argument("--delay", type=int, help="input delay in passes (player 1 decides; default: from ping)")
    parser.add_argument("--no-stun", action="store_true", help="don't look up the public address")
    parser.add_argument("--sim-latency-ms", type=float, default=0.0, help="test: delay every packet sent")
    parser.add_argument("--sim-jitter-ms", type=float, default=0.0, help="test: extra random delay, 0 to N")
    parser.add_argument("--sim-loss", type=float, default=0.0, help="test: drop this fraction of packets")
    parser.add_argument("--seed", type=int, default=1, help="test: seed for the simulated network")
    args = parser.parse_args()
    if sys.platform == "win32":
        # Windows ends timed waits such as select()'s on its timer tick, 15.6 ms apart by default,
        # which would turn the main loop's 1 ms wait into up to 15.6 ms. Ask for a 1 ms tick.
        import ctypes
        ctypes.WinDLL("winmm").timeBeginPeriod(1)

    # The console: its first message is its hello, which says which player it is.
    log(f"Connecting to Ares's debug server on port {args.ares_port} (start the ROM with it on)...")
    console = AresConsole(args.ares_port)
    stream = Stream()
    player = None
    while player is None:
        for message in console.exchange():
            stream.push(message)
            if message[0] == NET_HELLO:
                player = message[1]
    # Allowance for a message's trip between the console and this program: it waits for the next
    # exchange, then takes about half of one. The median, as the first exchanges are slow.
    times = []
    for _ in range(20):
        for message in console.exchange():
            stream.push(message)
        times.append(console.gdb.last_round_trip)
    link_ms = round(1.5 * 1000 * sorted(times)[len(times) // 2])
    log(f"Console ready: player {player + 1} (link to the console about {link_ms} ms).")

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", args.port))
    sock.setblocking(False)
    own = []
    if not args.no_stun:
        public = stun_public_address(sock)
        if public:
            own.append(f"{public[0]}:{public[1]}")
        else:
            log("Couldn't look up the public address (offline?); the code has only the local one.")
    lan = lan_address()
    if lan:
        own.append(f"{lan}:{args.port}")
    log(f"Your code: {' '.join(own) or '(none)'}")
    candidates = parse_code(args.peer if args.peer else input("The other player's code: "))

    network = Network(sock, args.sim_latency_ms, args.sim_jitter_ms, args.sim_loss, args.seed + player)
    peer = None  # the other computer's address once it has answered
    peer_heard_us = False
    peer_link_ms = 0
    rtts = []
    delay = None
    last_received = last_sent = next_hello = next_ping = time.monotonic()
    next_status = last_received + 5
    announced = False
    lost = False
    log("Connecting to the other player...")

    def send(packet):
        nonlocal last_sent
        network.sendto(packet, peer)
        last_sent = time.monotonic()

    def bye(reason, code):
        if peer:
            for _ in range(3):
                network._send(HEADER.pack(MAGIC, VERSION, BYE), peer)
        log(reason)
        sys.exit(code)

    while True:
        now = time.monotonic()
        connected = peer is not None and peer_heard_us

        # Hole punching: hello to every address in the code until the other side answers.
        if not connected and now >= next_hello:
            if now - last_received > PUNCH_SECONDS:
                sys.exit("Couldn't reach the other player. Check the code, or use Tailscale or a forwarded "
                         "port (see the top of tools/netplay.py).")
            hello = HEADER.pack(MAGIC, VERSION, HELLO) + HELLO_BODY.pack(player, peer is not None, link_ms)
            for address in [peer] if peer else candidates:
                network.sendto(hello, address)
            next_hello = now + 0.1

        # The console, once the consoles may start. Its new messages (inputs) go out at once.
        if connected:
            try:
                fresh = console.exchange()
            except Stopped as e:
                bye(f"{e}. The game can't go on across a reset; restart both.", 1)
            except (ConnectionError, OSError) as e:
                bye(f"Lost Ares ({e}).", 1)
            for message in fresh:
                stream.push(message)
            since = time.monotonic() - last_sent
            resend = KEEPALIVE_SECONDS if lost else RESEND_SECONDS
            if fresh or (stream.unacked and since >= resend) or since >= KEEPALIVE_SECONDS:
                send(stream.packet())

        # Player 1's side picks the input delay once it has enough ping samples.
        if connected and player == 0 and delay is None:
            if len(rtts) >= 25:
                delay, one_way = choose_delay(rtts, link_ms, peer_link_ms)
                if args.delay:
                    delay = args.delay
                start = bytes([NET_START]) + bytes(11) + struct.pack(">I", delay)
                console.send(start)
                stream.push(start)
                send(stream.packet())
                log(f"Ping {1000 * min(rtts):.0f}-{1000 * max(rtts):.0f} ms; input delay {delay} "
                    f"({1000 * delay * PASS_SECONDS:.0f} ms, enough for {1000 * one_way:.0f} ms one way).")
        if connected and now >= next_ping:
            send(HEADER.pack(MAGIC, VERSION, PING) + struct.pack(">d", now))
            next_ping = now + (0.02 if delay is None else PING_SECONDS)

        for data, address in network.receive(0.001 if connected else 0.05):
            if len(data) < HEADER.size:
                continue
            magic, version, kind = HEADER.unpack_from(data)
            if magic != MAGIC:
                continue
            if version != VERSION:
                sys.exit(f"The other player's netplay.py is version {version}, this one {VERSION}.")
            if peer is None:
                peer = address  # the first address that answered, of those in the code
            if address != peer:
                continue
            if lost:
                lost = False
                log(f"The other player is back after {time.monotonic() - last_received:.0f} s; the games go on.")
            last_received = time.monotonic()
            body = data[HEADER.size:]
            if kind == HELLO:
                other, heard, peer_link_ms = HELLO_BODY.unpack_from(body)
                if other == player:
                    sys.exit(f"Both consoles are player {player + 1}: one side needs the other player's ROM.")
                peer_heard_us = peer_heard_us or heard
                if not heard or connected:  # let it know we heard it
                    network.sendto(HEADER.pack(MAGIC, VERSION, HELLO) + HELLO_BODY.pack(player, 1, link_ms), peer)
            elif kind == PING:
                network.sendto(HEADER.pack(MAGIC, VERSION, PONG) + body[:8], peer)
                peer_heard_us = True
            elif kind == PONG:
                rtts.append(time.monotonic() - struct.unpack_from(">d", body)[0])
                rtts = rtts[-30:]
            elif kind == DATA:
                peer_heard_us = True
                for message in stream.receive(body):
                    if message[0] == NET_START and delay is None:
                        delay = struct.unpack_from(">I", message, 12)[0]
                        log(f"Input delay {delay} ({1000 * delay * PASS_SECONDS:.0f} ms), from player 1.")
                    console.send(message)
            elif kind == BYE:
                bye("The other player left.", 0)
            if not announced and peer is not None and peer_heard_us:
                announced = True
                log(f"Connected to {peer[0]}:{peer[1]} (player {2 - player}).")

        quiet = time.monotonic() - last_received
        if connected and quiet > RECONNECT_SECONDS:
            bye(f"Gave up on the other player after {RECONNECT_SECONDS / 60:.0f} minutes.", 1)
        if connected and quiet > TIMEOUT_SECONDS and not lost:
            lost = True
            log(f"Lost the connection to the other player. Both games are frozen; trying for up to "
                f"{RECONNECT_SECONDS / 60:.0f} minutes...")
        if connected and not lost and now >= next_status and rtts and delay is not None:
            recent = rtts[-5:]
            needed = max(recent) / 2 + (link_ms + peer_link_ms) / 1000 + MARGIN_SECONDS
            warning = "" if needed <= delay * PASS_SECONDS else " (more than the input delay covers: stutter)"
            log(f"ping {1000 * min(recent):.0f}-{1000 * max(recent):.0f} ms, console link "
                f"{console.round_trip_ms():.0f} ms, waiting to send {len(stream.unacked)}{warning}")
            next_status = now + 5


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
