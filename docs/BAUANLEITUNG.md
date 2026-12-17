# ESP32-CAN/LIN-Adapter: Bauanleitung

(English: [BUILD.md](BUILD.md))

Ein USB-Adapter für **CAN** (klassisch, 25 kbit/s bis 1 Mbit/s) und **LIN** (Master oder Slave,
1000 bis 20000 Baud), aufgebaut aus einem ESP32-DevKit und zwei fertigen Transceiver-Modulen. CAN
und LIN liegen auf einem DE9-Stecker mit der Belegung des PEAK PCAN-USB Pro FD. Er arbeitet direkt
mit **XCP-Ray** zusammen (CAN und LIN gleichzeitig) und für CAN mit allen SLCAN-Programmen wie
Linux SocketCAN, python-can oder SavvyCAN.

Schaltplan: [../hardware/esp32_can_lin_adapter.pdf](../hardware/esp32_can_lin_adapter.pdf)
(KiCad-Projekt in `hardware/kicad`, erzeugt von `tools/gen_kicad.py`).

> **Haftungsausschluss:** Nachbau auf eigene Gefahr. Der Adapter ist für Labor, Entwicklung und
> Diagnose gedacht, nicht für den festen Einbau ins Fahrzeug. Er hat keine galvanische Trennung,
> PC und Fahrzeug haben also eine gemeinsame Masse.

## 1. Stückliste

| Anz. | Teil | Hinweis |
|---|---|---|
| 1 | ESP32-DevKit (ESP32-WROOM-32, CP2102 oder CH340) | getestet; ESP32-S3-DevKitC-1 geht auch (Abschnitt 6) |
| 1 | CAN-Modul **TJA1051** (Anschlüsse VCC, GND, CTX, CRX, CANH, CANL, S) | braucht 5 V |
| 1 | LIN-Modul **TJA1020** „TTL UART zu LIN“ (SLP, TX, RX, GND, VIN, LIN, INH) | braucht 8–18 V an VIN |
| 1 | Widerstand 2,2 kΩ (R2) und 3,3 kΩ (R3) | Spannungsteiler für CRX |
| 1 | Widerstand 4,7 kΩ (R1), optional | Pull-up für LIN-Empfang |
| 1 | DE9-Stecker (Stift) | CAN und LIN, Belegung wie PEAK |
| – | Lochrasterplatine, Litze, Gehäuse | |

## 2. Verdrahtung

| ESP32 | Modul | Funktion |
|---|---|---|
| 5V | TJA1051 VCC | Versorgung CAN-Transceiver (aus USB) |
| GND | beide Module GND, TJA1051 S, DE9 Pin 3, 5, 6 | **gemeinsame Masse, unbedingt**; S = GND heißt Normalbetrieb |
| GPIO21 | TJA1051 CTX | CAN senden (3,3 V reichen) |
| GPIO22 | TJA1051 CRX über R2 2,2 kΩ, R3 3,3 kΩ nach GND | CAN empfangen, 5 V auf etwa 3 V geteilt |
| GPIO25 | TJA1020-Modul **RX** (Daten zum Bus) | LIN senden |
| GPIO26 | TJA1020-Modul **TX** (Daten vom Bus), optional R1 4,7 kΩ nach 3V3 | LIN empfangen |
| GPIO27 | TJA1020 SLP | High = Normalbetrieb |

**Achtung Beschriftung:** Auf dem LIN-Modul sind TX und RX aus Sicht des Moduls benannt: „TX“
liefert die Daten vom Bus (zum ESP32-Eingang), „RX“ nimmt die Daten zum Bus an.

| DE9 | Signal |
|---|---|
| 2 | CAN_L |
| 7 | CAN_H |
| 3 | CAN-GND |
| 4 | LIN |
| 5, 6 | LIN-GND |
| 9 | VBAT für LIN (8–18 V Eingang, versorgt das LIN-Modul über VIN) |
| 1, 8 | frei |

Mit einem 1:1-DE9-Kabel (Buchse–Buchse) passt der Adapter an einen PCAN-USB Pro FD oder an Kabel,
die für ihn gemacht sind. Kein Nullmodemkabel verwenden.

## 3. Stolperfallen

1. **TJA1051 an 3,3 V:** geht nicht, er braucht 4,5–5,5 V. Darum hängt VCC am 5V-Pin des DevKits.
   Sein CRX-Ausgang schwingt dann bis 5 V; der Teiler R2/R3 macht daraus etwa 3 V für den ESP32.
   Nur die Variante TJA1051T/3 mit VIO-Pin an 3,3 V braucht keinen Teiler. CTX versteht 3,3 V.
2. **120-Ω-Abschluss auf dem CAN-Modul:** fast immer fest aufgelötet. Richtig, wenn der Adapter
   ein Busende bildet (Labortisch mit einem Steuergerät). Am Fahrzeug, das schon abgeschlossen ist,
   gehört er weg. Prüfen mit dem Ohmmeter zwischen CAN_H und CAN_L am ausgeschalteten Bus: rund
   60 Ω = richtig, rund 40 Ω = ein Abschluss zu viel.
