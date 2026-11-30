"""The console end of the link for a NET=1 build running in Ares: the mailbox in RAM (src/link_ares.c),
read and written through Ares's debug server (tools/ares_gdb.py).

Ares answers a debug request only at certain points in its emulation loop, so each exchange() is one
batch: the messages waiting for the console (as far as its incoming ring has room) and the counters
this side owns, then reads of the counters and the next few outgoing messages. Large reads slow the
emulation down, hence the small window.
"""
import collections
import struct
import time

from ares_gdb import AresGDB, Stopped, check_written, read_data, read_request, write_request

# src/link_ares.c
MAILBOX = 0xA0270000
MAGIC = 0x4C4E4B31
SLOTS = 64
MSG = 16
COUNTERS = 20  # magic, out_head, out_tail, in_head, in_tail
OUT_TAIL = 8  # out_tail, then in_head: the two counters this side writes
OUT = 0x20
IN = OUT + SLOTS * MSG
WINDOW = 8  # outgoing slots read per exchange


class AresConsole:
    def __init__(self, port, wait=60.0):
        deadline = time.monotonic() + wait
        while True:
            try:
                self.gdb = AresGDB(port)
                break
            except (ConnectionError, OSError):
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.2)
        self.gdb.resume()
        self.ready = False  # the console has reset the rings (link_init)
        self.out_tail = 0  # outgoing messages taken
        self.in_head = 0  # incoming messages written
        self.in_tail = 0  # as last read
        self.written_counters = (0, 0)
        self.to_console = collections.deque()

    def send(self, message):
        """Queues a 16-byte message for the console; it is written in a later exchange()."""
        self.to_console.append(message)

    def round_trip_ms(self):
        return 1000 * self.gdb.round_trip_seconds / max(self.gdb.round_trips, 1)

    def exchange(self):
        """One round trip with Ares. Returns the console's new outgoing messages."""
        writes = []
        if self.ready:
            # Messages first, in at most two runs (the ring wraps), then the counters that publish them.
            space = SLOTS - ((self.in_head - self.in_tail) & 0xFFFFFFFF)
            batch = [self.to_console.popleft() for _ in range(min(space, len(self.to_console)))]
            i = 0
            while i < len(batch):
                slot = (self.in_head + i) % SLOTS
                run = min(len(batch) - i, SLOTS - slot)
                writes.append((MAILBOX + IN + slot * MSG, b"".join(batch[i:i + run])))
                i += run
            self.in_head = (self.in_head + len(batch)) & 0xFFFFFFFF
            counters = (self.out_tail, self.in_head)
            if counters != self.written_counters:
                writes.append((MAILBOX + OUT_TAIL, struct.pack(">II", *counters)))
                self.written_counters = counters

        first = self.out_tail % SLOTS
        run = min(WINDOW, SLOTS - first)
        reads = [(MAILBOX, COUNTERS), (MAILBOX + OUT + first * MSG, run * MSG)]
        if run < WINDOW:
            reads.append((MAILBOX + OUT, (WINDOW - run) * MSG))
        requests = [write_request(a, d) for a, d in writes] + [read_request(a, n) for a, n in reads]
        self.gdb.send(requests)
        try:
            replies = self.gdb.replies(requests)
        except Stopped:
            if self.ready:
                raise
            # Before the console's first message, this is the halt at power-on that follows attaching
            # before it. There were no writes in this batch.
            self.gdb.resume()
            return []
        for (address, data), reply in zip(writes, replies):
            check_written(reply, address, len(data))
        data = [read_data(r, a, n) for (a, n), r in zip(reads, replies[len(writes):])]

        magic, out_head, _, _, in_tail = struct.unpack(">5I", data[0])
        if magic != MAGIC:
            return []
        self.ready = True
        self.in_tail = in_tail
        # The counters were read before the slots, and the console writes a slot before the head that
        # publishes it, so every slot below out_head is in the window.
        count = (out_head - self.out_tail) & 0xFFFFFFFF
        if count > SLOTS:
            raise RuntimeError(f"console out ring head {out_head} tail {self.out_tail}")
        count = min(count, WINDOW)
        window = b"".join(data[1:])
        self.out_tail = (self.out_tail + count) & 0xFFFFFFFF
        return [window[i * MSG:(i + 1) * MSG] for i in range(count)]

    def close(self):
        self.gdb.close()
