#pragma once
#include <QtCore>
#include <array>
#include <optional>
#include <stdexcept>
#include <algorithm>

namespace q6 {
using Bytes = QByteArray;
inline int byte(const Bytes &a, int i) { return quint8(a.at(i)); }
inline quint16 word(const Bytes &a, int i) { return byte(a, i) | (byte(a, i + 1) << 8); }
inline quint32 dword(const Bytes &a, int i) { return word(a, i) | (quint32(word(a, i + 2)) << 16); }
inline Bytes hex(const char *s) { return Bytes::fromHex(s); }
inline void require(bool condition, const char *why) {
    if (!condition)
        throw std::runtime_error(why);
}

// SmartLink framing. The device's reply length includes both HID header bytes.
inline Bytes frame(const Bytes &payload, bool reply = false) {
    require(!payload.isEmpty() && payload.size() <= 58, "Invalid payload size");
    Bytes raw;
    raw += char(reply ? 0x21 : 0x12);
    raw += char(payload.size());
    raw += payload;
    quint8 check = 0;
    for (char c : raw)
        check += quint8(c);
    raw += char(check);
    Bytes out(1, char(reply ? 2 : 1));
    out += char(0);
    out += char(0xaa);
    for (char c : raw) {
        out += c;
        if (quint8(c) == 0xaa)
            out += c;
    }
    require(out.size() <= 64, "Frame exceeds one USB report");
    out[1] = char(out.size() - (reply ? 0 : 2));
    return out.leftJustified(64, 0);
}

inline Bytes decode(const Bytes &report) {
    require(report.size() == 64 && byte(report, 0) == 2 && byte(report, 2) == 0xaa, "Invalid USB report");
    const int end = byte(report, 1);
    require(end >= 7 && end <= 64, "Invalid report length");
    Bytes raw;
    for (int i = 3; i < end; ++i) {
        raw += report.at(i);
        if (byte(report, i) == 0xaa)
            require(++i < end && byte(report, i) == 0xaa, "Broken escape sequence");
    }
    require(raw.size() >= 4 && byte(raw, 0) == 0x21 && byte(raw, 1) == raw.size() - 3,
            "Invalid reply address or length");
    quint8 check = 0;
    for (int i = 0; i < raw.size() - 1; ++i)
        check += byte(raw, i);
    require(check == byte(raw, raw.size() - 1), "USB checksum mismatch");
    return raw.mid(2, raw.size() - 3);
}

inline bool validName(const Bytes &s) {
    if (s.isEmpty() || s.size() > 8)
        return false;
    for (char c : s)
        if (!(('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z') || ('0' <= c && c <= '9') || c == '-'))
            return false;
    // The device interprets some name prefixes as factory commands.
    return !s.toUpper().startsWith("RST") && !s.toUpper().startsWith("CUR");
}
enum class Op { Link, Model, Task, Pack, Input, Cells, Rename, Restart };
inline Bytes request(Op op, const Bytes &name = {}) {
    switch (op) {
    case Op::Link:
        return hex("00");
    case Op::Model:
        return hex("e0");
    case Op::Task:
        return hex("de00");
    case Op::Pack:
        return hex("de01");
    case Op::Input:
        return hex("0600"); // A second byte other than 0 starts the factory test.
    case Op::Cells:
        return hex("e4");
    case Op::Rename:
        require(validName(name),
                "Use 1–8 ASCII letters, numbers or hyphens. RST and CUR prefixes are reserved.");
        return hex("c0") + name.leftJustified(8, 0);
    case Op::Restart:
        return hex("fcca");
    }
    throw std::runtime_error("Unknown operation");
}
struct Reading {
    int pack = 0, current = 0, input = 0, sense = 0;
    quint32 elapsed = 0;
    std::array<int, 6> cells{};
    std::optional<int> temperature; // inside the charger in °C, only from the patched Q6nano
    bool snapshotIdle = false;
    // The first Q6 Nano (model Q6nano, other processor) has no live task query. It gives voltages at any
    // time, but current only together with the cells, and no task time.
    bool older = false, hasCurrent = true;
    const char *model() const { return older ? "Q6nano" : "Q6nanoB"; }
    const char *version() const { return older ? "1.1.0.12" : "1.2.0.11"; }
    bool isolated() const {
        return snapshotIdle && pack == 0 && sense < 500 && current == 0 &&
               std::all_of(cells.begin(), cells.end(), [](int mv) { return mv == 0; });
    }
};
inline void parse(Op op, const Bytes &p, Reading &r) {
    switch (op) {
    case Op::Link:
        require(p == hex("0191ee01") || p == hex("0190ee01"), "Unexpected charger handshake");
        r.older = byte(p, 1) == 0x90;
        break;
    case Op::Model:
        require(p.size() == 31 && byte(p, 0) == 0xe1 && p.mid(1, 8) == Bytes(r.model()).leftJustified(8, 0) &&
                    p.mid(17, 4) == hex(r.older ? "0101000c" : "0102000b") &&
                    (r.older || p.mid(21, 8) == Bytes("Q6nanoB\0", 8)),
                "Unsupported device. This app requires Q6nanoB firmware 1.2.0.11 or Q6nano firmware 1.1.0.12.");
        break;
    case Op::Task:
        require(p.size() == 26 && p.startsWith(hex("df00030901")), "Unexpected task reply");
        r.current = qint16(word(p, 10));
        r.sense = word(p, 8);
        r.elapsed = dword(p, 22);
        break;
    case Op::Pack:
        require(p.size() == 26 && p.startsWith(hex("df01030901")), "Unexpected output reply");
        r.pack = word(p, 8);
        break;
    case Op::Input:
        require(p.size() == 12 && byte(p, 0) == 7, "Unexpected input reply");
        r.input = word(p, 6);
        if (r.older) {
            r.pack = word(p, 8);
            r.hasCurrent = false;
        }
        break;
    case Op::Cells:
        require(p.size() == (r.older ? 26 : 28) && p.startsWith(hex("e506")), "Unexpected cell reply");
        r.input = word(p, 2);
        for (int i = 0; i < 6; i++)
            r.cells[i] = word(p, 14 + 2 * i);
        if (r.older) {
            r.pack = word(p, 8);
            r.current = int(dword(p, 4)); // without direction
            r.hasCurrent = true;
        }
        // Current here is absolute. Require both readings to be zero for writes.
        r.snapshotIdle = (dword(p, 4) == 0 && dword(p, 10) == 0 && word(p, 8) == 0);
        break;
    case Op::Rename:
        require(p == hex("c100"), "Name change was not acknowledged");
        break;
    case Op::Restart:
        require(p == hex("fd"), "Restart was not acknowledged");
        break;
    }
}
} // namespace q6
