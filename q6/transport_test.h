#ifdef _WIN32
#include "transport_test_win.h"
#else
// Feed full 64-byte reports through the production read/write loop. No USB access.
#include <sys/socket.h>
namespace q6 {
void testTransport() {
    Panel panel(false, false);
    int pair[2];
    auto attach = [&] {
        require(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, pair) == 0, "socketpair failed");
        panel.usb.fd = pair[0];
        panel.usb.watch();
        panel.linked = panel.busy = true;
        panel.mode = Panel::Mode::Monitor;
        panel.send(Op::Link);
    };
    auto exchange = [&](Bytes expected, Bytes response) {
        char packet[65];
        require(::read(pair[1], packet, 65) == 64 && Bytes(packet, 64) == expected.leftJustified(64, 0),
                "Unexpected outbound USB request");
        require(response.size() == 64 && ::write(pair[1], response.constData(), 64) == 64,
                "Simulated reply failed");
        QCoreApplication::processEvents();
    };
    auto session = [&] {
        attach();
        exchange(hex("0105aa12010013"), hex("020aaa21040191ee01a6").leftJustified(64, 0));
        exchange(hex("0105aa1201e0f3"), frame(demoReply(Op::Model, 0), true));
        panel.poll.stop();
        exchange(hex("0106aa1202de00f2"), frame(demoReply(Op::Task, 0), true));
        exchange(hex("0106aa1202de01f3"), frame(demoReply(Op::Pack, 0), true));
        exchange(hex("0106aa120206001a"), frame(demoReply(Op::Input, 0), true));
        require(panel.ready && !panel.busy && panel.reading.pack == 15700 && panel.reading.input == 19805, "Monitor did not finish");
    };
    auto preflight = [&](Panel::Mode mode, bool connected) {
        panel.begin(mode);
        exchange(hex("0106aa1202de00f2"), frame(hex("df00030901").leftJustified(26, 0), true));
        exchange(hex("0106aa1202de01f3"), frame(hex("df01030901").leftJustified(26, 0), true));
        auto cells = hex("e506").leftJustified(28, 0);
        if (connected)
            cells[15] = 15;
        exchange(hex("0105aa1201e4f7"), frame(cells, true));
    };
    session();
    preflight(Panel::Mode::Restart, true);
    char extra;
    require(panel.linked && !panel.busy && ::read(pair[1], &extra, 1) < 0 && errno == EAGAIN,
            "Battery interlock did not stop write");
    preflight(Panel::Mode::Restart, false);
    exchange(hex("0106aa1202fccada"), frame(hex("fd"), true));
    require(!panel.linked && panel.note->text().startsWith("Restart acknowledged"),
            "Restart response failed");
    ::close(pair[1]);
    session();
    panel.newName = "Q6-B";
    preflight(Panel::Mode::Rename, false);
    exchange(frame(hex("c051362d4200000000")), frame(hex("c100"), true));
    require(!panel.linked && panel.note->text().startsWith("Rename acknowledged"), "Name response failed");
    ::close(pair[1]);
    attach();
    exchange(hex("0105aa12010013"), hex("020aaa21040191ee01a7").leftJustified(64, 0));
    require(!panel.linked && !panel.restart->isEnabled(), "Bad checksum did not disconnect");
    ::close(pair[1]);
    // The first Q6 Nano: voltages with every poll, current and cells with every fifth, never a write
    attach();
    exchange(hex("0105aa12010013"), frame(hex("0190ee01"), true));
    exchange(hex("0105aa1201e0f3"),
             frame(hex("e151366e616e6f000001000001010100000101000c51366e616e6f00000000"), true));
    panel.poll.stop();
    exchange(hex("0106aa120206001a"), frame(hex("0700000000009112a03c0000"), true));
    require(panel.ready && !panel.busy && panel.reading.input == 4753 && panel.reading.pack == 15520 &&
                panel.values[1]->text() == "—" && !panel.restart->isEnabled() && !panel.rename->isEnabled(),
            "Q6nano monitor failed");
    panel.begin(Panel::Mode::Restart);
    require(!panel.busy && ::read(pair[1], &extra, 1) < 0 && errno == EAGAIN, "Q6nano restart was not blocked");
    panel.begin(Panel::Mode::Snapshot);
    exchange(hex("0105aa1201e4f7"), frame(hex("e506204e660800004c3d66080000640f690f5a0f620f00000000"), true));
    require(!panel.busy && panel.reading.current == 2150 && panel.values[1]->text() == "2.150 A",
            "Q6nano snapshot failed");
    for (int i = 1; i <= 10; i++) {
        panel.begin(Panel::Mode::Monitor);
        if (i % 5 == 0)
            exchange(hex("0105aa1201e4f7"),
                     frame(hex("e506204ed00700004c3d66080000640f690f5a0f620f00000000"), true));
        else
            exchange(hex("0106aa120206001a"), frame(hex("0700000000009112a03c0000"), true));
        require(!panel.busy && panel.values[1]->text() == (i < 5 ? "2.150 A" : "2.000 A"),
                "Q6nano live current failed");
    }
    panel.stop("");
    ::close(pair[1]);
    attach();
    ::close(pair[1]);
    QCoreApplication::processEvents();
    require(!panel.linked, "USB disconnect was not detected");
}
} // namespace q6
#endif
