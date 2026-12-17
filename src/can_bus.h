#pragma once

// Classic CAN on the TWAI controller of the ESP32-S3 (no CAN FD), 10 kbit/s .. 1 Mbit/s.

#include <cstdint>

namespace can {

enum class TimestampMode : std::uint8_t {
    None,         ///< Z0: plain SLCAN frames
    Millis,       ///< Z1: Lawicel, 4 hex digits, ms modulo 60000
    Micros,       ///< Z2 (extension): 8 hex digits, us of the adapter clock (wraps after 71 min)
};

struct Frame {
    std::uint32_t id = 0;
    bool extended = false;
    bool rtr = false;
    std::uint8_t len = 0;
    std::uint8_t data[8]{};
};

void begin();
bool setBitrate(std::uint32_t bitrate); ///< only while closed
std::uint32_t bitrate();
bool open(bool listenOnly);
void close();
bool isOpen();
bool send(const Frame& frame);
void setTimestampMode(TimestampMode mode);
TimestampMode timestampMode();

/// Lawicel status flags (command F): bit0 RX queue full, bit1 TX queue full, bit2 error warning,
/// bit3 data overrun, bit5 error passive, bit6 arbitration lost, bit7 bus error. Reading clears
/// the latched bits.
std::uint8_t statusFlags();

/// 0 = error active, 1 = warning, 2 = passive, 3 = bus off.
std::uint8_t busState();

std::uint32_t rxCount();
std::uint32_t txCount();

} // namespace can
