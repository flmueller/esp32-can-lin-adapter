# Host protocol of the ESP32 CAN/LIN adapter

USB CDC on the native USB port of the ESP32-S3, or the USB-UART bridge of a classic ESP32 at 921600 baud (Linux `/dev/ttyACM*` or `/dev/ttyUSB*`, Windows `COMx`; the baud
rate is ignored). ASCII, one command per line, terminated by CR (`\r`; LF is accepted too).

- CAN uses the **SLCAN / Lawicel** protocol. Tools such as `slcand` (Linux SocketCAN), python-can
  (`interface="slcan"`), SavvyCAN and CANHacker work unchanged.
- LIN is an **extension** with commands that start with `l`. SLCAN tools never send them.

Replies: `\r` = ok, `\a` (BEL, 0x07) = error. Commands with data reply with a line (see below).
Received frames and events are sent asynchronously as lines; a reply to a command can come
between them, in order of execution.

## Common

| Command | Reply | Meaning |
|---|---|---|
| `V` | `V0101` | hardware/software version (Lawicel format) |
| `v` | `vESP32S3-CANLIN 0.1.0` | name and firmware version. Name: `ESP32S3-CANLIN` (ESP32-S3, native USB) or `ESP32-CANLIN` (classic ESP32, USB-UART at 921600 baud) |
| `N` | `Nxxxx` | serial number (last 2 bytes of the MAC) |
| `?` | `?ESP32S3-CANLIN 0.1.0 CAN=1 LIN=1 FD=0` | capabilities (extension); use it to detect the adapter |

## CAN (SLCAN)

Classic CAN only (the TWAI controller of the ESP32 has no CAN FD).

| Command | Meaning |
|---|---|
| `S0`..`S8` | bit rate 10k, 20k, 50k, 100k, 125k, 250k, 500k, 800k, 1M (only while closed; default S6 = 500k). `ESP32-CANLIN` answers BEL to `S0` and `S1` |
| `O` | open (normal mode) |
| `L` | open listen-only (no ACK, no transmit) |
| `C` | close |
| `tiiildd...` | send standard frame: id 3 hex, length 1 digit 0..8, data 2 hex per byte. Reply `z\r` |
| `Tiiiiiiiildd...` | send extended frame (id 8 hex). Reply `Z\r` |
| `riiil` / `Riiiiiiiil` | send remote frame |
| `F` | status flags `Fxx`: bit0 RX queue full, bit1 TX queue full, bit2 error warning, bit3 data overrun (lines to the host lost), bit5 error passive, bit6 arbitration lost, bit7 bus error. Reading clears them |
| `Z0` | no time stamps (default) |
| `Z1` | Lawicel time stamps: 4 hex digits, ms modulo 60000 |
| `Z2` | **extension**: 8 hex digits, microseconds of the adapter clock (32 bit, wraps after ~71.6 min). Also enables bus-state lines `E<n>` |
| `M...`, `m...` | acceptance filter: accepted and ignored (everything is received) |

Received frames have the same format as the send commands, plus the time stamp if enabled:
`t1232AABB` + `1F3A` (Z1) or + `0012D687` (Z2).

Bus state (only with `Z2`): `E0` error active, `E1` error warning, `E2` error passive, `E3` bus
off. After bus off the adapter starts recovery by itself.

## LIN (extension)

The adapter does the LIN timing itself, like XCP-Ray's `ILinChannel` expects (DEC-069):

- a **frame table**: what to do for each identifier, either publish, receive with a known length, receive with any length, or ignore;
- as master, a **schedule** that it runs on its own.

Every frame on the bus is reported, including:
- the frames it published itself;
- headers that no slave answered.

| Command | Meaning |
|---|---|
| `lB<baud>` | baud rate in decimal, 1000..20000 (only while closed; default 19200) |
| `lM1` / `lM0` | master / slave (only while closed; default master) |
| `lO` | open: transceiver to normal mode, master pull-up on (as master) |
| `lC` | close |
| `lE<id:2><dir:1><cs:1><len:1>[data]` | frame table entry (also while open, applies at once). dir: `0` disabled (neither answered nor reported), `1` publisher (data required: `len` bytes), `2` subscriber with length `len`, `3` subscriber any length (default for all ids). cs: `0` classic, `1` enhanced (0x3C/0x3D always classic) |
| `lS[<id:2><delay:4>]...` | master: replace the schedule and start it; per slot the id (hex) and the time to the next slot in ms (4 hex digits). `lS` alone stops it. At most 64 slots |
| `lF<id:2>[data]` | master: one frame between two slots (at once without schedule). With data the adapter sends the response too (e.g. master request `lF3C` + 8 bytes), without data only the header (e.g. `lF3D`: a slave answers) |
| `lW` | master: wake-up pulse (dominant 1 ms) |
| `lP1` / `lP0` | optional hardware: master pull-up via GPIO on / off |
| `l?` | status `l?<open 0/1><master 0/1><baud>`, e.g. `l?1119200` |

Received frame line:

```
lf<id:2><len:1><data:2*len><errors:4><cs:1><pub:1><time:8>
```

- `len` is 0 when there was no response.
- `cs` is the checksum model of the frame: `1` enhanced, `0` classic.
- `pub` is `1` if this adapter sent the response.
- `time` is the microseconds at the start of the break, from the same clock as the CAN `Z2` time stamps. CAN and LIN are therefore on one time axis.

`errors` are the bits of XCP-Ray's `lin_error`:

| Bit | Meaning |
|---|---|
| 0x0001 | no response (header only) |
| 0x0002 | checksum |
| 0x0004 | identifier parity |
| 0x0008 | sync field |
| 0x0010 | response incomplete (timeout) |
| 0x0020 | bus: the adapter's own header did not come back (no 12 V at the transceiver, bus shorted) |
| 0x0040 | other: collision with another node in the adapter's response, receive overflow |

Example: master at 19200 baud with two frames, one published by the adapter and one received:

```
lB19200        -> \r
lM1            -> \r
lO             -> \r
lE101128A55    -> \r      id 0x10: publish, enhanced, 2 bytes 8A 55
lE20213        -> \r      id 0x20: subscriber, enhanced, 3 bytes
lS10000A20000A -> \r      0x10, 10 ms, 0x20, 10 ms
                  lf1028A55000011000A1B2C      (published by the adapter)
                  lf203112233000010000A3F4E    (answered by a slave)
lS             -> \r      stop
```

## Notes for the XCP-Ray driver

- CAN with Linux: `slcand -o -c -s6 /dev/ttyACM0 slcan0 && ip link set slcan0 up` (classic ESP32: `-S 921600 /dev/ttyUSB0`). XCP-Ray then uses `slcan0` through SocketCAN. LIN is not available this way: the kernel owns the tty.
- CAN + LIN in one driver: open the tty directly, `Z2` for µs time stamps, both buses over one connection. Use `?` to detect the adapter.
- Unwrap the 32-bit µs time stamps on the host. At least one line per 71 min is needed, so in practice there is never a gap that is too long.
