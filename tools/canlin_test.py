#!/usr/bin/env python3
"""Test tool for the ESP32 CAN/LIN adapter (needs pyserial: pip install pyserial).

ESP32-S3: /dev/ttyACM0 (native USB). Classic ESP32 DevKit: /dev/ttyUSB0 at 921600 baud (the default
of --serial-baud; native USB ignores it).

Examples:
  canlin_test.py /dev/ttyACM0 info
  canlin_test.py /dev/ttyACM0 can-monitor --bitrate 500000
  canlin_test.py /dev/ttyACM0 can-send 123 11223344 --count 10 --period 0.1
  canlin_test.py /dev/ttyACM0 lin-monitor --baud 19200           (slave, listens only)
  canlin_test.py /dev/ttyACM0 lin-master --baud 19200 --publish 10:8A55 --schedule 10:10,20:10
  canlin_test.py /dev/ttyACM0 selftest                             (LIN loopback without slave)
"""

import argparse
import sys
import time

import serial

CAN_RATES = {10000: 0, 20000: 1, 50000: 2, 100000: 3, 125000: 4, 250000: 5, 500000: 6, 800000: 7, 1000000: 8}
LIN_ERRORS = {0x01: "no response", 0x02: "checksum", 0x04: "parity", 0x08: "sync", 0x10: "timeout",
              0x20: "bus", 0x40: "other"}


