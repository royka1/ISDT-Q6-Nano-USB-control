#include "usb.h"
#include <QtWidgets>
#include "program.h"
#include <cmath>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace q6;
static QString volts(int mv) { return QString::number(mv / 1000., 'f', 3); }
static QString clockText(quint32 s) {
    return QString("%1:%2:%3")
        .arg(s / 3600, 2, 10, QChar('0'))
        .arg(s / 60 % 60, 2, 10, QChar('0'))
        .arg(s % 60, 2, 10, QChar('0'));
}
struct Sample {
    QDateTime at;
    Reading data;
    bool snapshot;
};

class Plot : public QWidget {
  public:
    QVector<Sample> samples;
    int channel = 0;
    Plot() {
        setMinimumSize(310, 158);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    void paintEvent(QPaintEvent *) override {
        auto samples = this->samples;
        if (channel) // readings without a current must not show up as zero
            samples.removeIf([](const Sample &s) { return !s.data.hasCurrent; });
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF area(56, 15, width() - 72, height() - 45);
        QFont font("Roboto");
        font.setPixelSize(12);
        p.setFont(font);
        auto val = [this](const Reading &r) { return (channel ? r.current : r.pack) / 1000.; };
        double hi = 0, lo = 0;
        qint64 end = samples.empty() ? 0 : samples.last().at.toMSecsSinceEpoch();
        if (!samples.empty()) {
            lo = hi = val(samples.last().data);
            for (auto it = samples.crbegin();
                 it != samples.crend() && it->at.toMSecsSinceEpoch() >= end - 120000; ++it) {
                double y = val(it->data);
                lo = qMin(lo, y);
                hi = qMax(hi, y);
            }
        }
        double pad = qMax(.05, (hi - lo) * .15);
        hi = std::ceil((hi + pad) * 100) / 100;
        lo = std::floor((lo - pad) * 100) / 100;
        if (!channel)
            lo = qMax(0., lo);
        for (int i = 0; i < 5; i++) {
            double y = area.top() + i * area.height() / 4.;
            p.setPen(QColor("#dde7e6"));
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            p.setPen(QColor("#627877"));
            if (!samples.empty())
                p.drawText(QRectF(0, y - 9, 48, 18), Qt::AlignVCenter | Qt::AlignRight,
                           QString::number(hi - i * (hi - lo) / 4., 'f', hi - lo < .25 ? 3 : 2));
            p.drawText(QRectF(area.left() + i * area.width() / 4. - 22, area.bottom() + 6, 44, 18),
                       Qt::AlignCenter, i == 4 ? "0 s" : QString("−%1 s").arg(120 - 30 * i));
        }
        if (samples.empty()) {
            p.setPen(QColor("#567371"));
            p.drawText(area, Qt::AlignCenter, "Waiting for USB readings");
            return;
        }
        QPainterPath path;
        // The Q6nano gives its current only every few seconds. Do not take that for a gap.
        const int gap = channel && samples.last().data.older ? 7500 : 3500;
        for (int i = qMax(0, int(samples.size()) - 260); i < samples.size(); i++) {
            const auto &s = samples[i];
            qint64 age = end - s.at.toMSecsSinceEpoch();
            if (age > 120000)
                continue;
            QPointF pt(area.right() - age / 120000. * area.width(),
                       area.bottom() - (val(s.data) - lo) / (hi - lo) * area.height());
            if (!path.elementCount() || samples[i - 1].at.msecsTo(s.at) > gap)
                path.moveTo(pt);
            else
                path.lineTo(pt);
        }
        QColor ink(channel ? "#3d64cc" : "#008876");
        p.setPen(QPen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setBrush(ink);
        p.drawEllipse(path.currentPosition(), 3.5, 3.5);
    }
};

static QLabel *label(QString text, QString role = "") {
    auto l = new QLabel(text);
    l->setObjectName(role);
    l->setTextFormat(Qt::PlainText);
    return l;
}
static QVBoxLayout *card(QBoxLayout *parent, int stretch = 1) {
    auto frame = new QFrame;
    frame->setObjectName("card");
    auto box = new QVBoxLayout(frame);
    box->setContentsMargins(19, 16, 19, 16);
    box->setSpacing(8);
    parent->addWidget(frame, stretch);
    return box;
}
static QPushButton *button(QString title, QString role = "") {
    auto b = new QPushButton(title);
    b->setObjectName(role);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}
static Bytes demoReply(Op op, int tick) {
    Bytes p;
    auto put = [&](int i, quint16 v) { qToLittleEndian(v, p.data() + i); };
    int mv = 15700 + tick % 240 + qRound(12 * std::sin(tick / 5.));
    switch (op) {
    case Op::Link:
        return hex("0191ee01");
    case Op::Model:
        return hex("e1") + Bytes("Q6nanoB\0", 8) + Bytes(8, 0) + hex("0102000b") + Bytes("Q6nanoB\0", 8) +
               Bytes(2, 0);
    case Op::Pack:
        p = hex("df01030901").leftJustified(26, 0);
        put(8, mv);
        break;
    case Op::Task:
        p = hex("df00030901").leftJustified(26, 0);
        put(8, mv);
        put(10, 2150 + qRound(28 * std::sin(tick * .33)));
        put(22, tick + 600);
        break;
    case Op::Input:
        p = hex("07").leftJustified(12, 0);
        put(6, 19805);
        put(8, mv);
        break;
    case Op::Cells:
        p = hex("e506").leftJustified(28, 0);
        put(2, 19805);
        put(4, 2150);
        put(8, mv);
        put(10, 2150);
        for (int i = 0; i < 4; i++)
            put(14 + i * 2, mv / 4 + std::array<int, 4>{-3, 1, 6, -4}[i]);
        break;
    default:
        throw std::runtime_error("Device actions are disabled in demo mode");
    }
    return p;
}

namespace q6 {
void testTransport();
}
class Panel : public QWidget {
    friend void q6::testTransport();
    Usb usb;
    QTimer poll;
    bool demo = false, cli = false, linked = false, ready = false, busy = false, paused = false,
         confirming = false;
    int tick = 0;
    static constexpr int cellEvery = 5; // seconds, Q6nano only
    int cellWait = 0;                   // polls until that model's next cell reading
    quint64 generation = 0;
    Op waiting = Op::Link;
    enum class Mode { Monitor, Snapshot, Rename, Restart } mode = Mode::Monitor;
    Reading reading;
    Bytes newName;
    QString dev;
    QLabel *status, *note, *port, *sampleCount, *snapshotAt, *spread;
    QLabel *values[5], *cells[6];
    QProgressBar *bars[6];
    QPushButton *link, *pause, *snapshot, *rename, *restart, *save;
    Plot *plot;
    QPointer<Program> programLab, controls;
    void layoutUi() {
        setWindowTitle(demo ? "Q6 Control  /  Demo" : "Q6 Control");
        resize(995, 675);
        setObjectName("window");
        setStyleSheet(R"(
        QWidget {font: 14px "Roboto"; color:#193638;}
        #window {background:#f1f5f4;}
        #head {background:#122e31;}
        #title {font-size:23px;font-weight:700;color:white;}
        #subtitle {font-size:13px;color:#accac8;}
        #tag {color:#b6eddd; font-weight:600; padding:6px;}
        #card {background:white;border:1px solid #dce5e4;border-radius:12px;}
        #section {font-weight:600;font-size:17px;}
        #muted {color:#57706f;font-size:13px;}
        #metric {font-size:30px;font-weight:600;}
        #small {font-size:15px;font-weight:600;}
        #notice {color:#375957;font-size:13px;}
        QPushButton, QComboBox {background:white;border:1px solid #c8d8d5;border-radius:7px;padding:8px 13px;font-weight:500;min-height:16px;}
        QPushButton:hover, QComboBox:hover {background:#e5f4ee;border:1px solid #80b6ac;}
        QPushButton:pressed {background:#b6e2d6;}
        QPushButton:disabled {background:#f3f6f5;color:#879896;border-color:#e3e9e7;}
        QPushButton#connect {background:#a0f3ce;border:none;color:#113e36;padding:10px 20px;font-weight:600;}
        QPushButton#connect:hover {background:#bcffde;}
        QPushButton#action:enabled {background:#087667;border:1px solid #087667;color:white;}
        QPushButton#action:hover {background:#075a51;}
        QProgressBar {background:#eaf1ef;border:none;border-radius:4px;}
        QProgressBar::chunk {background:#26a58c;border-radius:4px;}
        QComboBox {padding:5px 10px;}
        QComboBox::drop-down {width:17px;border:none;}
        QComboBox QAbstractItemView {background:white;color:#193638;selection-background-color:#d6eee7;selection-color:#193638;}
        QToolTip {background:#122e31;color:white;padding:5px;}
        QMessageBox, QInputDialog, QLineEdit {background:white;color:#193638;}
        )");
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        auto head = new QFrame;
        head->setObjectName("head");
        auto h = new QHBoxLayout(head);
        h->setContentsMargins(24, 18, 24, 18);
        auto logo = new QLabel;
        QPixmap pm(88, 88);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#a0f3ce"));
            p.drawRoundedRect(0, 0, 88, 88, 22, 22);
            p.setBrush(QColor("#122e31"));
            p.drawPolygon(QPolygon{{50, 10}, {20, 50}, {41, 50}, {36, 78}, {68, 36}, {47, 36}});
        }
        pm.setDevicePixelRatio(2);
        logo->setPixmap(pm);
        setWindowIcon(QIcon(pm));
        h->addWidget(logo);
        h->addSpacing(7);
        auto title = new QVBoxLayout;
        title->setSpacing(1);
        title->addWidget(label("Q6 Control", "title"));
        title->addWidget(port = label("ISDT Q6 Nano B    /    USB HID", "subtitle"));
        h->addLayout(title);
        h->addStretch();
        h->addWidget(status = label("", "tag"));
        h->addSpacing(8);
        auto control = button("Control");
        control->setToolTip("Set voltage and current, start tasks and turn the output on or off over USB");
        control->setEnabled(!demo);
        h->addWidget(control);
        connect(control, &QPushButton::clicked, this, [this] {
            if (busy && (mode == Mode::Rename || mode == Mode::Restart))
                return;
            if (!controls) { // Only one window at a time can use the USB link
                if (linked)
                    stop("Monitoring is off while the control window uses USB. Close it, then select Connect.");
                controls = new Program(false, false);
                controls->setAttribute(Qt::WA_DeleteOnClose);
            }
            controls->showNormal();
            controls->raise();
            controls->activateWindow();
        });
        auto programs = button("Program lab");
        programs->setToolTip("Edit presets and simulate Start offline. No USB control.");
        h->addWidget(programs);
        connect(programs, &QPushButton::clicked, this, [this] {
            if (!programLab) {
                programLab = new Program(true, false);
                programLab->setAttribute(Qt::WA_DeleteOnClose);
            }
            programLab->showNormal();
            programLab->raise();
            programLab->activateWindow();
        });
        h->addWidget(link = button("Connect", "connect"));
        root->addWidget(head);
        auto body = new QVBoxLayout;
        body->setContentsMargins(22, 18, 22, 15);
        body->setSpacing(14);
        root->addLayout(body, 1);
        auto row = new QHBoxLayout;
        row->setSpacing(13);
        body->addLayout(row);
        QStringList names = {"Output voltage", "Signed current", "Output power", "Input voltage", "Task time"};
        for (int i = 0; i < 5; i++) {
            auto box = card(row);
            box->addWidget(label(names[i], "muted"));
            box->addWidget(values[i] = label("—", "metric"));
        }
        auto mid = new QHBoxLayout;
        mid->setSpacing(14);
        body->addLayout(mid, 1);
        auto c = card(mid, 58);
        auto toolbar = new QHBoxLayout;
        toolbar->addWidget(label("Live readings", "section"));
        toolbar->addStretch();
        auto channel = new QComboBox;
        channel->addItems({"Voltage (V)", "Current (A)"});
        toolbar->addWidget(channel);
        toolbar->addWidget(pause = button("Pause"));
        c->addLayout(toolbar);
        c->addWidget(plot = new Plot, 1);
        connect(channel, &QComboBox::currentIndexChanged, this, [this](int n) {
            plot->channel = n;
            plot->update();
        });
        auto row2 = new QHBoxLayout;
        row2->addWidget(sampleCount = label("No samples", "muted"));
        row2->addStretch();
        row2->addWidget(save = button("Export CSV"));
        c->addLayout(row2);
        auto b = card(mid, 42);
        auto top = new QHBoxLayout;
        top->addWidget(label("Cell snapshot", "section"));
        top->addStretch();
        top->addWidget(snapshot = button("Read cells", "action"));
        snapshot->setToolTip("Read the six balance channels now.");
        b->addLayout(top);
        for (int i = 0; i < 6; i++) {
            auto line = new QHBoxLayout;
            line->addWidget(label(QString("C%1").arg(i + 1), "muted"));
            line->addSpacing(6);
            bars[i] = new QProgressBar;
            bars[i]->setRange(0, 5000);
            bars[i]->setTextVisible(false);
            bars[i]->setFixedHeight(8);
            line->addWidget(bars[i], 1);
            cells[i] = label("—", "small");
            cells[i]->setFixedWidth(76);
            cells[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(cells[i]);
            b->addLayout(line, 1);
        }
        b->addWidget(spread = label("Cell spread  —", "small"));
        b->addWidget(snapshotAt = label("", "muted"));
        auto settings = new QHBoxLayout;
        body->addLayout(settings);
        auto controls = card(settings);
        auto line = new QHBoxLayout;
        auto txt = new QVBoxLayout;
        txt->addWidget(label("Device controls", "section"));
        auto tip = label("Disconnect the battery and load first. Both actions restart the charger.", "muted");
        tip->setWordWrap(true);
        txt->addWidget(tip);
        line->addLayout(txt, 1);
        line->addWidget(rename = button("Rename…"));
        line->addWidget(restart = button("Restart…"));
        controls->addLayout(line);
        body->addWidget(note = label("", "notice"));
        note->setWordWrap(true);
        note->setMinimumHeight(32);
        connect(link, &QPushButton::clicked, this, [this] {
            if (linked)
                stop("USB disconnected. Charging tasks remain under front-panel control.");
            else if (plot->samples.empty() ||
                     QMessageBox::question(
                         this, "Start new session",
                         "Connecting starts a new graph and clears the previous session. Continue?",
                         QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
                start();
        });
        connect(pause, &QPushButton::clicked, this, [this] {
            paused = !paused;
            updateUi();
            if (!paused)
                begin(Mode::Monitor);
        });
        connect(snapshot, &QPushButton::clicked, this, [this] { begin(Mode::Snapshot); });
        connect(restart, &QPushButton::clicked, this, [this] { action(Mode::Restart); });
        connect(rename, &QPushButton::clicked, this, [this] { action(Mode::Rename); });
        connect(save, &QPushButton::clicked, this, [this] {
            auto path = QFileDialog::getSaveFileName(this, "Export readings",
                                                     demo ? "q6-demo.csv" : "q6-session.csv", "CSV (*.csv)");
            if (!path.isEmpty())
                exportData(path);
        });
    }
    void updateUi() {
        bool can = linked && ready && !busy && !confirming;
        link->setText(linked ? "Disconnect" : "Connect");
        link->setEnabled(!confirming && !(busy && (mode == Mode::Rename || mode == Mode::Restart)));
        status->setText((demo ? QString("DEMO   •   ") : QString()) + (!linked  ? "Offline"
                                                                       : !ready ? "Connecting…"
                                                                       : paused ? "Paused"
                                                                                : "●   Connected"));
        port->setText(QString("ISDT Q6 Nano%1    /    ").arg(ready && reading.older ? "" : " B") +
                      (ready ? QString("v%1    /    ").arg(reading.version()) + dev : "USB HID"));
        pause->setText(paused ? "Resume" : "Pause");
        pause->setEnabled(can);
        snapshot->setEnabled(can);
        save->setEnabled(!plot->samples.empty() && !confirming);
        rename->setEnabled(can && !demo && !reading.older);
        restart->setEnabled(can && !demo && !reading.older);
        sampleCount->setText(QString("%1 samples   ·   2 min view").arg(plot->samples.size()));
    }
    void clearValues() {
        for (auto v : values)
            v->setText("—");
        for (int i = 0; i < 6; i++) {
            cells[i]->setText("—");
            bars[i]->setValue(0);
        }
        snapshotAt->setText("No cell reading yet");
        spread->setText("Cell spread  —");
    }
    void record(bool snap, QDateTime now) {
        values[0]->setText(volts(reading.pack) + " V");
        if (reading.hasCurrent) { // otherwise the last current stays until the next one arrives
            values[1]->setText(volts(reading.current) + " A");
            values[2]->setText(
                QString::number(std::abs(reading.pack * double(reading.current)) / 1e6, 'f', 2) + " W");
        }
        values[3]->setText(volts(reading.input) + " V");
        values[4]->setText(reading.older ? "—" : clockText(reading.elapsed));
        if (snap) {
            int mn = 65536, mx = 0, count = 0;
            for (int i = 0; i < 6; i++) {
                int v = reading.cells[i];
                if (v) {
                    mn = qMin(v, mn);
                    mx = qMax(v, mx);
                    count++;
                }
                cells[i]->setText(v ? volts(v) + " V" : "—");
                bars[i]->setValue(qMin(v, 5000));
            }
            spread->setText("Cell spread  " + (count > 1 ? QString::number(mx - mn) + " mV" : "—"));
            snapshotAt->setText("Read at " + now.toString("HH:mm:ss") + "   ·   " + QString::number(count) +
                                " active taps");
        }
        if (plot->samples.size() >= 86400)
            plot->samples.removeFirst();
        plot->samples.append({now, reading, snap});
        plot->update();
    }
    void exportData(QString path) {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            note->setText(f.errorString());
            return;
        }
        QTextStream out(&f);
        out << "timestamp,source,output_mV,current_mA,power_W,task_seconds,input_mV,C1_mV,C2_mV,C3_mV,C4_mV,"
               "C5_mV,C6_mV\n";
        for (const auto &s : plot->samples) {
            const auto &r = s.data;
            out << s.at.toUTC().toString(Qt::ISODateWithMs) << ',' << (demo ? "demo" : "usb") << ',' << r.pack
                << ',' << (r.hasCurrent ? QString::number(r.current) : QString()) << ','
                << (r.hasCurrent ? QString::number(std::abs(r.pack * double(r.current)) / 1e6, 'f', 4) : QString())
                << ',' << (r.older ? QString() : QString::number(r.elapsed)) << ',' << r.input;
            if (s.snapshot)
                for (auto v : r.cells)
                    out << ',' << v;
            else
                out << ",,,,,,";
            out << '\n';
        }
        out.flush();
        if (out.status() != QTextStream::Ok || !f.commit())
            note->setText("Could not save CSV. " + f.errorString());
        else
            note->setText("Saved " + path);
    }
    void stop(QString reason, int code = 1) {
        ++generation;
        poll.stop();
        usb.close();
        linked = ready = busy = paused = false;
        clearValues();
        updateUi();
        note->setText(reason);
        if (cli) {
            std::cerr << reason.toStdString() << "\n";
            QCoreApplication::exit(code);
        }
    }
    void send(Op op) {
        waiting = op;
        try {
            auto report = frame(request(op, newName));
            if (demo) {
                QTimer::singleShot(12, this, [this, op, g = generation] {
                    if (linked && g == generation)
                        receive(frame(demoReply(op, tick), true));
                });
            } else
                usb.send(report);
        } catch (const std::exception &e) {
            stop(e.what());
        }
    }
    void begin(Mode m) {
        if (!linked || !ready || busy || confirming)
            return;
        if (reading.older && m != Mode::Monitor && m != Mode::Snapshot)
            return; // read-only on this model
        if (reading.older && (m == Mode::Snapshot || --cellWait <= 0)) {
            m = Mode::Snapshot; // this reply holds the voltages as well
            cellWait = cellEvery;
        }
        busy = true;
        mode = m;
        const bool older = reading.older;
        reading = {};
        reading.older = older;
        ++tick;
        updateUi();
        if (older)
            send(m == Mode::Monitor ? Op::Input : Op::Cells);
        else
            send(Op::Task);
    }
    void receive(const Bytes &packet) {
        try {
            auto p = decode(packet);
            parse(waiting, p, reading);
            switch (waiting) {
            case Op::Link:
                send(Op::Model);
                return;
            case Op::Model:
                ready = true;
                busy = false;
                cellWait = 2; // voltages first, then the cells
                note->setText(demo ? "Simulated data only. USB is disabled."
                              : reading.older
                                  ? QString("Q6nano: current and cells refresh every %1 seconds. Control needs the "
                                            "modified firmware for this model.")
                                        .arg(cellEvery)
                                   : "Set charging tasks on the charger. Pause stops polling only. Verify "
                                     "readings on the charger.");
                if (!cli)
                    poll.start(1000);
                begin(demo ? Mode::Snapshot : Mode::Monitor);
                return;
            case Op::Task:
                send(Op::Pack);
                return;
            case Op::Pack:
                send(mode == Mode::Monitor ? Op::Input : Op::Cells);
                return;
            case Op::Input:
                break;
            case Op::Cells:
                if (mode == Mode::Restart || mode == Mode::Rename) {
                    if (reading.isolated()) {
                        send(mode == Mode::Restart ? Op::Restart : Op::Rename);
                        return;
                    }
                    note->setText("Action blocked. Output, current or cell readings indicate a connected "
                                  "pack or load.");
                }
                break;
            case Op::Rename:
                stop("Rename acknowledged. Reconnect after restart. The USB model ID stays Q6nanoB.", 0);
                return;
            case Op::Restart:
                stop("Restart acknowledged. Reconnect after the charger boots.", 0);
                return;
            }
            record(mode != Mode::Monitor, QDateTime::currentDateTime());
            busy = false;
            updateUi();
            if (cli) {
                std::cout << reading.model() << " " << reading.version() << "   " << reading.pack << " mV   ";
                if (!reading.older)
                    std::cout << reading.current << " mA   " << reading.elapsed << " s   ";
                std::cout << "input " << reading.input << " mV\n";
                usb.close();
                QCoreApplication::exit(0);
            }
        } catch (const std::exception &e) {
            stop(QString("USB check failed. ") + e.what());
        }
    }
    void action(Mode m) {
        if (demo || !ready || busy || confirming || reading.older)
            return;
        confirming = true;
        updateUi();
        auto g = generation;
        auto confirm = [&] {
            QString prompt = "Restart the charger?";
            if (m == Mode::Rename) {
                bool ok = false;
                auto s =
                    QInputDialog::getText(this, "Rename charger", "New name (1–8 letters, digits or hyphens)",
                                          QLineEdit::Normal, {}, &ok);
                if (!ok || !linked)
                    return false;
                newName = s.toUtf8();
                if (!validName(newName)) {
                    note->setText("Invalid name. Use 1–8 ASCII letters, digits or hyphens. RST and CUR "
                                  "prefixes are reserved.");
                    return false;
                }
                prompt = "Save the name “" + s + "” and restart the charger?";
            }
            return QMessageBox::warning(this, "Confirm device action",
                                        prompt + "\n\nStop any task on the charger and disconnect the "
                                                 "battery, balance cable and load first. Confirm only when "
                                                 "the output is idle.",
                                        QMessageBox::Ok | QMessageBox::Cancel,
                                        QMessageBox::Cancel) == QMessageBox::Ok;
        };
        bool ok = confirm();
        confirming = false;
        updateUi();
        if (ok && generation == g)
            begin(m);
    }

  public:
    Panel(bool simulate, bool check) : demo(simulate), cli(check) {
        layoutUi();
        clearValues();
        updateUi();
        usb.reply = [this](Bytes p) { receive(p); };
        usb.fail = [this](QString why) {
            if (waiting == Op::Rename || waiting == Op::Restart)
                why += " Device action unconfirmed. Verify on the charger before retrying.";
            stop(why);
        };
        connect(&poll, &QTimer::timeout, this, [this] {
            if (!paused)
                begin(Mode::Monitor);
        });
    }
    void start() {
        if (linked)
            return;
        try {
            dev = demo ? "Simulated USB" : usb.open();
            plot->samples.clear();
            plot->update();
            clearValues();
            newName.clear();
            if (demo)
                for (tick = 0; tick < 120; ++tick) {
                    parse(Op::Pack, demoReply(Op::Pack, tick), reading);
                    parse(Op::Task, demoReply(Op::Task, tick), reading);
                    parse(Op::Input, demoReply(Op::Input, tick), reading);
                    record(false, QDateTime::currentDateTime().addSecs(tick - 120));
                }
            linked = busy = true;
            ready = paused = false;
            mode = Mode::Monitor;
            note->setText("Checking charger identity…");
            updateUi();
            send(Op::Link);
        } catch (const std::exception &e) {
            stop(e.what());
        }
    }
    bool testDemo() {
        if (!ready || busy || plot->samples.size() < 121 || restart->isEnabled() || rename->isEnabled())
            return false;
        pause->click();
        if (!paused)
            return false;
        QTemporaryDir tmp;
        if (!tmp.isValid())
            return false;
        auto path = tmp.filePath("data.csv");
        exportData(path);
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || !f.readAll().contains(",demo,"))
            return false;
        link->click();
        return !linked && !snapshot->isEnabled() && values[0]->text() == "—";
    }
};
#include "transport_test.h"
static void historyTest() {
    auto expect = [](bool ok) { require(ok, "History test failed"); };
    History h;
    h.resize(480, 400);
    expect(!h.range());
    h.grab(); // nothing to draw yet
    // Nine hours, twice a second: 12 V with one dip of a single reading three hours before the end
    const qint64 end = 9 * 3600000LL, dip = end - 3 * 3600000LL;
    for (qint64 t = 0; t <= end; t += 500)
        h.add({t, t == dip ? 7000 : 12000 + int(t / 500 % 3), -1500, t > end - 600000 ? 3 : -1});
    expect(h.size() >= 8 * 7200 && h.size() <= 8 * 7200 + 1201); // older readings are gone
    const std::pair flat{12., 12.002}, dipped{7., 12.002};
    for (int i = 0; i < int(std::size(History::spans)); i++) {
        h.setSpan(i);
        expect(h.range() == (History::spans[i].seconds >= 3 * 3600 ? dipped : flat));
        // Even in the widest view the dip must reach the lower part of the plot
        if (History::spans[i].seconds >= 3 * 3600) {
            auto image = h.grab().toImage();
            bool low = false;
            const double scale = image.width() / 480.;
            for (int px = int(60 * scale); px < int(440 * scale); px++) {
                auto c = image.pixelColor(px, int(300 * scale));
                low |= c.red() < 60 && c.green() > 90;
            }
            expect(low);
        }
    }
    h.setChannel(History::Current);
    expect(h.range() == std::pair{-1.5, -1.5});
    h.grab();
}
static void tests() {
    auto expect = [](bool ok) { require(ok, "Self-test failed"); };
    auto rejects = [&](auto fn) {
        bool caught = false;
        try {
            fn();
        } catch (const std::runtime_error &) {
            caught = true;
        }
        expect(caught);
    };
    expect(frame(request(Op::Link)) == hex("0105aa12010013").leftJustified(64, 0));
    expect(frame(request(Op::Model)) == hex("0105aa1201e0f3").leftJustified(64, 0));
    expect(frame(request(Op::Task)) == hex("0106aa1202de00f2").leftJustified(64, 0));
    expect(frame(request(Op::Pack)) == hex("0106aa1202de01f3").leftJustified(64, 0));
    expect(frame(request(Op::Input)) == hex("0106aa120206001a").leftJustified(64, 0));
    expect(frame(request(Op::Cells)) == hex("0105aa1201e4f7").leftJustified(64, 0));
    expect(frame(request(Op::Restart)) == hex("0106aa1202fccaDa").leftJustified(64, 0));
    expect(request(Op::Rename, "Q6-B") == hex("c051362d4200000000"));
    for (auto s : {"", "C1_5000", "C2_5000", "RST123", "CurCalc", "ninechars", "a b"})
        rejects([&] { request(Op::Rename, s); });
    // 21 + 04 + 01 + 91 + ee + 01 = a6 modulo 256.
    auto data = hex("020aaa21040191ee01a6").leftJustified(64, 0);
    expect(decode(data) == hex("0191ee01"));
    for (int n = 0; n < 10; n++) {
        auto bad = data;
        bad[n] = bad[n] ^ 1;
        rejects([&] { decode(bad); });
    }
    for (int i = 0; i < 256; i++) {
        Bytes a(2, char(i));
        a += char(0xaa);
        expect(decode(frame(a, true)) == a);
    }
    Reading r;
    for (Op op : {Op::Link, Op::Model, Op::Task, Op::Pack, Op::Cells})
        parse(op, decode(frame(demoReply(op, 0), true)), r);
    expect(r.current == 2150 && r.pack == 15700 && r.cells[2] == 3931 && r.input == 19805 && !r.isolated());
    parse(Op::Input, hex("070000000000d25000000000"), r); // as read from a charger
    expect(r.input == 20690 && r.pack == 15700);
    rejects([&] { parse(Op::Input, demoReply(Op::Pack, 0), r); });
    auto wrong = demoReply(Op::Model, 0);
    wrong[20] = 12;
    rejects([&] { parse(Op::Model, wrong, r); });
    auto task = demoReply(Op::Task, 0);
    qToLittleEndian<qint16>(-170, task.data() + 10);
    parse(Op::Task, task, r);
    expect(r.current == -170);
    rejects([&] { parse(Op::Pack, task, r); });
    rejects([&] { decode(data.left(9)); });
    auto idle = Reading{};
    expect(!idle.isolated());
    idle.snapshotIdle = true;
    expect(idle.isolated());
    idle.cells[5] = 3700;
    expect(!idle.isolated());
    parse(Op::Restart, hex("fd"), r);
    parse(Op::Rename, hex("c100"), r);
    // The first Q6 Nano. Handshake, identity and idle readings as read from a charger
    Reading first;
    auto id = hex("e151366e616e6f000001000001010100000101000c51366e616e6f00000000");
    rejects([&] { parse(Op::Model, id, first); });
    parse(Op::Link, hex("0190ee01"), first);
    parse(Op::Model, id, first);
    rejects([&] { parse(Op::Model, demoReply(Op::Model, 0), first); });
    parse(Op::Input, hex("070000000000911200000000"), first);
    expect(first.older && !first.hasCurrent && first.input == 4753 && first.pack == 0);
    parse(Op::Cells, hex("e50690120000000000000000000000000000000000000000" "0000"), first);
    expect(first.hasCurrent && first.input == 4752 && first.isolated());
    parse(Op::Cells, hex("e506204e660800004c3d66080000640f690f5a0f620f00000000"), first);
    expect(first.input == 20000 && first.current == 2150 && first.pack == 15692 && first.cells[3] == 3938);
    expect(!first.temperature);
    parseMeter(hex("b751360204384a543d9af7ffff20"), first);
    expect(first.input == 19000 && first.pack == 15700 && first.current == -2150 && first.temperature == 32);
    parseMeter(hex("b751360204384a543d9af7fffff9"), first);
    expect(first.temperature == -7);
    rejects([&] { parseMeter(hex("b751360203384a543d9af7ffff20"), first); });
    // Direct control requests and replies
    expect(command(Act::Status) == hex("b651360200000000000000000000"));
    expect(command(Act::Set, 170, {3, 0, 0, 12000, 1000}, true) == hex("b651360201aa03000001e803e02e"));
    expect(command(Act::Set, 1, {0, 1, 4, 4200, 1500}) == hex("b6513602010100010400dc056810"));
    expect(command(Act::Off, 9) == hex("b651360203090000000000000000"));
    expect(programTable(6) == hex("b651360246000000000000000000"));
    auto reply = hex("b751360201aa020c050e0003010" "4e803e02e01e803e02e010901000001");
    auto st = Status::parse(reply, Act::Set);
    expect(st.seq == 170 && st.result == Status::Done && st.supply() && st.dcOn && st.moving && st.noLead &&
           st.task == Plan{3, 0, 0, 12000, 1000} && st.dc == st.task && st.error().isEmpty());
    rejects([&] { Status::parse(reply, Act::Off); });
    rejects([&] { Status::parse(reply.left(28), Act::Set); });
    reply[7] = 18;
    expect(!Status::parse(reply, Act::Set).error().isEmpty());
    expect(Plan{0, 1, 4, 4205, 1500}.rounded() == Plan{0, 1, 4, 4200, 1500} && Plan{0, 1, 4, 4200, 1500}.valid() &&
           !Plan{0, 1, 4, 4210, 1500}.valid() && !Plan{3, 0, 0, 9050, 1500}.valid() && !Plan{3, 0, 0, 9000, 5100}.valid());
}
#ifdef _WIN32
// The program is built without a console. Borrow the one it was started from, unless output is redirected.
static void useConsole() {
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "\\Fonts"); // for the windowless modes
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN ||
        !AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    FILE *f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    std::cout.clear();
    std::cerr.clear();
}
#endif
int main(int argc, char **argv) {
#ifdef _WIN32
    if (argc > 1)
        useConsole();
#endif
    QStringList args;
    for (int i = 1; i < argc; i++)
        args << argv[i];
    bool self = args.contains("--self-test"), check = args.contains("--check"),
         preview = args.contains("--preview");
    bool lab = args.contains("--lab") || args.contains("--lab-test"), program = args.contains("--program"),
         labTest = args.contains("--lab-test"), older = lab && args.removeAll("Q6nano") > 0;
    bool help = args.size() == 1 && (args.first() == "-h" || args.first() == "--help");
    if (args.size() > 1 ||
        (!args.empty() && !lab && !program && !check && !self && !preview && !args.contains("--demo"))) {
        (help ? std::cout : std::cerr)
            << "Q6-Control [--lab | --program | --demo | --check | --self-test | --preview]\n"
               "  No option    Open the USB dashboard for Q6nanoB 1.2.0.11 and Q6nano 1.1.0.12\n"
               "  --lab        Edit and test programs in the offline lab. Add Q6nano for that model\n"
               "  --program    Set values, start tasks and switch the output over USB\n"
               "  --demo       Use simulated data without USB\n"
               "  --check      Query the charger once without changing settings\n"
               "  --self-test  Run offline tests\n"
               "  --preview    Save a simulated dashboard to q6-preview.png\n";
        return help ? 0 : 2;
    }
    if (check || self || preview || labTest)
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
#ifdef _WIN32
    QFont::insertSubstitution("Roboto", "Segoe UI"); // Windows does not ship Roboto
    app.setFont(QFont("Segoe UI", 9));
#endif
    app.setStyle("Fusion");
    app.setApplicationName("Q6 Control");
    if (lab || program) {
        Program panel(lab, labTest, older ? "Q6nano" : "Q6nanoB");
        panel.show();
        return app.exec();
    }
    if (self)
        try {
            tests();
            historyTest();
            q6::testTransport();
        } catch (const std::exception &e) {
            qCritical() << e.what();
            return 1;
        }
    Panel panel(self || preview || args.contains("--demo"), check);
    if (!check)
        panel.show();
    QTimer::singleShot(0, &panel, [&] { panel.start(); });
    if (self || preview)
        QTimer::singleShot(400, &panel, [&] {
            if (preview)
                app.exit(panel.grab().save("q6-preview.png") ? 0 : 1);
            else {
                bool ok = panel.testDemo();
                std::cout << (ok ? "Tests passed" : "Demo test failed") << "\n";
                app.exit(ok ? 0 : 1);
            }
        });
    return app.exec();
}
