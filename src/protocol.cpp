#include "protocol.h"

#include "can_bus.h"
#include "config.h"
#include "lin_bus.h"
#include "output.h"

#include <Arduino.h>
#include <esp_mac.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace protocol {
namespace {

char cmd[512];
std::size_t cmdLen = 0;
bool overlong = false;

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/// Parses `digits` hex digits at p; false if one is not hex.
bool parseHex(const char* p, int digits, std::uint32_t& value)
{
    value = 0;
    for (int i = 0; i < digits; ++i) {
        const int d = hexDigit(p[i]);
        if (d < 0) {
            return false;
        }
        value = (value << 4) | static_cast<std::uint32_t>(d);
    }
    return true;
}

bool parseBytes(const char* p, std::size_t chars, std::uint8_t* out, std::uint8_t& count)
{
    if (chars % 2 != 0 || chars / 2 > 8) {
        return false;
    }
    count = static_cast<std::uint8_t>(chars / 2);
    for (std::uint8_t i = 0; i < count; ++i) {
        std::uint32_t v;
        if (!parseHex(p + 2 * i, 2, v)) {
            return false;
        }
        out[i] = static_cast<std::uint8_t>(v);
    }
    return true;
}

void reply(bool ok)
{
    ok ? out::ok() : out::error();
}

// ---- CAN (SLCAN) ----

void canTransmit(const char* c, std::size_t n)
{
    const bool ext = c[0] == 'T' || c[0] == 'R';
    const bool rtr = c[0] == 'r' || c[0] == 'R';
    const int idDigits = ext ? 8 : 3;
    can::Frame f;
    std::uint32_t id;
    std::uint32_t len;
    if (n < static_cast<std::size_t>(idDigits + 2) || !parseHex(c + 1, idDigits, id) ||
        !parseHex(c + 1 + idDigits, 1, len) || len > 8 || id > (ext ? 0x1FFFFFFFU : 0x7FFU)) {
        out::error();
        return;
    }
    f.id = id;
    f.extended = ext;
    f.rtr = rtr;
    f.len = static_cast<std::uint8_t>(len);
    if (!rtr) {
        const char* d = c + 2 + idDigits;
        std::uint8_t count = 0;
        if (n - static_cast<std::size_t>(2 + idDigits) != len * 2U ||
            !parseBytes(d, len * 2U, f.data, count)) {
            out::error();
            return;
        }
    }
    if (!can::send(f)) {
        out::error();
        return;
    }
    out::line(ext ? "Z" : "z");
}

void canCommand(const char* c, std::size_t n)
{
    switch (c[0]) {
    case 'S': {
        static const std::uint32_t kRates[] = {10000, 20000, 50000, 100000, 125000,
                                               250000, 500000, 800000, 1000000};
        const int i = n == 2 ? c[1] - '0' : -1;
        reply(i >= 0 && i <= 8 && can::setBitrate(kRates[i]));
        return;
    }
    case 'O':
        reply(can::open(false));
        return;
    case 'L':
        reply(can::open(true));
        return;
    case 'C':
        can::close();
        out::ok();
        return;
    case 't':
    case 'T':
    case 'r':
    case 'R':
        canTransmit(c, n);
        return;
    case 'F': {
        char buf[4] = {'F'};
        out::hex(buf + 1, can::statusFlags(), 2);
        out::line(buf, 3);
        return;
    }
    case 'Z':
        if (n == 2 && c[1] >= '0' && c[1] <= '2') {
            can::setTimestampMode(static_cast<can::TimestampMode>(c[1] - '0'));
            out::ok();
        } else {
            out::error();
        }
        return;
    case 'M':
    case 'm':
        out::ok(); // acceptance filters: everything is received
        return;
    default:
        out::error();
        return;
    }
}

// ---- LIN (extension) ----

void linCommand(const char* c, std::size_t n)
{
    if (n < 2) {
        out::error();
        return;
    }
    const char* a = c + 2; // arguments
    const std::size_t an = n - 2;
    switch (c[1]) {
    case 'B': { // lB<baud decimal>
        char tmp[8]{};
        if (an == 0 || an >= sizeof(tmp)) {
            out::error();
            return;
        }
        std::memcpy(tmp, a, an);
        reply(lin::setBaudrate(static_cast<std::uint32_t>(std::strtoul(tmp, nullptr, 10))));
        return;
    }
    case 'M': // lM1 master, lM0 slave
        reply(an == 1 && (a[0] == '0' || a[0] == '1') && lin::setMaster(a[0] == '1'));
        return;
    case 'O':
        reply(lin::open());
        return;
    case 'C':
        lin::close();
        out::ok();
        return;
    case 'E': { // lE<id:2><dir:1><cs:1><len:1>[data]
        std::uint32_t id, dir, cs, len;
        if (an < 5 || !parseHex(a, 2, id) || id > 0x3F || !parseHex(a + 2, 1, dir) || dir > 3 ||
            !parseHex(a + 3, 1, cs) || cs > 1 || !parseHex(a + 4, 1, len) || len < 1 || len > 8) {
            out::error();
            return;
        }
        lin::Entry e;
        e.direction = static_cast<lin::Direction>(dir);
        e.enhanced = cs == 1;
        e.len = static_cast<std::uint8_t>(len);
        std::uint8_t count = 0;
        if (an > 5 && (!parseBytes(a + 5, an - 5, e.data, count) || count != len)) {
            out::error();
            return;
        }
        if (e.direction == lin::Direction::Publisher && count != len) {
            out::error(); // a publisher needs its data
            return;
        }
        lin::setEntry(static_cast<std::uint8_t>(id), e);
        out::ok();
        return;
    }
    case 'S': { // lS[<id:2><delay ms:4>]... ; empty stops the schedule
        if (an % 6 != 0 || an / 6 > static_cast<std::size_t>(lin::kMaxSlots)) {
            out::error();
            return;
        }
        static lin::Slot s[lin::kMaxSlots];
        const int count = static_cast<int>(an / 6);
        for (int i = 0; i < count; ++i) {
            std::uint32_t id, d;
            if (!parseHex(a + 6 * i, 2, id) || id > 0x3F || !parseHex(a + 6 * i + 2, 4, d) || d == 0) {
                out::error();
                return;
            }
            s[i].id = static_cast<std::uint8_t>(id);
            s[i].delayMs = static_cast<std::uint16_t>(d);
        }
        reply(lin::setSchedule(s, count));
        return;
    }
    case 'F': { // lF<id:2>[data]
        std::uint32_t id;
        std::uint8_t data[8];
        std::uint8_t count = 0;
        if (an < 2 || !parseHex(a, 2, id) || id > 0x3F ||
            (an > 2 && !parseBytes(a + 2, an - 2, data, count))) {
            out::error();
            return;
        }
        reply(lin::sendFrame(static_cast<std::uint8_t>(id), data, count, count > 0));
        return;
    }
    case 'W':
        reply(lin::wakeUp());
        return;
    case 'P':
        reply(an == 1 && (a[0] == '0' || a[0] == '1') && lin::setMasterPullup(a[0] == '1'));
        return;
    case '?': { // l?  ->  l?<open:1><master:1><baud decimal>
        char buf[24];
        const int len = std::snprintf(buf, sizeof(buf), "l?%c%c%lu", lin::isOpen() ? '1' : '0',
                                      lin::isMaster() ? '1' : '0',
                                      static_cast<unsigned long>(lin::baudrate()));
        out::line(buf, static_cast<std::size_t>(len));
        return;
    }
    default:
        out::error();
        return;
    }
}

void execute(const char* c, std::size_t n)
{
    if (n == 0) {
        out::ok(); // empty line (slcand sends some to flush)
        return;
    }
    switch (c[0]) {
    case 'V':
        out::line("V0101");
        return;
    case 'v': {
        char buf[48];
        const int len = std::snprintf(buf, sizeof(buf), "v%s %s", cfg::kHardwareName, cfg::kFirmwareVersion);
        out::line(buf, static_cast<std::size_t>(len));
        return;
    }
    case 'N': {
        std::uint8_t mac[6]{};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        char buf[6] = {'N'};
        out::hex(buf + 1, static_cast<std::uint32_t>((mac[4] << 8) | mac[5]), 4);
        out::line(buf, 5);
        return;
    }
    case '?': { // ?<name> <version> CAN=<n> LIN=<n> FD=0
        char buf[64];
        const int len = std::snprintf(buf, sizeof(buf), "?%s %s CAN=1 LIN=1 FD=0", cfg::kHardwareName,
                                      cfg::kFirmwareVersion);
        out::line(buf, static_cast<std::size_t>(len));
        return;
    }
    case 'l':
        linCommand(c, n);
        return;
    default:
        canCommand(c, n);
        return;
    }
}

} // namespace

void feed(const char* data, std::size_t len)
{
    for (std::size_t i = 0; i < len; ++i) {
        const char ch = data[i];
        if (ch == '\r' || ch == '\n') {
            if (overlong) {
                out::error();
            } else if (ch == '\r' || cmdLen > 0) { // CR LF: only one command
                execute(cmd, cmdLen);
            }
            cmdLen = 0;
            overlong = false;
            continue;
        }
        if (cmdLen < sizeof(cmd) - 1) {
            cmd[cmdLen++] = ch;
        } else {
            overlong = true;
        }
    }
}

} // namespace protocol
