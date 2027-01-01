// Windows part of transport_test.h: a named pipe stands in for the charger. No USB access.
#include <windows.h>
namespace q6 {
struct Pair { // [0] goes to the app (overlapped, like a HID handle), [1] is the simulated charger
    HANDLE app, charger;
    Pair() {
        static int count = 0;
        auto name = QString("\\\\.\\pipe\\q6-test-%1-%2").arg(GetCurrentProcessId()).arg(++count).toStdWString();
        charger = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                   4096, 4096, 0, nullptr);
        app = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                          FILE_FLAG_OVERLAPPED, nullptr);
        require(charger != INVALID_HANDLE_VALUE && app != INVALID_HANDLE_VALUE, "Test pipe failed");
    }
    bool silent() const {
        DWORD n = 0;
        return PeekNamedPipe(charger, nullptr, 0, nullptr, &n, nullptr) && n == 0;
    }
    Bytes read() const {
        char packet[65];
        DWORD n = 0;
        require(!silent(), "No outbound USB request");
        require(ReadFile(charger, packet, 65, &n, nullptr), "Test pipe read failed");
        return Bytes(packet, n);
    }
    bool write(const Bytes &data) const {
        DWORD n = 0;
        return WriteFile(charger, data.constData(), DWORD(data.size()), &n, nullptr) && n == DWORD(data.size());
    }
};
void testTransport() {
    Panel panel(false, false);
    std::unique_ptr<Pair> pair;
    // Windows signals finished I/O from another thread, so wait for it to arrive.
    auto settle = [&](int before) {
        QElapsedTimer t;
        t.start();
        while (panel.usb.handled == before && t.elapsed() < 2000)
            QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents | QEventLoop::ExcludeUserInputEvents, 20);
        require(panel.usb.handled == before + 1, "USB event did not arrive exactly once");
    };
    auto attach = [&] {
        pair = std::make_unique<Pair>();
        panel.usb.attach(pair->app);
        panel.linked = panel.busy = true;
        panel.mode = Panel::Mode::Monitor;
        panel.send(Op::Link);
    };
    auto exchange = [&](Bytes expected, Bytes response) {
        require(pair->read() == expected.leftJustified(64, 0), "Unexpected outbound USB request");
        int before = panel.usb.handled;
        require(response.size() == 64 && pair->write(response), "Simulated reply failed");
        settle(before);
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
    auto unplug = [&] {
        CloseHandle(pair->charger);
        pair.reset();
    };
    session();
    preflight(Panel::Mode::Restart, true);
    require(panel.linked && !panel.busy && pair->silent(), "Battery interlock did not stop write");
    preflight(Panel::Mode::Restart, false);
    exchange(hex("0106aa1202fccada"), frame(hex("fd"), true));
    require(!panel.linked && panel.note->text().startsWith("Restart acknowledged"),
            "Restart response failed");
    unplug();
    session();
    panel.newName = "Q6-B";
    preflight(Panel::Mode::Rename, false);
    exchange(frame(hex("c051362d4200000000")), frame(hex("c100"), true));
    require(!panel.linked && panel.note->text().startsWith("Rename acknowledged"), "Name response failed");
    unplug();
    attach();
    exchange(hex("0105aa12010013"), hex("020aaa21040191ee01a7").leftJustified(64, 0));
    require(!panel.linked && !panel.restart->isEnabled(), "Bad checksum did not disconnect");
    unplug();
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
    require(!panel.busy && pair->silent(), "Q6nano restart was not blocked");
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
    unplug();
    // A report nobody asked for ends the session
    session();
    int before = panel.usb.handled;
    require(pair->write(frame(demoReply(Op::Task, 0), true)), "Simulated report failed");
    settle(before);
    require(!panel.linked, "Unexpected report did not disconnect");
    unplug();
    attach();
    before = panel.usb.handled;
    unplug();
    settle(before);
    require(!panel.linked, "USB disconnect was not detected");
}
} // namespace q6
