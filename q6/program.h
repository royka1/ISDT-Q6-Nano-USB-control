#pragma once
#include "usb.h"
#include "plans.h"
#include "history.h"
#include <QtWidgets>
#include <cstdio>

namespace q6 {
// The folder that holds q6/extension. On Windows the program sits in a subfolder next to its Qt files.
inline QString sourceDir() {
    QDir dir(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 4; ++i) {
        if (dir.exists("q6/extension/emulate.py"))
            return dir.path();
        if (!dir.cdUp())
            break;
    }
    return QCoreApplication::applicationDirPath();
}

// Draw a chevron even when the desktop style has no drop-down icon.
class ProgramField : public QComboBox {
    void paintEvent(QPaintEvent *event) override {
        QComboBox::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor("#57706f"), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        int x = width() - 18, y = height() / 2;
        p.drawPolyline(QPolygon{{x - 4, y - 2}, {x, y + 2}, {x + 4, y - 2}});
    }
};

// One request at a time. Turning off replaces whatever is in progress.
struct Order {
    Act act = Act::Status;
    Plan plan{0, 0};
    bool on = false, noLead = false; // noLead: the user agreed to start without a balance lead
};

class Program : public QWidget {
    Usb usb;
    QProcess lab;
    QTimer poll, timeout;
    const bool offline, testing;
    const QString model; // for the lab
    bool busy = false, closed = true, confirming = false, loading = false;
    enum Stage { Link, Model, Catalog, State, Amps, Volts, Supply } stage = Link;
    Act asked = Act::Status;
    Bytes input;
    std::optional<Status> view;
    Reading reading;
    std::optional<Order> queued, order;
    bool filed = false;  // the charger has this order
    bool reread = false; // read the program tables again
    bool leaving = false; // close the window once the output is off
    int seq = 0, catalogIndex = 0, step = 0;
    QElapsedTimer since, uptime;
    History *history;
    QLabel *extremes;
    std::array<std::array<Plan, 3>, 7> catalog{};
    Plan draft, savedDC{3, 0, 0, 0, 0}, lastBattery{0, 1, 4, 0, 0};
    QWidget *batteryPanel, *dcPanel;
    QDoubleSpinBox *dcVoltage, *dcCurrent;
    QLabel *state, *note, *live, *title, *pack, *connection, *measured;
    QComboBox *battery, *cells, *target, *current, *profiles;
    QPushButton *modes[4], *reset, *apply, *start, *off, *reload, *save, *remove;
    QWidget *editor;
    std::unique_ptr<QSettings> settings;
    QTemporaryDir scratch;
    bool linked() const { return !closed && view.has_value(); }
    bool free() const { return linked() && !loading && !confirming && !order && !queued; }
    bool canSet() const {
        // A running DC output takes new values at once. A battery task must stop first.
        return free() && draft.valid() && (!view->active() || (draft.dc() && view->supply()));
    }
    bool canStart() const { return free() && draft.valid() && !view->active(); }
    void refresh() {
        editor->setEnabled(!loading && !confirming);
        save->setEnabled(draft.valid());
        remove->setEnabled(profiles->currentIndex() > 0);
        reload->setEnabled(free());
        reset->setEnabled(!confirming && !loading);
        apply->setEnabled(canSet());
        start->setText(draft.dc() ? "Turn on" : "Start…");
        start->setEnabled(canStart());
        off->setEnabled(linked() && !(queued && queued->act == Act::Off));
        bool hot = linked() && view->active();
        off->setText(hot && view->running && !view->supply() ? "Stop" : "Turn off");
        off->setStyleSheet(hot ? "background:#b93a2b;color:white;border:1px solid #b93a2b;" : "");
        connection->setText(closed ? "Offline" : loading ? "Reading programs…" : order ? "Sending…" : "Connected");
        state->setText(offline ? "SIMULATED CHARGER" : "ON CHARGER");
        live->setText(closed ? (offline ? "Lab disconnected" : "USB disconnected")
                      : view ? view->describe()
                             : "Connecting…");
        live->setStyleSheet(hot || (linked() && !view->error().isEmpty()) ? "color:#b93a2b;" : "");
        measured->setText(!linked() ? ""
                          : offline ? "No measurements in the lab"
                                    : QString("Output   %1 V   ·   %2 A        Input   %3 V")
                                          .arg(reading.pack / 1000., 0, 'f', 2)
                                          .arg(reading.current / 1000., 0, 'f', 2)
                                          .arg(reading.input / 1000., 0, 'f', 2) +
                                          (reading.temperature ? QString("        %1 °C").arg(*reading.temperature) : ""));
        for (int i = 0; i < 3; i++) {
            const auto &m = catalog[lastBattery.chemistry][i];
            modes[i]->setText(Plan::task(i) + "\n" +
                              (m.range().first == 0    ? "Unavailable"
                               : m.target && m.current ? Plan::volts(m.target) + "    ·    " + Plan::amps(m.current)
                                                       : "No reading"));
        }
        modes[3]->setText("DC Power\n" + (savedDC.valid() ? Plan::volts(savedDC.target) + "    ·    " +
                                                                Plan::amps(savedDC.current)
                                                          : "No reading"));
        if (draft.dc() && draft.valid())
            pack->setText(QString("%1 output   ·   %2 limit   ·   %3 W maximum")
                              .arg(Plan::volts(draft.target), Plan::amps(draft.current),
                                   QString::number(draft.target * draft.current / 1e6, 'f', 2)));
        else if (draft.valid())
            pack->setText(QString("%1S pack   ·   %2 target   ·   %3")
                              .arg(draft.cells)
                              .arg(Plan::volts(draft.target * draft.cells), Plan::amps(draft.current)));
        else
            pack->setText("Choose supported settings to continue.");
    }
    void message(QString why, bool warning = false) {
        note->setText(why);
        note->setStyleSheet(warning ? "color:#a8491a;" : "color:#436762;");
    }
    void populate(Plan p) {
        if (!p.dc())
            lastBattery = p;
        draft = p;
        batteryPanel->setVisible(!p.dc());
        dcPanel->setVisible(p.dc());
        if (p.dc()) {
            const QSignalBlocker v(dcVoltage), a(dcCurrent);
            dcVoltage->setValue(p.target / 1000.);
            dcCurrent->setValue(p.current / 1000.);
            for (auto field : {dcVoltage, dcCurrent})
                if (auto line = field->findChild<QLineEdit *>())
                    line->deselect();
        }
        const QSignalBlocker b1(battery), b2(cells), b3(target), b4(current);
        battery->setCurrentIndex(p.chemistry);
        cells->setCurrentIndex(p.cells >= 1 && p.cells <= 6 ? p.cells - 1 : -1);
        auto [lo, hi] = p.range();
        target->clear();
        current->clear();
        if (lo)
            for (int mv = lo; mv <= hi; mv += 10)
                target->addItem(Plan::volts(mv), mv);
        for (int ma = 100; ma <= (p.mode == 1 ? 1000 : 8000); ma += 100)
            current->addItem(Plan::amps(ma), ma);
        target->setCurrentIndex(target->findData(p.target));
        current->setCurrentIndex(current->findData(p.current));
        title->setText(Plan::task(p.mode));
        for (int i = 0; i < 4; i++)
            modes[i]->setChecked(i == p.mode);
        if (p.dc())
            message(p.valid() ? "Type a value and press Enter to set it. A running output follows at once."
                              : "Check the DC limits.",
                    !p.valid());
        else if (!lo)
            message(
                "This combination is unavailable in the PC editor. Choose another program or battery type.",
                true);
        else if (!draft.valid())
            message("Check each field. A charger value is outside this editor’s supported range.", true);
        refresh();
    }
    void choose(int mode, int chem) {
        if (mode == 3) {
            profiles->setCurrentIndex(0);
            Plan dc = savedDC;
            if (!dc.valid()) {
                populate({3, 0, 0, 2000, 200});
                message("No valid DC reading. The draft uses the lowest limits. Verify both values.", true);
                return;
            }
            populate(dc);
            return;
        }
        if (draft.dc())
            chem = lastBattery.chemistry;
        if (chem < 0 || chem >= 7 || mode < 0 || mode >= 3)
            return;
        auto p = catalog[chem][mode];
        if (p.mode < 0)
            p = Plan{mode, chem, 0, 0, 0};
        if (lastBattery.cells > 0 && lastBattery.cells <= 6)
            p.cells = lastBattery.cells;
        profiles->setCurrentIndex(0);
        message(closed ? "Offline. You can edit and save a PC preset."
                       : "These are the charger’s saved values. Set stores your changes. Start also begins the task.");
        populate(p);
    }
    void profileNames() {
        profiles->clear();
        profiles->addItem("PC presets");
        profiles->addItems(settings->childKeys());
        profiles->setCurrentIndex(0);
    }
    void storePreset(QString name) {
        name = name.trimmed();
        if (name.isEmpty() || name == "PC presets" || name.size() > 48 || name.contains('/') ||
            name.contains('\\') || name.contains('\n')) {
            message("Use 1–48 characters without slashes.", true);
            return;
        }
        if (!testing && settings->contains(name) &&
            QMessageBox::question(this, "Replace preset", "Replace “" + name + "”?",
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        settings->setValue(
            name, QVariantList{draft.mode, draft.chemistry, draft.cells, draft.target, draft.current});
        settings->sync();
        if (settings->status() != QSettings::NoError) {
            message("Could not save this preset.", true);
            return;
        }
        profileNames();
        profiles->setCurrentIndex(profiles->findText(name));
        message("Saved to this PC. Charger settings are unchanged.");
        refresh();
    }
    void loadPreset(int index) {
        if (index < 1) {
            refresh();
            return;
        }
        auto a = settings->value(profiles->itemText(index)).toList();
        if (a.size() != 5) {
            message("Invalid preset.", true);
            return;
        }
        Plan p{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toInt()};
        if (!p.valid()) {
            message("Unsupported preset.", true);
            return;
        }
        message("PC preset loaded. Review it before you set or start it.");
        populate(p);
    }
    void layoutUi() {
        setWindowTitle("Q6 Control  /  Programs");
        setStyleSheet(R"(
        QWidget {background:#f1f5f4;color:#193638;font:14px "Roboto";}
        #fields {background:white;}
        QDoubleSpinBox {font-size:23px;font-weight:600;background:white;border:1px solid #c8d8d5;padding:12px;border-radius:8px;}
        QDoubleSpinBox:focus {border:1px solid #148776;}
        QPushButton#adjust {font-size:23px;padding:4px;color:#087667;}
        QPushButton#adjust:pressed {background:#d9f5e9;}
        #head {background:#122e31;border-radius:12px;}
        QLabel {background:transparent;}
        #logo {font-size:21px;font-weight:700;color:white;}
        #tag {color:#b6eddd;font-weight:600;}
        #card {background:white;border:1px solid #dce5e4;border-radius:12px;}
        #section {font-size:23px;font-weight:600;}
        #caption {font-size:12px;font-weight:600;color:#527370;}
        #summary {font-size:17px;font-weight:500;}
        QPushButton,QComboBox {border-radius:8px;background:white;border:1px solid #c8d8d5;padding:10px 13px;font-weight:500;}
        QComboBox::drop-down {width:20px;border:none;}
        QComboBox QAbstractItemView {background:white;color:#193638;selection-background-color:#d6eee7;selection-color:#193638;}
        QPushButton:hover {background:#e5f4ee;}
        QPushButton#mode {text-align:left;padding:16px;font-size:16px;min-width:172px;}
        QPushButton#mode:checked {background:#d9f5e9;border:2px solid #148776;color:#005947;padding:15px;}
        QPushButton#primary:enabled {background:#087667;color:white;}
        QPushButton#reset {color:#b6eddd;background:#244347;border:1px solid #496566;padding:7px 12px;}
        QPushButton:disabled,QComboBox:disabled {background:#e8eded;color:#829191;}
        QMessageBox,QInputDialog,QLineEdit {background:white;color:#193638;}
        )");
        auto text = [](QString s, QString role = "") {
            auto l = new QLabel(s);
            l->setObjectName(role);
            l->setTextFormat(Qt::PlainText);
            return l;
        };
        auto btn = [](QString s, QString role = "") {
            auto b = new QPushButton(s);
            b->setObjectName(role);
            b->setCursor(Qt::PointingHandCursor);
            return b;
        };
        auto card = [](QBoxLayout *row, int stretch) {
            auto f = new QFrame;
            f->setObjectName("card");
            row->addWidget(f, stretch);
            auto l = new QVBoxLayout(f);
            l->setContentsMargins(21, 19, 21, 19);
            l->setSpacing(13);
            return l;
        };
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(20, 18, 20, 16);
        root->setSpacing(15);
        auto h = new QFrame;
        h->setObjectName("head");
        auto bar = new QHBoxLayout(h);
        bar->setContentsMargins(19, 15, 19, 15);
        bar->addWidget(text("Q6 Control   /   Programs", "logo"));
        bar->addStretch();
        bar->addWidget(text(offline ? "LAB   ·   USB OFF" : "USB CONTROL", "tag"));
        bar->addSpacing(12);
        bar->addWidget(reset = btn(offline ? "Reset lab" : "Reconnect", "reset"));
        root->addWidget(h);
        auto body = new QHBoxLayout;
        body->setSpacing(16);
        root->addLayout(body, 1);
        auto column = new QWidget; // a fixed width, or changing texts would push the history around
        column->setFixedWidth(785);
        body->addWidget(column);
        auto main = new QVBoxLayout(column);
        main->setContentsMargins(0, 0, 0, 0);
        main->setSpacing(15);
        editor = new QWidget;
        main->addWidget(editor);
        auto row = new QHBoxLayout(editor);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(16);
        auto left = new QVBoxLayout;
        left->setSpacing(10);
        row->addLayout(left);
        left->addWidget(text(offline ? "LAB PROGRAMS" : "CHARGER PROGRAMS", "caption"));
        for (int i = 0; i < 4; i++) {
            modes[i] = btn(Plan::task(i), "mode");
            modes[i]->setCheckable(true);
            left->addWidget(modes[i]);
            connect(modes[i], &QPushButton::clicked, this, [this, i] { choose(i, draft.chemistry); });
        }
        left->addStretch();
        left->addWidget(reload = btn("Read programs"));
        auto right = card(row, 1);
        auto top = new QHBoxLayout;
        top->addWidget(title = text("", "section"));
        top->addStretch();
        top->addWidget(profiles = new ProgramField);
        profiles->setFixedWidth(170);
        top->addWidget(remove = btn("Delete"));
        right->addLayout(top);
        batteryPanel = new QWidget;
        batteryPanel->setObjectName("fields");
        right->addWidget(batteryPanel);
        auto grid = new QGridLayout(batteryPanel);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(10);
        auto field = [&](QString label, int r, int c) {
            auto w = new ProgramField;
            w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            grid->addWidget(text(label, "caption"), r, c);
            grid->addWidget(w, r + 1, c);
            return w;
        };
        battery = field("BATTERY TYPE", 0, 0);
        cells = field("CELL COUNT", 0, 1);
        target = field("TARGET PER CELL", 2, 0);
        current = field("CURRENT", 2, 1);
        for (int i = 0; i < 7; i++)
            battery->addItem(Plan::battery(i));
        for (int i = 1; i <= 6; i++)
            cells->addItem(QString::number(i) + "S", i);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        dcPanel = new QWidget;
        dcPanel->setObjectName("fields");
        auto dg = new QGridLayout(dcPanel);
        dg->setContentsMargins(0, 0, 0, 0);
        dg->setSpacing(10);
        auto supplyField = [&](int col, QString label, QString unit, double minimum, double maximum) {
            auto w = new QDoubleSpinBox;
            w->setDecimals(1);
            w->setSingleStep(0.1);
            w->setRange(minimum, maximum);
            w->setSuffix(" " + unit);
            w->setKeyboardTracking(false);
            w->setButtonSymbols(QAbstractSpinBox::NoButtons);
            w->setAlignment(Qt::AlignCenter);
            w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            w->setAccessibleName(label);
            dg->addWidget(text(label, "caption"), 0, col);
            auto controls = new QHBoxLayout;
            controls->setSpacing(5);
            auto adjust = [&](QString symbol, int delta) {
                auto b = btn(symbol, "adjust");
                b->setFixedSize(40, 58);
                b->setAutoRepeat(true);
                b->setAccessibleName((delta > 0 ? "Increase " : "Decrease ") + label);
                b->setToolTip(QString("%1 0.1 %2").arg(symbol, unit));
                connect(b, &QPushButton::clicked, w, [w, delta] { w->stepBy(delta); });
                controls->addWidget(b);
            };
            adjust("−", -1);
            controls->addWidget(w, 1);
            adjust("+", 1);
            dg->addLayout(controls, 1, col);
            dg->addWidget(
                text(QString("%1 – %2 %3").arg(minimum, 0, 'f', 1).arg(maximum, 0, 'f', 1).arg(unit),
                     "caption"),
                2, col);
            dg->setColumnStretch(col, 1);
            return w;
        };
        dcVoltage = supplyField(0, "OUTPUT VOLTAGE", "V", 2., 30.);
        dcCurrent = supplyField(1, "CURRENT LIMIT", "A", .2, 5.);
        for (auto w : {dcVoltage, dcCurrent})
            connect(w, &QDoubleSpinBox::valueChanged, this, [this] {
                if (!draft.dc())
                    return;
                draft.target = qRound(dcVoltage->value() * 1000.);
                draft.current = qRound(dcCurrent->value() * 1000.);
                profiles->setCurrentIndex(0);
                refresh();
            });
        for (auto w : {dcVoltage, dcCurrent})
            if (auto line = w->findChild<QLineEdit *>())
                connect(line, &QLineEdit::returnPressed, this,
                        [this] { QTimer::singleShot(0, this, [this] { set(); }); });
        right->addWidget(dcPanel);
        right->addWidget(pack = text("", "summary"));
        right->addStretch();
        auto actions = new QHBoxLayout;
        actions->addWidget(save = btn("Save preset…"));
        actions->addStretch();
        actions->addWidget(apply = btn("Set", "primary"));
        actions->addWidget(start = btn("Start…", "primary"));
        right->addLayout(actions);
        auto foot = new QHBoxLayout;
        main->addLayout(foot);
        auto bottom = card(foot, 1);
        auto line = new QHBoxLayout;
        line->addWidget(state = text("", "caption"));
        line->addStretch();
        line->addWidget(connection = text("", "caption"));
        bottom->addLayout(line);
        auto now = new QHBoxLayout;
        auto readings = new QVBoxLayout;
        readings->addWidget(live = text("", "summary"));
        readings->addWidget(measured = text(""));
        now->addLayout(readings, 1);
        now->addWidget(off = btn("Turn off", "off"));
        off->setMinimumWidth(130);
        off->setToolTip("Switches the output off or stops the running task");
        bottom->addLayout(now);
        main->addWidget(note = text(""));
        note->setWordWrap(true);
        note->setMinimumHeight(36);
        auto side = card(body, 1);
        auto choice = new QHBoxLayout;
        choice->addWidget(text("History", "section"));
        choice->addStretch();
        auto channel = new ProgramField, span = new ProgramField;
        channel->setAccessibleName("Reading");
        channel->addItems({"Voltage", "Current"});
        span->setAccessibleName("Time span");
        for (const auto &s : History::spans)
            span->addItem(s.name);
        choice->addWidget(channel);
        choice->addWidget(span);
        side->addLayout(choice);
        side->addWidget(history = new History, 1);
        side->addWidget(extremes = text("", "caption"));
        history->changed = [this] {
            auto r = history->range();
            extremes->setText(r ? QString("Lowest %1   ·   Highest %2").arg(history->text(r->first), history->text(r->second))
                                : QString());
        };
        if (offline)
            history->empty = "No measurements in the lab";
        connect(channel, &QComboBox::currentIndexChanged, this, [this](int i) { history->setChannel(i); });
        connect(span, &QComboBox::currentIndexChanged, this, [this](int i) {
            history->setSpan(i);
            settings->setValue("history/span", i); // in a group of its own, away from the presets
        });
        span->setCurrentIndex(qBound(0, settings->value("history/span", 1).toInt(), span->count() - 1));
        history->setSpan(span->currentIndex());
        uptime.start();
        connect(battery, &QComboBox::currentIndexChanged, this, [this](int c) { choose(draft.mode, c); });
        auto change = [this] {
            draft.cells = cells->currentData().toInt();
            draft.target = target->currentData().toInt();
            draft.current = current->currentData().toInt();
            profiles->setCurrentIndex(0);
            message("Not on the charger yet. Choose Set or Start.");
            refresh();
        };
        for (auto combo : {cells, target, current})
            connect(combo, &QComboBox::currentIndexChanged, this, change);
        connect(profiles, &QComboBox::activated, this, [this](int i) { loadPreset(i); });
        connect(save, &QPushButton::clicked, this, [this] {
            bool ok = false;
            auto s =
                QInputDialog::getText(this, "Save preset", "Name on this PC", QLineEdit::Normal, {}, &ok);
            if (ok)
                storePreset(s);
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            auto name = profiles->currentText();
            if (profiles->currentIndex() > 0 &&
                QMessageBox::question(this, "Delete preset", "Delete “" + name + "” from this PC?",
                                      QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) == QMessageBox::Yes) {
                settings->remove(name);
                settings->sync();
                profileNames();
                refresh();
            }
        });
        connect(reload, &QPushButton::clicked, this, [this] {
            if (free())
                reread = true;
        });
        connect(reset, &QPushButton::clicked, this, [this] { open(); });
        connect(apply, &QPushButton::clicked, this, [this] { set(); });
        connect(start, &QPushButton::clicked, this, [this] { turnOn(); });
        connect(off, &QPushButton::clicked, this, [this] { request({Act::Off, {}}); });
        profileNames();
    }
    void stopLab() {
        if (lab.state() != QProcess::NotRunning) {
            lab.closeWriteChannel();
            if (!lab.waitForFinished(400)) {
                lab.kill();
                lab.waitForFinished();
            }
        }
        if (lab.isOpen())
            lab.readAllStandardOutput();
        input.clear();
    }
    void clear() {
        busy = loading = confirming = filed = reread = leaving = false;
        order.reset();
        queued.reset();
        view.reset();
        reading = {};
    }
    void fail(QString why) {
        if (closed)
            return;
        bool unsure = linked() && (view->active() || order);
        closed = true;
        poll.stop();
        timeout.stop();
        usb.close();
        clear();
        refresh();
        message(why + (unsure && !offline ? " The output may still be on. Check the charger." : ""), true);
        if (testing) {
            std::fprintf(stderr, "Lab test step %d: %s\n", step, qUtf8Printable(why));
            QCoreApplication::exit(1);
        }
    }
    void open() {
        closed = true;
        poll.stop();
        timeout.stop();
        usb.close();
        stopLab();
        closed = false;
        clear();
        loading = true;
        refresh();
        catalogIndex = 0;
        try {
            if (offline) {
                QString python = qEnvironmentVariable("Q6_PYTHON");
#ifdef _WIN32
                auto local = sourceDir() + "/.venv/Scripts/python.exe", common = QString("python");
#else
                auto local = QDir::homePath() + "/.local/share/rea-tools/pwntools-venv/bin/python",
                     common = QString("python3");
#endif
                if (python.isEmpty())
                    python = QFileInfo::exists(local) ? local : common;
                lab.setProcessChannelMode(QProcess::ForwardedErrorChannel);
                lab.start(python, {"-B", sourceDir() + "/q6/extension/emulate.py", model, "--stdio"});
            } else
                usb.open();
            message("Checking the charger…");
            send(Link, q6::request(Op::Link));
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void send(Stage next, Bytes data) {
        if (closed || busy)
            return;
        stage = next;
        busy = true;
        try {
            auto msg = frame(data);
            if (offline) {
                if (lab.write(msg) != 64)
                    throw std::runtime_error("Emulator input unavailable.");
                timeout.start(3000);
            } else
                usb.send(msg);
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void ask(Act act, const Order &o = {}) {
        asked = act;
        send(State, command(act, act == Act::Status ? 0 : seq, o.plan, o.on));
    }
    // Choose the next message whenever the line is free.
    void next() {
        if (closed || busy)
            return;
        if (loading) {
            send(Catalog, programTable(catalogIndex));
            return;
        }
        if (queued && (!order || queued->act == Act::Off)) {
            order = std::exchange(queued, std::nullopt);
            filed = false;
            since.start();
        }
        if (order && !filed) {
            seq = (view->seq + 1) & 255;
            ask(order->act, *order);
        } else if (reread && !order) {
            reread = false;
            loading = true;
            catalogIndex = 0;
            next();
        } else
            ask(Act::Status);
        refresh();
    }
    void request(Order o) {
        if (!linked() || (queued && queued->act == Act::Off))
            return;
        queued = o;
        message(o.act == Act::Off ? "Turning off…" : o.on ? "Starting…" : "Setting…");
        poll.stop();
        next();
        refresh();
    }
    void set() {
        dcVoltage->interpretText();
        dcCurrent->interpretText();
        if (canSet())
            request({Act::Set, draft, draft.dc() && view->supply()});
    }
    bool agree(QString heading, QString text) {
        if (testing)
            return true;
        confirming = true;
        refresh();
        bool ok = QMessageBox::warning(this, heading, text, QMessageBox::Ok | QMessageBox::Cancel,
                                       QMessageBox::Cancel) == QMessageBox::Ok;
        confirming = false;
        refresh();
        return ok;
    }
    void turnOn() {
        dcVoltage->interpretText();
        dcCurrent->interpretText();
        if (!canStart())
            return;
        const Plan p = draft;
        const bool noLead = view->noLead && p.chemistry < 4;
        if (p.dc()) {
            if (reading.pack >= 1000 &&
                !agree("Voltage at the output",
                       QString("The charger already measures %1 at its output. Disconnect any battery "
                               "before you turn on DC Power.\n\nTurn on %2, %3 limit?")
                           .arg(Plan::volts(reading.pack), Plan::volts(p.target), Plan::amps(p.current))))
                return;
        } else if (!agree("Start " + Plan::task(p.mode),
                          p.describe() +
                              (noLead ? "\n\nNo balance lead is connected. The charger can then not balance "
                                        "or check the single cells, and it cannot count them. Make sure that "
                                        "the cell count is right."
                                      : "") +
                              "\n\nCheck these values against the battery label. Stay with the charger."))
            return;
        if (!canStart()) {
            message("The charger changed in the meantime. Nothing was started.", true);
            return;
        }
        request({Act::Set, p, true, noLead});
    }
    void finish(QString why, bool warning = false) {
        order.reset();
        message(why, warning);
        if (std::exchange(leaving, false) && !warning)
            QTimer::singleShot(0, this, &QWidget::close);
        if (testing && warning)
            fail(why);
    }
    // Follow the current order until the charger shows its effect.
    void track() {
        const auto s = *view;
        const auto o = *order;
        const auto ms = since.elapsed();
        if (!filed && s.seq != seq) { // an earlier request is still waiting
            if (ms > 4000)
                finish("The charger did not take the request.", true);
            return;
        }
        filed = true;
        if (s.seq != seq) {
            finish("Another program controls the charger.", true);
            return;
        }
        switch (s.result) {
        case Status::Waiting:
            if (ms > 6000)
                finish("The charger does not respond to the request. Use its keys.", true);
            return;
        case Status::Done:
            break;
        case Status::Invalid:
            finish("The charger refused these values.", true);
            return;
        case Status::Busy:
            finish("The charger is busy. Turn it off first.", true);
            return;
        case Status::Screen:
            finish(o.act == Act::Confirm
                       ? "The charger no longer asks for confirmation. Nothing was started."
                   : !s.error().isEmpty() ? s.error()
                       : "The charger shows a start-up, test or calibration screen. Leave it on the charger first.",
                   true);
            return;
        case Status::Changed:
            finish(s.found && s.found != o.plan.cells
                       ? QString("The charger counts %1 cells, not %2. Nothing was started.").arg(s.found).arg(o.plan.cells)
                       : "The charger changed these settings. Nothing was started. It now has: " + s.task.describe(),
                   true);
            return;
        default:
            finish(s.error().isEmpty() ? "The charger did not carry out the request in time. Nothing was started."
                                       : "Nothing was started. " + s.error(),
                   true);
            return;
        }
        if (o.act == Act::Off) {
            if (!s.active())
                finish("Output is off.");
            else if (ms > 5000)
                finish("The charger still reports an active task. Stop it on the charger.", true);
            return;
        }
        if (!o.on) {
            store(o.plan);
            finish(o.plan.dc() ? "Set to " + Plan::volts(o.plan.target) + ", " + Plan::amps(o.plan.current) + " limit. Output is off."
                               : "Set on the charger. Nothing was started.");
            return;
        }
        if (s.question()) {
            if (o.act == Act::Confirm)
                return; // answered, wait for the start
            order = Order{Act::Confirm, o.plan, true, o.noLead};
            filed = false;
            since.start();
            if (!o.noLead) {
                order.reset();
                QTimer::singleShot(0, this, [this, p = o.plan] {
                    bool ok = agree("No balance lead",
                                    p.describe() + "\n\nThe charger finds no balance lead. It cannot check the "
                                                   "single cells. Start anyway?");
                    request(ok ? Order{Act::Confirm, p, true, true} : Order{Act::Off, {}});
                });
            }
            return;
        }
        if (!s.error().isEmpty())
            finish("Not started. " + s.error(), true);
        else if (s.running && !s.wanted) {
            store(o.plan);
            finish(o.plan.dc() ? "Output is on at " + Plan::volts(o.plan.target) + ", " + Plan::amps(o.plan.current) + " limit."
                               : Plan::task(o.plan.mode) + " started.");
        } else if (ms > 8000)
            finish("The charger did not start. Check its display.", true);
    }
    // Keep the list on the left in step without reading every table again.
    void store(const Plan &p) {
        if (p.dc()) {
            savedDC = p;
            return;
        }
        catalog[p.chemistry][p.mode] = p;
        for (auto &row : catalog)
            for (int m = 0; m < 3; m++)
                if ((m == 1) == (p.mode == 1)) // charge and storage share one current
                    row[m].current = p.current;
    }
    void receive(Bytes report) {
        if (closed)
            return;
        try {
            require(busy, "Unexpected USB traffic.");
            busy = false;
            timeout.stop();
            auto p = decode(report);
            switch (stage) {
            case Link:
                parse(Op::Link, p, reading);
                send(Model, q6::request(Op::Model));
                return;
            case Model:
                parse(Op::Model, p, reading);
                next();
                return;
            case Catalog:
                table(p);
                return;
            case State:
            {
                bool first = !view;
                view = Status::parse(p, asked);
                if (first && (view->supply() || (view->page == 12 && view->sub == 5)))
                    populate(view->supply() ? view->task : view->dc);
            }
                if (order)
                    track();
                else if (view->supply() || view->dc.valid())
                    savedDC = view->supply() ? view->task : view->dc;
                if (closed)
                    return;
                refresh();
                if (order || queued)
                    poll.start(offline ? 2 : 40);
                else if (reading.older)
                    send(Supply, command(Act::Meter));
                else
                    send(Amps, q6::request(Op::Task));
                return;
            case Amps:
                parse(Op::Task, p, reading);
                send(Volts, q6::request(Op::Pack));
                return;
            case Volts:
                parse(Op::Pack, p, reading);
                send(Supply, q6::request(Op::Input));
                return;
            case Supply:
                if (reading.older)
                    parseMeter(p, reading);
                else
                    parse(Op::Input, p, reading);
                refresh();
                if (!offline)
                    history->add({uptime.elapsed(), reading.pack, reading.current,
                                  (view->running && !view->finished()) || view->dcOn ? view->task.mode : -1});
                if (queued)
                    next();
                else if (testing)
                    labTest();
                else
                    poll.start(view->moving ? 150 : 400);
                return;
            }
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void table(const Bytes &p) {
        require(p.size() == 23 && p.startsWith(hex("b7513602")) && byte(p, 4) == 0x40 + catalogIndex,
                "Unexpected program table.");
        for (int m = 0; m < 3; m++)
            catalog[catalogIndex][m] =
                Plan{m, catalogIndex, byte(p, 6), word(p, 7 + 4 * m), word(p, 9 + 4 * m)}.rounded();
        savedDC = {3, 0, 0, word(p, 19), word(p, 21)};
        if (++catalogIndex < 7) {
            next();
            return;
        }
        loading = false;
        bool first = !view;
        lastBattery = catalog[byte(p, 5) < 7 ? byte(p, 5) : 1][0];
        message(offline ? "This lab runs the real charger software without a charger. PC presets are separate."
                        : "Connected. You do not need to press anything on the charger.");
        profiles->setCurrentIndex(0);
        populate(!first && draft.dc() ? savedDC : lastBattery);
        next();
    }
    // The charger keeps going when this window closes, so ask first.
    void closeEvent(QCloseEvent *event) override {
        if (offline || !linked() || !view->active() || view->finished())
            return;
        event->ignore();
        if (confirming || leaving)
            return;
        confirming = true;
        auto choice = QMessageBox::warning(
            this, "Output is on", view->describe() + "\n\nTurn it off before closing? Choose No to leave it on.",
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
        confirming = false;
        if (choice == QMessageBox::No)
            event->accept();
        else if (choice == QMessageBox::Yes) {
            request({Act::Off, {}});
            leaving = true;
        }
        refresh();
    }
    void labTest() {
        auto expect = [](bool ok, const char *why) { require(ok, why); };
        const auto s = *view;
        switch (step++) {
        case 0:
            expect(s.page == 11 && !s.active() && draft == Plan{0, 1, 6, 4200, 5000}, "Initial state mismatch.");
            modes[1]->click();
            expect(draft == Plan{1, 1, 6, 3300, 500} && start->isEnabled(), "Discharge lookup failed.");
            modes[2]->click();
            battery->setCurrentIndex(2);
            cells->setCurrentIndex(2);
            target->setCurrentIndex(target->findData(3690));
            current->setCurrentIndex(current->findData(1000));
            storePreset("My storage");
            modes[0]->click();
            profiles->setCurrentIndex(1);
            loadPreset(1);
            expect(draft == Plan{2, 2, 3, 3690, 1000}, "Preset mismatch.");
            apply->click(); // from the home screen, without any key
            break;
        case 1:
            expect(s.task == Plan{2, 2, 3, 3690, 1000} && !s.active() && catalog[2][2] == s.task, "Set failed.");
            grab().save("q6-program-preview.png");
            start->click();
            break;
        case 2:
            expect(s.running && s.task == Plan{2, 2, 3, 3690, 1000} && !apply->isEnabled() && !start->isEnabled() &&
                       off->isEnabled() && off->text() == "Stop",
                   "Start failed.");
            off->click();
            break;
        case 3:
            expect(!s.active() && start->isEnabled(), "Stop failed.");
            modes[3]->click();
            expect(draft == Plan{3, 0, 0, 24000, 5000} && !batteryPanel->isVisible(), "DC lookup failed.");
            dcVoltage->setValue(31);
            dcCurrent->setValue(6);
            expect(draft == Plan{3, 0, 0, 30000, 5000}, "DC upper limits failed.");
            dcVoltage->setValue(0);
            dcCurrent->setValue(0);
            expect(draft == Plan{3, 0, 0, 2000, 200}, "DC lower limits failed.");
            dcVoltage->setValue(5.1);
            dcCurrent->setValue(1);
            storePreset("Bench supply");
            apply->click();
            break;
        case 4:
            expect(s.dc == Plan{3, 0, 0, 5100, 1000} && !s.active(), "DC set failed.");
            start->click();
            break;
        case 5: {
            expect(s.supply() && s.dcOn && s.task == Plan{3, 0, 0, 5100, 1000} && apply->isEnabled(), "DC on failed.");
            // Type 12 and press Enter, as a user would
            auto line = dcVoltage->findChild<QLineEdit *>();
            line->selectAll();
            for (auto [key, text] : {std::pair{Qt::Key_1, "1"}, {Qt::Key_2, "2"}, {Qt::Key_Return, "\r"}})
                for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
                    QKeyEvent event(type, key, Qt::NoModifier, text);
                    QCoreApplication::sendEvent(dcVoltage, &event);
                }
            break;
        }
        case 6:
            if (s.moving) {
                --step;
                break;
            }
            expect(s.supply() && s.task == Plan{3, 0, 0, 12000, 1000}, "Live change failed.");
            grab().save("q6-dc-preview.png");
            off->click();
            break;
        case 7:
            expect(!s.active() && start->isEnabled() && live->text() == "Output off", "Turning off failed.");
            start->click();
            off->click(); // an immediate second thought wins
            break;
        case 8:
            expect(!s.active(), "Off did not replace the start request.");
            reread = true;
            break;
        case 9:
            expect(draft == Plan{3, 0, 0, 12000, 1000} && catalog[2][2] == Plan{2, 2, 3, 3690, 1000}, "Reading back failed.");
            std::puts("Direct set, start, stop, DC on, live change, off, presets and tables passed");
            QCoreApplication::exit(0);
            return;
        }
        if (!order && !queued)
            poll.start(5);
    }

  public:
    Program(bool simulated, bool test, QString model = "Q6nanoB")
        : offline(simulated), testing(test), model(model) {
        if (testing && (!offline || !scratch.isValid()))
            qFatal("Lab tests require isolated offline settings");
        if (testing)
            settings = std::make_unique<QSettings>(scratch.filePath("test.ini"), QSettings::IniFormat);
        else
            settings = std::make_unique<QSettings>(QSettings::IniFormat, QSettings::UserScope, "Q6Control",
                                                   offline ? "LabPresets" : "DevicePresets");
        layoutUi();
        resize(1290, sizeHint().height());
        populate({0, 1, 0, 0, 0});
        poll.setSingleShot(true);
        timeout.setSingleShot(true);
        connect(&poll, &QTimer::timeout, this, [this] { next(); });
        connect(&timeout, &QTimer::timeout, this, [this] { fail("Emulator timed out."); });
        usb.reply = [this](Bytes p) { receive(p); };
        usb.fail = [this](QString s) {
            fail(stage == Catalog && catalogIndex == 0
                     ? QString("This charger’s firmware has no direct USB control. ") +
                           (reading.older ? "For the Q6nano see q6/extension/README.md."
                                          : "Install Q6nanoB-v1.2.0.11-usb2.fwd first.")
                     : s);
        };
        connect(&lab, &QProcess::readyReadStandardOutput, this, [this] {
            input += lab.readAllStandardOutput();
            while (input.size() >= 64) {
                auto p = input.left(64);
                input.remove(0, 64);
                receive(p);
            }
        });
        connect(&lab, &QProcess::errorOccurred, this, [this] { fail(lab.errorString()); });
        connect(&lab, &QProcess::finished, this,
                [this] { fail("Emulator stopped. Check Python and Unicorn 2.1.2."); });
        QTimer::singleShot(0, this, [this] { open(); });
        if (testing)
            QTimer::singleShot(20000, this, [this] { fail(QString("Lab test timed out at step %1.").arg(step)); });
    }
    ~Program() override {
        closed = true;
        lab.disconnect(this);
        stopLab();
    }
};
} // namespace q6
