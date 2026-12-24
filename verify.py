"""Test the C++ scheduler in isolation, optionally with the Fuchen desktop client."""

import argparse
import struct
import subprocess
import sys
import threading
import zlib
from contextlib import contextmanager
from pathlib import Path

EVENT = struct.Struct("<IBBhh")
DOWN, UP, POINTER = 1, 2, 3
V3 = "PONG FUCHEN 3"


class Wire:
    port = "simulator"

    def __init__(self, proc):
        self.proc = proc
        self.frames = []
        self.count = 0
        self.stop = None

    def send(self, s):
        self.proc.stdin.write((s + "\n").encode())
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        assert line, "simulator stopped unexpectedly"
        return line.decode().strip()

    def tick(self, us, connected=True, ready=True, steps=100000):
        response = self.send(f"@{us} {int(connected)} {int(ready)} {steps}")
        data = tuple(map(int, response.split()))
        self.count = data[0]
        return data

    def write(self, packet):
        cmd = packet.decode().strip()
        self.frames.append(cmd.split()[0])
        if cmd == "STATUS":
            self.tick(200_000)
            if self.stop is not None:
                self.stop.set()
        self.reply = self.send(cmd)
        return len(packet)

    def read_until(self, term, limit):
        return self.reply.encode() + term


@contextmanager
def simulator():
    with subprocess.Popen([args.simulator], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            wire = Wire(proc)
            assert wire.send("PING") == V3
            yield wire
        finally:
            proc.stdin.close()


def block(raw, offset=0):
    return f"BLOCK {offset} {zlib.crc32(raw)} {raw.hex()}"


def schedule():
    with simulator() as w:
        assert w.send("BEGIN 3") == "READY 2048"
        data = (
            EVENT.pack(10, DOWN, 4, 0, 0)
            + EVENT.pack(20, POINTER, 1, 32767, 150)
            + EVENT.pack(1, UP, 4, 0, 0)
        )
        assert w.send(block(data)) == "OK 3"
        assert w.tick(90_000)[0] == 0
        assert w.send("START") == "OK"
        assert w.tick(9_999)[0] == 0
        # First dispatch is deliberately 8 ms late. It must not shift later deadlines.
        assert w.tick(8_001)[2:] == (DOWN, 4, 0, 0)
        assert w.tick(11_999)[0] == 1
        assert w.tick(1)[2:] == (POINTER, 1, 32767, 150)
        assert w.tick(1_000)[2:] == (UP, 4, 0, 0)
        assert w.send("STATUS") == "DONE 3"
        assert w.tick(0)[1] == 2


def faults():
    down = EVENT.pack(0, DOWN, 4, 0, 0)
    data = down + EVENT.pack(10_000, UP, 4, 0, 0)
    with simulator() as w:
        assert w.send("BEGIN 2") == "READY 2048"
        assert w.send(block(data, 1)) == "ERR RANGE"
        assert w.send("BEGIN 2") == "READY 2048"
        assert w.send("BLOCK 0 0 " + data.hex()) == "ERR CRC"
        assert w.send("BEGIN 2") == "READY 2048"
        assert w.send(block(down)) == "OK 1"
        assert w.send("START") == "ERR PREFILL"
        assert w.send("BEGIN 1") == "READY 2048"
        assert w.send(block(EVENT.pack(0, POINTER, 0, -1, 0))) == "ERR EVENT"
        assert w.send("NOW " + down.hex()) == "ERR EVENT"
        assert w.tick(0)[0] == 0
        assert w.send("STOP") == "OK"
        assert w.send("NOW " + down.hex()) == "OK"
        before = w.tick(0)[1]
        assert w.tick(1200001)[1] > before
        assert w.send("STATUS") == "ERR LINK"
    for fault in ("unplug", "timeout", "hid", "stop"):
        with simulator() as w:
            assert w.send("BEGIN 2") == "READY 2048"
            assert w.send(block(data)) == "OK 2"
            assert w.send("START") == "OK"
            if fault == "hid":
                w.tick(0, ready=False)
                assert w.send("STATUS") == "ERR HID"
                continue
            assert w.tick(0)[0] == 1
            if fault == "stop":
                assert w.send("STOP") == "OK"
            else:
                w.tick(1200001 if fault == "timeout" else 1, connected=fault != "unplug")
                assert w.send("STATUS") == "ERR LINK"
            assert w.tick(20_000_000)[:2] == (1, 2)
    with simulator() as w:
        assert w.send("BEGIN 2049") == "READY 2048"
        for offset in range(0, 2048, 64):
            assert w.send(block(down * 64, offset)) == f"OK {offset + 64}"
        assert w.send("START") == "OK"
        assert w.tick(0)[0] == 2048
        assert w.send("STATUS") == "ERR UNDERRUN"


def round_trip(board, total, cancel=False):
    with simulator() as wire:
        board.port, board.version = wire, V3
        events = b"".join(EVENT.pack(1, POINTER, 0, i, 32767 - i) for i in range(total))
        stop = threading.Event()
        if cancel:
            wire.stop = stop
        board.play(events, stop, lambda: True)
        data = wire.tick(0)
        assert wire.frames[-1] == "STOP"
        assert wire.frames.index("START") == 1 + (min(total, 2048) + 63) // 64
        if cancel:
            assert stop.is_set() and wire.count == 200
        else:
            assert wire.count == total and data[4:] == (total - 1, 32768 - total)
        print(
            f"{total} events, {wire.frames.count('BLOCK')} blocks, {wire.count} executed, cancel={cancel}"
        )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("simulator", type=Path)
    parser.add_argument("--desktop", type=Path, help="Root of the Fuchen desktop checkout")
    args = parser.parse_args()
    args.simulator = args.simulator.resolve()
    schedule()
    faults()
    if args.desktop is not None:
        if not (args.desktop / "fuchen_app" / "device.py").is_file():
            parser.error("--desktop must point to a Fuchen desktop checkout")
        sys.path.insert(0, str(args.desktop.resolve()))
        from fuchen_app import device

        assert (device.V3, device.EVENT.format) == (V3, EVENT.format)
        assert (device.DOWN, device.UP, device.POINTER) == (DOWN, UP, POINTER)
        for size in (1, 64, 65, 2048, 2049, 10000):
            round_trip(device.Board(), size)
        round_trip(device.Board(), 4096, True)
    print("Firmware protocol and scheduling OK")
