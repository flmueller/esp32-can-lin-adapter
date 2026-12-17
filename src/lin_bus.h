#pragma once

// LIN master/slave on UART1 and a LIN transceiver (ISO 17987 / LIN 2.x, 1000..20000 baud).
//
// Modelled on XCP-Ray's ILinChannel: the adapter does the timing itself. It holds a frame table
// (per identifier: publish these data, receive with known length, receive with any length, or
// ignore) and, as master, a schedule (identifier + delay per slot) that it runs on its own.
// Every frame on the bus is reported - also the ones it published itself and headers that no
// slave answered - with a microsecond time stamp of the same clock as the CAN frames.

#include <cstdint>

namespace lin {

enum class Direction : std::uint8_t { Disabled = 0, Publisher = 1, Subscriber = 2, SubscriberAuto = 3 };

struct Entry {
    Direction direction = Direction::SubscriberAuto;
    bool enhanced = true; ///< enhanced checksum (LIN 2.x); 0x3C/0x3D always use classic
    std::uint8_t len = 8;
    std::uint8_t data[8]{};
};

struct Slot {
    std::uint8_t id = 0;
    std::uint16_t delayMs = 10;
};

/// Error bits of a reported frame, the same as XCP-Ray's lin_error.
namespace err {
constexpr std::uint16_t kNoResponse = 1U << 0;
constexpr std::uint16_t kChecksum = 1U << 1;
constexpr std::uint16_t kParity = 1U << 2;
constexpr std::uint16_t kSync = 1U << 3;
constexpr std::uint16_t kTimeout = 1U << 4;
constexpr std::uint16_t kBus = 1U << 5;
constexpr std::uint16_t kOther = 1U << 6;
} // namespace err

constexpr int kMaxSlots = 64;

void begin();
bool setBaudrate(std::uint32_t baud); ///< only while closed
bool setMaster(bool master);         ///< only while closed
bool open();
void close();
bool isOpen();
bool isMaster();
std::uint32_t baudrate();

void setEntry(std::uint8_t id, const Entry& entry);
/// Master: replaces the schedule and starts it; n = 0 stops it.
bool setSchedule(const Slot* slots, int n);
/// Master: one frame between two slots (at once without schedule). hasData: the adapter sends
/// the response too (e.g. master request 0x3C), otherwise only the header.
bool sendFrame(std::uint8_t id, const std::uint8_t* data, std::uint8_t len, bool hasData);
/// Master: wake-up pulse (dominant ~1 ms).
bool wakeUp();
/// Optional hardware: switches the 1 kOhm master pull-up (GPIO cfg::kLinMasterPullupPin).
bool setMasterPullup(bool on);

std::uint8_t protectedId(std::uint8_t id);
/// Frames reported so far (status LED).
std::uint32_t frameCount();

} // namespace lin
