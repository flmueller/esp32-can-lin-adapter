# ESP32 CAN/LIN adapter

A do-it-yourself USB adapter for **CAN** and **LIN**: an ESP32 DevKit plus two ready-made
transceiver modules, with CAN and LIN on one DE9 connector. It speaks **SLCAN** (Lawicel) with an
extension for LIN, so it works with [XCP-Ray](https://xcp-ray.de) (CAN and LIN at the same time,
on one time base) and with every SLCAN tool (Linux `slcand`, python-can, SavvyCAN, CANHacker) for
CAN.

![Schematic](hardware/schematic.png)

Schematic as PDF: [hardware/esp32_can_lin_adapter.pdf](hardware/esp32_can_lin_adapter.pdf), KiCad 7
project in [hardware/kicad](hardware/kicad). Build guide with wiring, pitfalls and tests:
[docs/BUILD.md](docs/BUILD.md) (Deutsch: [docs/BAUANLEITUNG.md](docs/BAUANLEITUNG.md)). Host
protocol: [docs/PROTOCOL.md](docs/PROTOCOL.md).

> Build it at your own risk. The adapter is meant for the lab, development and diagnostics, not
> for permanent installation in a vehicle. It has no galvanic isolation: PC and bus share ground.

## Parts

| Part | Note |
|---|---|
| ESP32 DevKit (ESP32-WROOM-32, CP2102 or CH340) | the tested board; an ESP32-S3-DevKitC-1 works too (see below) |
| CAN module **TJA1051** (pins VCC, GND, CTX, CRX, CANH, CANL, S) | needs 5 V; R2/R3 divide its CRX output for the ESP32 |
| LIN module **TJA1020** "TTL UART to LIN" (pins SLP, TX, RX, GND, VIN, LIN, INH) | needs 8–18 V at VIN (pin 9 of the DE9) |
| Resistors 2.2 kΩ (R2), 3.3 kΩ (R3), optional 4.7 kΩ (R1) | |
| DE9 male connector | pinout as the PEAK PCAN-USB Pro FD |

## Wiring (classic ESP32, `esp32dev`)

| ESP32 | Module | Function |
|---|---|---|
| 5V | TJA1051 VCC | CAN transceiver supply (from USB) |
| GND | both modules GND, TJA1051 S, DE9 pins 3, 5, 6 | common ground; S = GND is normal mode |
| GPIO21 | TJA1051 CTX | CAN transmit (3.3 V is enough) |
| GPIO22 | TJA1051 CRX via R2 2.2 kΩ, R3 3.3 kΩ to GND | CAN receive, 5 V divided to about 3 V |
| GPIO25 | TJA1020 module **RX** (data to the bus) | LIN transmit |
| GPIO26 | TJA1020 module **TX** (data from the bus), optional R1 4.7 kΩ to 3V3 | LIN receive (open drain; the firmware enables the internal pull-up) |
| GPIO27 | TJA1020 SLP | high = normal mode |

| DE9 pin | Signal |
|---|---|
| 2 | CAN_L |
| 7 | CAN_H |
| 3 | CAN GND |
| 4 | LIN |
| 5, 6 | LIN GND |
| 9 | VBAT for LIN (8–18 V in, supplies the LIN module) |
| 1, 8 | not connected |

The pinout is the one of the PEAK PCAN-USB Pro FD, so a straight 1:1 DE9 cable (female–female)
connects the adapter to it, or to a harness made for it.

## Firmware

[PlatformIO](https://platformio.org) (VS Code extension or the `pio` command line):

```
pio run -e esp32dev -t upload                          # classic ESP32, USB-UART at 921600 baud
python3 tools/canlin_test.py /dev/ttyUSB0 info         # needs pyserial
python3 tools/canlin_test.py /dev/ttyUSB0 selftest     # LIN without a slave (VBAT needed)

pio run -t upload                                      # ESP32-S3-DevKitC-1, port "USB"
```

| Environment | Board | Link to the PC |
|---|---|---|
| `esp32dev` | classic ESP32 DevKit (tested) | USB-UART bridge, `/dev/ttyUSB0` or `COMx`, 921600 baud |
| `esp32-s3-devkitc-1` (default) | ESP32-S3-DevKitC-1 (builds, not tested on a bus yet) | native USB, `/dev/ttyACM0` or `COMx` |

Pins, host baud rate and LED per board are in `include/config.h`. The S3 uses GPIO4/5 for CAN and
GPIO17/18/16 for LIN TX/RX/SLP; the modules are wired the same way.

## With XCP-Ray

Pick the channel `slcan:/dev/ttyUSB0` (Windows `slcan:COM5`) for CAN and for LIN: both buses run
over the one USB link, with the adapter's microsecond time stamps on one time axis. See the
section "ESP32 CAN/LIN adapter" of the XCP-Ray manual (XCP-Ray 0.51 or newer).

Other tools (CAN only): `sudo slcand -o -c -s6 -S 921600 /dev/ttyUSB0 slcan0` for SocketCAN,
python-can with `interface="slcan", channel="/dev/ttyUSB0", tty_baudrate=921600`.

## Limits

- Classic CAN only (no CAN FD), 25 kbit/s to 1 Mbit/s on the classic ESP32 (10k–1M on the S3),
  one CAN and one LIN channel.
- LIN master (schedule table in the adapter, 1 ms grid, at most 64 slots) or slave, 1000–20000
  baud.
- The 921600-baud link of the classic ESP32 carries about 3000 CAN frames per second; above that
  frames are lost and reported as an overflow.
- Time stamps in µs from the ESP32 clock, set in software when a frame arrives (tens of µs to
  1 ms); not a bus analyser with hardware time stamps.

## Tested (2026-12-17, firmware 0.1.0, classic ESP32, against a PEAK PCAN-USB Pro FD)

- CAN 500 kbit/s both ways at the same time, a frame every 2 ms each way: 4795/4795 and
  4800/4800 frames, no gaps; 11 and 29 bit identifiers.
- LIN 19200 baud, adapter as master and PEAK as slave and the other way round: 8 and 4 byte frames
  in both directions without errors, also while CAN is busy; single frames for diagnostics (0x3C).

## License

MIT, see [LICENSE](LICENSE).
