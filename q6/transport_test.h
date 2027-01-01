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
    attach();
    ::close(pair[1]);
    QCoreApplication::processEvents();
    require(!panel.linked, "USB disconnect was not detected");
}
} // namespace q6
#endif
