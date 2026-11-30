"""Minimal client for Ares's GDB debug server (GDB remote serial protocol): memory reads and writes.

Start Ares with --setting DebugServer/Enabled=true --setting DebugServer/Port=N.

Ares answers requests at points in its emulation loop, so a lone request can wait over 10 ms while the
game is busy. send() takes several requests at once and replies() returns their answers in order, which
costs about one wait for the lot.
"""
import socket
import time


class Stopped(Exception):
    """Ares halted the emulation with a debugger attached, which it does when the console is reset or
    powered on."""


def read_request(address, length):
    return f"m{address:x},{length:x}"


def write_request(address, data):
    return f"M{address:x},{len(data):x}:{data.hex()}"


def read_data(reply, address, length):
    if len(reply) != 2 * length:
        raise IOError(f"reading {length} bytes at {address:#x}: reply {reply!r}")
    return bytes.fromhex(reply)


def check_written(reply, address, length):
    if reply != "OK":
        raise IOError(f"writing {length} bytes at {address:#x}: {reply}")


def _packet(data):
    payload = data.encode()
    return b"$" + payload + b"#%02x" % (sum(payload) & 0xFF)


class AresGDB:
    def __init__(self, port, host="localhost", timeout=5.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.buf = b""
        self.acks = True
        self.round_trips = 0  # for timing reports
        self.round_trip_seconds = 0.0
        self.stop = None  # a stop reply that came in among the replies
        # Ares disconnects a client whose first message doesn't open the way GDB's does: an ack, then
        # qSupported.
        self.command("qSupported:swbreak+", prefix=b"+")

    def _recv_byte(self):
        if not self.buf:
            data = self.sock.recv(65536)
            if not data:
                raise ConnectionError("Ares closed the debug connection")
            self.buf = data
        b, self.buf = self.buf[:1], self.buf[1:]
        return b

    def _packet_in(self, request):
        while True:  # skip acks ('+') until the reply packet starts
            b = self._recv_byte()
            if b == b"$":
                break
            if b == b"-":
                raise ConnectionError(f"Ares asked to resend {request!r}")
        reply = bytearray()
        while (b := self._recv_byte()) != b"#":
            reply += b
        self._recv_byte(), self._recv_byte()  # checksum; TCP already guarantees integrity
        if self.acks:
            self.sock.sendall(b"+")
        if b"*" in reply:
            raise ValueError(f"run-length encoded reply to {request!r}, not supported")
        return reply.decode()

    def _reply(self, request):
        """The reply to a memory read or write. A stop reply ('S' and a signal number, which no read or
        write reply starts with) is Ares's answer to our earlier 'c', sent when the emulation halts;
        the requests still get their own replies after it."""
        while (reply := self._packet_in(request)).startswith("S"):
            self.stop = reply
        return reply

    def send(self, requests, prefix=b""):
        self.sent_at = time.monotonic()
        self.sock.sendall(prefix + b"".join(_packet(r) for r in requests))

    def replies(self, requests):
        result = [self._reply(r) for r in requests]
        self.last_round_trip = time.monotonic() - self.sent_at
        self.round_trips += 1
        self.round_trip_seconds += self.last_round_trip
        if self.stop:
            stop, self.stop = self.stop, None
            raise Stopped(f"Ares stopped the emulation ({stop}): the console was reset or powered on")
        return result

    def command(self, request, prefix=b""):
        """Sends one packet and returns the reply packet's payload."""
        self.send([request], prefix)
        return self.replies([request])[0]

    def resume(self):
        """Ares halts the emulation when a client connects. 'c' resumes it and gets no reply (none
        until a breakpoint, and we set none); Ares still answers memory reads and writes while running.
        Before the emulated console has powered on, Ares answers 'c' at once with a stop (S10) and
        stays halted, so this repeats 'c' until one goes unanswered."""
        timeout = self.sock.gettimeout()
        try:
            while True:
                self.send(["c"])
                self.sock.settimeout(0.3)
                try:
                    self._packet_in("c")
                except TimeoutError:
                    return
                self.sock.settimeout(timeout)
                time.sleep(0.2)
        finally:
            self.sock.settimeout(timeout)

    def read(self, address, length):
        return read_data(self.command(read_request(address, length)), address, length)

    def write(self, address, data):
        check_written(self.command(write_request(address, data)), address, len(data))

    def close(self):
        self.sock.close()