3. **R1 (LIN-Empfang):** Der Ausgang des TJA1020 ist Open Drain. Die Firmware schaltet den internen
   Pull-up von GPIO26 ein (etwa 45 kΩ), das reicht für LIN. 4,7 kΩ geben steilere Flanken. Vor dem
   Anschluss am Modul TX gegen GND messen (12 V an VIN): etwa 3,3 V = Pull-up auf dem Modul, R1
   unnötig; mehr als 3,6 V = Pull-up auf dem Modul entfernen.
4. **LIN-Master-Pull-up:** Als Master braucht der Bus 1 kΩ mit Diode von VBAT nach LIN; viele
   Module haben ihn schon (nachsehen). Als reiner Mithörer in einem Fahrzeug mit eigenem Master
   weglassen.
5. **Steckverbindung:** Ein schlecht sitzender DE9 äußert sich als verfälschte LIN-Frames und
   fehlende CAN-Quittungen. Bei solchen Fehlern zuerst Stecker und Masse prüfen.
6. **Kurze Leitungen** zwischen ESP32 und Modulen, CAN_H und CAN_L verdrillen.

## 4. Firmware aufspielen

Voraussetzung: [PlatformIO](https://platformio.org) (VS Code mit PlatformIO-Erweiterung oder die
Kommandozeile `pio`).

```
pio run -e esp32dev -t upload
```

Der Adapter meldet sich als serielle Schnittstelle (Linux `/dev/ttyUSB0`, Windows `COMx`) mit
921600 Baud. Kurztest: `pio device monitor -e esp32dev`, `?` und Enter, Antwort
`?ESP32-CANLIN 0.1.0 CAN=1 LIN=1 FD=0`. Die blaue LED an GPIO2 leuchtet, wenn der Adapter bereit
ist, flackert bei Verkehr und blinkt schnell bei CAN-Busfehler.

## 5. Testen

Das Testprogramm braucht Python 3 und pyserial (`pip install pyserial`):

```
python3 tools/canlin_test.py /dev/ttyUSB0 info
python3 tools/canlin_test.py /dev/ttyUSB0 selftest          # LIN ohne Slave: 12 V an VBAT nötig
python3 tools/canlin_test.py /dev/ttyUSB0 can-monitor --bitrate 500000
python3 tools/canlin_test.py /dev/ttyUSB0 lin-monitor --baud 19200
```

- **LIN-Selbsttest:** Der Adapter ist Master und beantwortet seine eigenen Header. Bei „PASS“
  funktionieren Break, Senden, Empfang und Prüfsumme.
- **CAN:** braucht mindestens einen zweiten Teilnehmer, der quittiert (ACK): ein Steuergerät oder
  ein anderes CAN-Interface. Ohne Partner meldet der Adapter Busfehler.

## 6. Variante ESP32-S3-DevKitC-1

Gleiche Module, gleiche Verdrahtung, nur andere Pins: CAN GPIO4 (CTX) und GPIO5 (CRX), LIN GPIO17
(zum Modul-RX), GPIO18 (vom Modul-TX), GPIO16 (SLP). Angeschlossen wird die Buchse **„USB“**
(natives USB, `/dev/ttyACM0`), Firmware mit `pio run -t upload`. Kann zusätzlich 10 und 20 kbit/s.
Kompiliert, aber noch nicht am Bus getestet.

Beim klassischen ESP32 nicht benutzen: GPIO 0, 2, 5, 12, 15 (Strapping), 6–11 (Flash), 16/17
(PSRAM auf WROVER), 34–39 (nur Eingang), 1/3 (Verbindung zum PC). Die Pins stehen in
`include/config.h`.

## 7. Mit XCP-Ray benutzen

In XCP-Ray als CAN- und als LIN-Kanal `slcan:/dev/ttyUSB0` wählen (Windows `slcan:COM5`). Beide
Busse laufen gleichzeitig über die eine USB-Verbindung, mit den µs-Zeitstempeln des Adapters auf
einer Zeitachse. Näheres im Handbuch von XCP-Ray, Abschnitt „ESP32 CAN/LIN adapter“. Ab XCP-Ray 0.51.

Andere Programme (nur CAN): `sudo slcand -o -c -s6 -S 921600 /dev/ttyUSB0 slcan0` und
`sudo ip link set slcan0 up` für SocketCAN; python-can mit `interface="slcan"`,
`channel="/dev/ttyUSB0"`, `tty_baudrate=921600`.

## 8. Technische Grenzen

- Nur **klassisches CAN** (kein CAN FD), ein CAN- und ein LIN-Kanal.
- Die 921600-Baud-Verbindung trägt etwa 3000 CAN-Frames pro Sekunde; darüber gehen Frames verloren,
  der Adapter meldet einen Überlauf.
- Zeitstempel in µs aus der ESP32-Uhr, beim Empfang in Software gesetzt (einige 10 µs bis 1 ms).
- LIN-Schedule im 1-ms-Raster, höchstens 64 Slots.
- Keine galvanische Trennung.

## 9. Getestet

2026-12-17, Firmware 0.1.0, klassischer ESP32 mit TJA1051 und TJA1020, gegen einen PEAK PCAN-USB
Pro FD: CAN 500 kbit/s gleichzeitig in beide Richtungen alle 2 ms ohne Verlust (11 und 29 Bit),
LIN 19200 Baud als Master und als Slave, 8- und 4-Byte-Frames in beide Richtungen ohne Fehler,
auch während CAN läuft.