class Adapter:
    def __init__(self, port, baud=921600):
        # Open with RTS/DTR released: on the classic DevKit they drive EN/BOOT (auto reset).
        self.ser = serial.Serial(None, baud, timeout=0.05)
        self.ser.port = port
        self.ser.rts = False
        self.ser.dtr = False
        self.ser.open()
        # Linux raises RTS/DTR for a moment on open anyway, which resets the classic DevKit: wait until
        # its boot output (115200 baud, garbage at our rate) is over and drop it.
        end = time.monotonic() + 2.0
        quiet_since = time.monotonic()
        while time.monotonic() < end and time.monotonic() - quiet_since < 0.3:
            if self.ser.read(4096):
                quiet_since = time.monotonic()
        self.ser.reset_input_buffer()
        self.buf = b""
        self.pending = []  # asynchronous lines read while waiting for a reply

    def _lines(self, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self.buf += self.ser.read(4096)
            while True:
                i = min([p for p in (self.buf.find(b"\r"), self.buf.find(b"\a")) if p >= 0], default=-1)
                if i < 0:
                    break
                term = self.buf[i:i + 1]
                line, self.buf = self.buf[:i], self.buf[i + 1:]
                yield line.decode(errors="replace"), term
            if not self.ser.in_waiting:
                time.sleep(0.005)

    def cmd(self, text, expect_line=None, timeout=1.0):
        """Sends a command; returns the reply line (or '' for a plain ok). Raises on BEL."""
        self.ser.write(text.encode() + b"\r")
        for line, term in self._lines(timeout):
            if term == b"\a":
                raise RuntimeError(f"adapter rejected: {text}")
            if expect_line and line.startswith(expect_line):
                return line
            if not expect_line and line == "":
                return ""
            if line:
                self.pending.append(line)
        raise TimeoutError(f"no reply to {text}")

    def events(self, duration):
        while self.pending:
            yield self.pending.pop(0)
        for line, term in self._lines(duration):
            if line:
                yield line


def fmt_lin(line):
    # lf<id:2><len:1><data><errors:4><cs:1><pub:1><time:8>
    fid = int(line[2:4], 16)
    n = int(line[4], 16)
    data = line[5:5 + 2 * n]
    rest = line[5 + 2 * n:]
    errors = int(rest[0:4], 16)
    cs = "enh" if rest[4] == "1" else "cls"
    pub = "TX" if rest[5] == "1" else "RX"
    t = int(rest[6:14], 16) / 1e6
    err = ",".join(v for k, v in LIN_ERRORS.items() if errors & k) or "ok"
    pretty = " ".join(data[i:i + 2] for i in range(0, len(data), 2))
    return f"{t:12.6f}  LIN {pub} id=0x{fid:02X} [{n}] {pretty:<24} {cs} {err}"


def fmt_can(line):
    ext = line[0] in "TR"
    rtr = line[0] in "rR"
    idd = 8 if ext else 3
    fid = int(line[1:1 + idd], 16)
    n = int(line[1 + idd])
    data = "" if rtr else line[2 + idd:2 + idd + 2 * n]
    ts = line[2 + idd + len(data):]
    t = int(ts, 16) / 1e6 if len(ts) == 8 else 0.0
    pretty = " ".join(data[i:i + 2] for i in range(0, len(data), 2))
    return f"{t:12.6f}  CAN RX id=0x{fid:0{idd}X} [{n}] {'RTR' if rtr else pretty}"


def show(line):
    if line.startswith("lf"):
        print(fmt_lin(line))
    elif line[0] in "tTrR":
        print(fmt_can(line))
    else:
        print("   ", line)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port")
    ap.add_argument("action", choices=["info", "can-monitor", "can-send", "lin-monitor", "lin-master", "selftest"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--bitrate", type=int, default=500000)
    ap.add_argument("--baud", type=int, default=19200, help="LIN baud rate")
    ap.add_argument("--serial-baud", type=int, default=921600,
                    help="host link baud rate (classic ESP32 over USB-UART; native USB ignores it)")
    ap.add_argument("--count", type=int, default=1)
    ap.add_argument("--period", type=float, default=0.1)
    ap.add_argument("--duration", type=float, default=0, help="seconds, 0 = until Ctrl+C")
    ap.add_argument("--publish", default="", help="id:data,... frames the adapter publishes (hex)")
    ap.add_argument("--schedule", default="", help="id:ms,... master schedule (hex id, decimal ms)")
    a = ap.parse_args()

    ad = Adapter(a.port, a.serial_baud)
    ad.cmd("C")
    ad.cmd("lC")
    print(ad.cmd("?", "?")[1:])

    duration = a.duration if a.duration > 0 else 1e9
    try:
        if a.action == "info":
            print("version", ad.cmd("v", "v")[1:], "serial", ad.cmd("N", "N")[1:])
            return

        if a.action in ("can-monitor", "can-send"):
            ad.cmd(f"S{CAN_RATES[a.bitrate]}")
            ad.cmd("Z2")
            ad.cmd("O")
            if a.action == "can-send":
                fid = int(a.args[0], 16)
                data = a.args[1] if len(a.args) > 1 else ""
                frame = (f"T{fid:08X}" if fid > 0x7FF else f"t{fid:03X}") + f"{len(data) // 2}{data}"
                for _ in range(a.count):
                    ad.cmd(frame, "Z" if fid > 0x7FF else "z")
                    time.sleep(a.period)
                print("status", ad.cmd("F", "F"))
                return
            for line in ad.events(duration):
                show(line)
            return

        # LIN
        master = a.action in ("lin-master", "selftest")
        ad.cmd(f"lB{a.baud}")
        ad.cmd(f"lM{1 if master else 0}")
        ad.cmd("lO")
        if a.action == "selftest":
            # the adapter answers its own headers: checks TX, RX, break and checksum without a slave
            ad.cmd("lE101128A55")
            ad.cmd("lE21114DEADBEEF")
            ad.cmd("lS10000A21000A")
            got = {}
            for line in ad.events(1.0):
                if line.startswith("lf"):
                    got.setdefault(line[2:4], line)
            ad.cmd("lS")
            for fid in ("10", "21"):
                line = got.get(fid)
                ok = line is not None and line[-14:-10] == "0000"
                print(("PASS " if ok else "FAIL ") + (fmt_lin(line) if line else f"id 0x{fid}: nothing received"))
            if not got:
                print("Hint: 12 V at the LIN transceiver (VBAT)? Wiring TX/RX? Master pull-up?")
            return
        for spec in filter(None, a.publish.split(",")):
            fid, data = spec.split(":")
            ad.cmd(f"lE{int(fid, 16):02X}11{len(data) // 2}{data}")
        if master and a.schedule:
            slots = "".join(f"{int(i, 16):02X}{int(ms):04X}" for i, ms in (s.split(":") for s in a.schedule.split(",")))
            ad.cmd(f"lS{slots}")
        for line in ad.events(duration):
            show(line)
    except KeyboardInterrupt:
        pass
    finally:
        try:
            ad.cmd("lS")
        except Exception:
            pass
        ad.cmd("lC")
        ad.cmd("C")


if __name__ == "__main__":
    sys.exit(main())
