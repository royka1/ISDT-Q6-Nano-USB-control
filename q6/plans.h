#pragma once
#include "protocol.h"

namespace q6 {
struct Plan {
    int mode = -1, chemistry = -1, cells = 0, target = 0, current = 0;
    bool operator==(const Plan &) const = default;
    static QString task(int n) {
        return QStringList{"Charge", "Discharge", "Storage", "DC Power"}.value(n, "Other");
    }
    static QString battery(int n) {
        return QStringList{"LiHV", "LiPo", "Li-ion", "LiFe", "Pb", "NiMH/Cd", "ULiHV"}.value(n, "Unknown");
    }
    static QString volts(int n) { return QString::number(n / 1000., 'f', 2) + " V"; }
    static QString amps(int n) { return QString::number(n / 1000., 'f', 1) + " A"; }
    bool dc() const { return mode == 3; }
    QString describe() const {
        if (dc())
            return QString("DC Power   ·   %1 output   ·   %2 limit").arg(volts(target), amps(current));
        return QString("%1   ·   %2   ·   %3S   ·   %4/cell   ·   %5")
            .arg(task(mode), battery(chemistry), QString::number(cells), volts(target), amps(current));
    }
    // Intersect the menu steps with the Q6 Nano manual's battery table.
    // Nickel charging uses a different parameter (delta peak).
    std::pair<int, int> range() const {
        static constexpr int limits[3][6][2] = {
            {{4250, 4350}, {4100, 4200}, {4000, 4100}, {3550, 3650}, {2000, 2400}, {0, 0}},
            {{3400, 3600}, {3300, 3500}, {3200, 3400}, {2900, 3100}, {1900, 1900}, {1100, 1200}},
            {{3650, 4050}, {3600, 4000}, {3500, 3900}, {3100, 3500}, {0, 0}, {0, 0}}};
        if (mode < 0 || mode >= 3 || chemistry < 0 || chemistry >= 6)
            return {0, 0};
        const auto &r = limits[mode][chemistry];
        return {r[0], r[1]};
    }
    bool valid() const {
        if (dc())
            return chemistry == 0 && cells == 0 && target >= 2000 && target <= 30000 && current >= 200 &&
                   current <= 5000 && target % 100 == 0 && current % 100 == 0;
        auto [lo, hi] = range();
        return lo && cells >= 1 && cells <= 6 && target >= lo && target <= hi && target % 10 == 0 &&
               current >= 100 && current <= (mode == 1 ? 1000 : 8000) && current % 100 == 0;
    }
    // The charger's own full-charge defaults sit 5 mV above a menu step.
    Plan rounded() const {
        Plan p = *this;
        p.target -= dc() ? 0 : p.target % 10;
        return p;
    }
};

// Requests to the USB extension, version 2. See extension/README.md.
enum class Act { Status, Set, Confirm, Off, Meter }; // Meter: Q6nano only
inline Bytes command(Act act, int seq = 0, const Plan &p = {0, 0}, bool on = false) {
    Bytes b = hex("b6513602");
    for (int v : {int(act), seq, p.mode, p.chemistry, p.cells, int(on), p.current & 255, p.current >> 8,
                  p.target & 255, p.target >> 8})
        b += char(v);
    return b;
}
inline Bytes programTable(int chemistry) {
    auto b = command(Act::Status);
    b[4] = char(0x40 + chemistry);
    return b;
}
// The Q6nano's stock query for the current has no direction and stops a playing tone. Its patch has a better one.
inline void parseMeter(const Bytes &p, Reading &r) {
    require(p.size() == 14 && p.startsWith(hex("b751360204")), "Unexpected measurements.");
    r.input = word(p, 5);
    r.pack = word(p, 7);
    r.current = int(dword(p, 9));
    r.temperature = qint8(byte(p, 13));
    r.hasCurrent = true;
}

struct Status {
    enum Result { None, Waiting, Done, Invalid, Busy, Screen, Changed, Expired };
    int seq = 0, result = 0, page = 0, sub = 0, running = 0, wanted = 0, found = 0;
    bool dcOn = false, leave = false, noLead = false, smart = false, moving = false;
    Plan task, dc;
    static Status parse(const Bytes &p, Act act) {
        require(p.size() == 29 && p.startsWith(hex("b7513602")) && byte(p, 4) == int(act) && byte(p, 6) <= Expired,
                "Unexpected extension reply.");
        Status s;
        s.seq = byte(p, 5);
        s.result = byte(p, 6);
        s.page = byte(p, 7);
        s.sub = byte(p, 8);
        s.running = byte(p, 9);
        s.wanted = byte(p, 10);
        s.task = {byte(p, 11), byte(p, 12), byte(p, 13), word(p, 16), word(p, 14)};
        if (s.task.dc()) // the last battery type and cell count stay behind here
            s.task.chemistry = s.task.cells = 0;
        s.dcOn = byte(p, 18);
        s.dc = {3, 0, 0, word(p, 21), word(p, 19)};
        s.leave = byte(p, 23);
        s.noLead = byte(p, 25);
        s.smart = byte(p, 26);
        s.found = byte(p, 27);
        s.moving = byte(p, 28);
        return s;
    }
    // The charger asks before it starts a lithium task without a balance lead.
    bool question() const { return wanted == 2 && page == 17 && sub == 0; }
    bool supply() const { return running && task.mode == 3; }
    bool active() const { return running || dcOn || wanted; }
    // The charger marks these four task states with a check mark.
    bool finished() const { return running == 6 || running == 11 || running == 13 || running == 17; }
    QString error() const {
        if (page == 3)
            return sub == 3 ? "Input voltage is too high." : "Battery polarity is reversed.";
        if (page != 18)
            return {};
        switch (sub) {
        case 1:
            return "Abnormal balance port connection.";
        case 2:
            return "Wrong battery chemistry.";
        case 3:
        case 23:
            return "Low battery voltage.";
        case 4:
            return "Battery polarity is reversed.";
        case 5:
        case 6:
        case 25:
            return "The charger does not support this operation. For DC Power, unplug the balance lead.";
        case 7:
            return "Abnormal cell voltage.";
        case 8:
            return "Input voltage is too low.";
        case 9:
            return "Input voltage is too high.";
        case 10:
            return "Output overcurrent protection.";
        case 11:
            return "Output overvoltage protection.";
        case 12:
            return "Abnormal input voltage.";
        case 13:
        case 21:
        case 22:
            return "Overheating protection.";
        case 14:
            return "Task time limit reached.";
        case 15:
            return "Unknown error.";
        case 27:
            return "Plug in the balance lead.";
        default:
            return "Abnormal battery connection.";
        }
    }
    QString describe() const {
        if (!error().isEmpty())
            return "Charger error: " + error();
        if (question())
            return "The charger asks to start without a balance lead";
        if (supply())
            return QString("Output ON   ·   %1   ·   %2 limit%3")
                .arg(Plan::volts(task.target), Plan::amps(task.current), moving ? "   ·   changing" : "");
        if (running)
            return Plan::task(task.mode) + (finished() ? " finished   ·   " : " running   ·   ") + Plan::battery(task.chemistry) +
                   QString("   ·   %1S   ·   ").arg(task.cells) + Plan::amps(task.current);
        return "Output off";
    }
};
} // namespace q6
