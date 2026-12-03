#!/usr/bin/env python3
"""VoiceDrop serial helper.

  vd.py log [seconds]          print device log
  vd.py cmd <command> [secs]   send a serial command (rec, ls, df, up, rm <name>, format) and print output
  vd.py run <cmd> <secs> ...   run a command sequence over one connection, e.g. run rec 5 rec 2 ls 1
  vd.py pull [name ...]        download recordings into ./recordings (all if no names given)

Port defaults to the first /dev/cu.usbserial-*; override with VD_PORT. Needs pyserial
(e.g. run with ~/.platformio/penv/bin/python). On macOS opening the FTDI port resets the
StickC, so every invocation waits for the device to boot first.
"""
import glob
import os
import sys
import time

import serial

BAUD = 115200


def open_port():
    port = os.environ.get("VD_PORT") or (sorted(glob.glob("/dev/cu.usbserial-*")) or [None])[0]
    if not port:
        sys.exit("no serial port found")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = port, BAUD, 0.2
    s.dtr = s.rts = False  # opening must not reset the ESP32
    s.open()
    wait_ready(s)
    return s


def wait_ready(s, timeout=6):
    """Swallow the boot log until the firmware has started (or the line stays quiet)."""
    end, buf, last = time.time() + timeout, b"", time.time()
    while time.time() < end:
        data = s.read(4096)
        if data:
            buf, last = buf + data, time.time()
        if b"[up]" in buf and time.time() - last > 0.3:
            break
        if not buf and time.time() - last > 1.0:
            break  # no reset happened; device already running
    sys.stderr.write(buf.decode(errors="replace").split("entry 0x")[-1])


def read_for(s, seconds):
    end = time.time() + seconds
    while time.time() < end:
        data = s.read(4096)
        if data:
            sys.stdout.write(data.decode(errors="replace"))
            sys.stdout.flush()


def command(s, cmd, seconds=1.5):
    s.reset_input_buffer()
    s.write((cmd + "\n").encode())
    read_for(s, seconds)


def read_line(s, timeout=5):
    end, buf = time.time() + timeout, b""
    while time.time() < end:
        c = s.read(1)
        if c == b"\n":
            return buf.decode(errors="replace").strip()
        buf += c
    return None


def list_files(s):
    s.reset_input_buffer()
    s.write(b"ls\n")
    names = []
    while (line := read_line(s)) not in (None, "OK"):
        parts = line.split()
        if len(parts) == 2 and parts[0].endswith(".ima"):
            names.append(parts[0])
    return names


def pull(s, name, outdir="recordings"):
    s.reset_input_buffer()
    s.write(f"get {name}\n".encode())
    while (line := read_line(s, 10)) is not None:
        if line.startswith("BEGIN "):
            break
        if line.startswith("ERR"):
            print(f"{name}: {line}")
            return
    else:
        print(f"{name}: no response")
        return
    size = int(line.split()[2])
    data, end = b"", time.time() + size / 8000 + 10
    while len(data) < size and time.time() < end:
        data += s.read(size - len(data))
    if len(data) != size:
        print(f"{name}: short read {len(data)}/{size}")
        return
    os.makedirs(outdir, exist_ok=True)
    path = os.path.join(outdir, name.rsplit(".", 1)[0] + ".wav")
    with open(path, "wb") as f:
        f.write(data)
    print(f"{path} ({size} bytes)")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    s = open_port()
    what = sys.argv[1]
    if what == "log":
        read_for(s, float(sys.argv[2]) if len(sys.argv) > 2 else 10)
    elif what == "cmd":
        args = sys.argv[2:]
        secs = float(args.pop()) if len(args) > 1 and args[-1].replace(".", "").isdigit() else 1.5
        command(s, " ".join(args), secs)
    elif what == "run":
        args = sys.argv[2:]
        for cmd, secs in zip(args[::2], args[1::2]):
            command(s, cmd, float(secs))
    elif what == "pull":
        for name in sys.argv[2:] or list_files(s):
            pull(s, name)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
