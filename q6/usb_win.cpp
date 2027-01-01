#include "usb_win.h"
#include <QWinEventNotifier>
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <vector>

namespace q6 {
static QString problem(DWORD code) { return qt_error_string(int(code)); }

// One overlapped read is always outstanding, so an unplugged charger is noticed at once.
struct Usb::Io {
    HANDLE device, readable = CreateEventW(nullptr, TRUE, FALSE, nullptr),
                   written = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED in{}, out{};
    char buffer[64];
    DWORD broken = 0; // why the last read could not be started
    QWinEventNotifier *notifier = nullptr;

    explicit Io(HANDLE h) : device(h) {}
    ~Io() {
        if (notifier) {
            notifier->setEnabled(false);
            notifier->deleteLater(); // may be the one calling us
        }
        // The driver owns the buffer until the cancelled read has really ended.
        DWORD n = 0;
        if (!broken && (CancelIoEx(device, &in) || GetLastError() != ERROR_NOT_FOUND))
            GetOverlappedResult(device, &in, &n, TRUE);
        CloseHandle(device);
        CloseHandle(readable);
        CloseHandle(written);
    }
    void startRead() {
        in = {};
        in.hEvent = readable;
        broken = 0;
        if (!ReadFile(device, buffer, sizeof(buffer), nullptr, &in) && GetLastError() != ERROR_IO_PENDING) {
            broken = GetLastError();
            SetEvent(readable); // report it from the event loop, after the current reply
        }
    }
};

Usb::Usb() {
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this,
            [this] { fail("No USB reply within 2 seconds. Check the charger and reconnect."); });
}
Usb::~Usb() { close(); }

void Usb::close() {
    timeout.stop();
    pending = false;
    io.reset();
}

void Usb::attach(void *handle) {
    io = std::make_unique<Io>(handle);
    io->startRead();
    io->notifier = new QWinEventNotifier(io->readable, this);
    connect(io->notifier, &QWinEventNotifier::activated, this, [this] { readReport(); });
}

void Usb::readReport() {
    if (!io)
        return;
    DWORD n = 0;
    if (io->broken || !GetOverlappedResult(io->device, &io->in, &n, FALSE)) {
        if (!io->broken && GetLastError() == ERROR_IO_INCOMPLETE)
            return;
        io->broken = io->broken ? io->broken : GetLastError();
        ++handled;
        fail("Charger disconnected. Check USB and reconnect.");
        return;
    }
    Bytes report(io->buffer, n);
    ++handled;
    if (!pending) {
        fail("Unexpected USB traffic. Close other charger tools and reconnect.");
        return;
    }
    timeout.stop();
    pending = false;
    io->startRead();
    reply(report); // may close the link
}

// Interface paths of connected chargers.
static std::vector<std::wstring> chargers() {
    std::vector<std::wstring> found;
    GUID hid;
    HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    require(set != INVALID_HANDLE_VALUE, "Windows did not list the HID devices.");
    SP_DEVICE_INTERFACE_DATA item{};
    item.cbSize = sizeof(item);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &item); ++i) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<DWORD> space(size / sizeof(DWORD) + 1);
        auto detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(space.data());
        detail->cbSize = sizeof(*detail);
        if (SetupDiGetDeviceInterfaceDetailW(set, &item, detail, size, nullptr, nullptr) &&
            QString::fromWCharArray(detail->DevicePath).contains("hid#vid_28e9&pid_028a", Qt::CaseInsensitive))
            found.push_back(detail->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

QString Usb::open() {
    close();
    auto found = chargers();
    require(!found.empty(), "No charger detected. Connect the Q6 Nano with a USB data cable.");
    require(found.size() == 1, "Multiple compatible USB devices. Connect only one charger.");
    // Share mode 0: nobody else may talk to the charger meanwhile.
    HANDLE h = CreateFileW(found.front().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        require(code != ERROR_SHARING_VIOLATION, "Charger is already in use. Close ISD Go and other charger tools.");
        throw std::runtime_error(("Cannot open the charger. " + problem(code)).toStdString());
    }
    try {
        HIDD_ATTRIBUTES info{};
        info.Size = sizeof(info);
        require(HidD_GetAttributes(h, &info) && info.VendorID == 0x28e9 && info.ProductID == 0x028a,
                "USB device changed");
        PHIDP_PREPARSED_DATA parsed = nullptr;
        require(HidD_GetPreparsedData(h, &parsed), "USB report layout is not readable.");
        HIDP_CAPS caps{};
        bool ok = HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS;
        HidD_FreePreparsedData(parsed);
        // Windows does not hand out the raw descriptor. These are the parts it exposes.
        require(ok && caps.UsagePage == 1 && caps.Usage == 0 && caps.InputReportByteLength == 64 &&
                    caps.OutputReportByteLength == 64 && caps.FeatureReportByteLength == 0,
                "USB report layout does not match the Q6 Nano B.");
    } catch (...) {
        CloseHandle(h);
        throw;
    }
    attach(h);
    return "Windows HID";
}

void Usb::send(const Bytes &report) {
    require(!pending && io && report.size() == 64, "USB link not ready");
    io->out = {};
    io->out.hEvent = io->written;
    DWORD n = 0;
    bool ok = WriteFile(io->device, report.constData(), 64, nullptr, &io->out) || GetLastError() == ERROR_IO_PENDING;
    if (ok && WaitForSingleObject(io->written, 1000) != WAIT_OBJECT_0)
        CancelIoEx(io->device, &io->out);
    ok = ok && GetOverlappedResult(io->device, &io->out, &n, TRUE) && n == 64;
    require(ok, "USB write failed. Check USB and reconnect.");
    pending = true;
    timeout.start(2000);
}
} // namespace q6
