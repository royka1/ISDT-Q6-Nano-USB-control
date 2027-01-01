#pragma once
// Windows version of the USB link: native HID calls, no driver and no library needed.
// The Win32 headers stay in usb_win.cpp, their macros clash with names used here.
#include "protocol.h"
#include <functional>
#include <memory>

namespace q6 {
class Usb : public QObject {
    friend void testTransport();
    struct Io;
    std::unique_ptr<Io> io;
    QTimer timeout;
    bool pending = false;
    int handled = 0; // reports and errors seen so far, for the tests
    void attach(void *handle);
    void readReport();

  public:
    std::function<void(QString)> fail;
    std::function<void(Bytes)> reply;
    Usb();
    ~Usb() override;
    void close();
    QString open();
    void send(const Bytes &report);
};
} // namespace q6
