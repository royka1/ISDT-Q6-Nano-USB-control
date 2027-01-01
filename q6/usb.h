#pragma once
#include "protocol.h"
#ifdef _WIN32
#include "usb_win.h"
#else
#include <linux/hidraw.h>
#include <sys/ioctl.h>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>

namespace q6 {
class Usb : public QObject {
    friend void testTransport();
    int fd = -1;
    void watch() {
        reader = new QSocketNotifier(fd, QSocketNotifier::Read, this);
        connect(reader, &QSocketNotifier::activated, this, [this] { readReport(); });
    }
    QSocketNotifier *reader = nullptr;
    QTimer timeout;
    bool pending = false;
    void readReport() {
        char buf[65];
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n < 0 && (errno == EAGAIN || errno == EINTR))
            return;
        if (n <= 0) {
            fail("Charger disconnected. Check USB and reconnect.");
            return;
        }
        if (!pending) {
            fail("Unexpected USB traffic. Close other charger tools and reconnect.");
            return;
        }
        timeout.stop();
        pending = false;
        reply(Bytes(buf, n));
    }

  public:
    std::function<void(QString)> fail;
    std::function<void(Bytes)> reply;
    Usb() {
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this,
                [this] { fail("No USB reply within 2 seconds. Check the charger and reconnect."); });
    }
    ~Usb() override { close(); }
    void close() {
        timeout.stop();
        pending = false;
        if (reader) {
            reader->setEnabled(false);
            reader->deleteLater();
            reader = nullptr;
        }
        if (fd >= 0)
            ::close(fd);
        fd = -1;
    }
    QString open() {
        close();
        QDir dir("/sys/class/hidraw");
        QStringList found;
        for (const auto &n : dir.entryList({"hidraw*"}, QDir::Dirs)) {
            QFile f(dir.filePath(n + "/device/uevent"));
            if (f.open(QIODevice::ReadOnly) &&
                f.readAll().split('\n').contains("HID_ID=0003:000028E9:0000028A"))
                found << "/dev/" + n;
        }
        require(!found.empty(), "No charger detected. Connect the Q6 Nano with a USB data cable.");
        require(found.size() == 1, "Multiple compatible USB devices. Connect only one charger.");
        fd = ::open(QFile::encodeName(found.first()).constData(),
                    O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0)
            throw std::runtime_error((found.first() + " — " + QString::fromLocal8Bit(strerror(errno)) +
                                      ". Check desktop USB access.")
                                         .toStdString());
        require(flock(fd, LOCK_EX | LOCK_NB) == 0, "Charger is already in use.");
        hidraw_devinfo info{};
        require(ioctl(fd, HIDIOCGRAWINFO, &info) == 0 && info.bustype == 3 &&
                    quint16(info.vendor) == 0x28e9 && quint16(info.product) == 0x028a,
                "USB device changed");
        hidraw_report_descriptor desc{};
        int size = 0;
        require(ioctl(fd, HIDIOCGRDESCSIZE, &size) == 0 && size > 0 && size <= HID_MAX_DESCRIPTOR_SIZE,
                "Invalid HID descriptor size");
        desc.size = size;
        require(ioctl(fd, HIDIOCGRDESC, &desc) == 0 && desc.size == 35 &&
                    Bytes(reinterpret_cast<char *>(desc.value), 35) ==
                        hex("05010900a10185010901150025ff7508953f918285020902150025ff7508953f8182c0"),
                "USB report layout does not match the Q6 Nano B.");
        watch();
        return found.first();
    }
    void send(const Bytes &report) {
        require(!pending && fd >= 0 && report.size() == 64, "USB link not ready");
        require(::write(fd, report.constData(), 64) == 64, "USB write failed. Check USB and reconnect.");
        pending = true;
        timeout.start(2000);
    }
};
} // namespace q6
#endif
