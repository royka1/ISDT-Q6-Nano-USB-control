#pragma once
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace q6 {
// Readings over time, from the last minute to the last eight hours. All of it stays in memory while the window
// is open, so another time span shows the readings that are already there.
class History : public QWidget {
  public:
    struct Sample {
        qint64 at = 0;           // ms on a clock that never jumps
        int pack = 0, current = 0; // mV, mA
        int task = -1;           // running task: charge, discharge, storage, DC, or none
    };
    struct Span {
        const char *name;
        int seconds, step; // step: distance of the time marks
    };
    static constexpr Span spans[] = {{"1 minute", 60, 15},       {"5 minutes", 300, 60},   {"15 minutes", 900, 300},
                                     {"30 minutes", 1800, 600},  {"1 hour", 3600, 900},    {"2 hours", 7200, 1800},
                                     {"4 hours", 14400, 3600},   {"8 hours", 28800, 7200}};
    enum Channel { Voltage, Current };
    std::function<void()> changed; // new readings or another view
    QString empty = "Waiting for USB readings";

    History() {
        setMinimumSize(330, 200);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
    }
    void add(const Sample &s) {
        samples.push_back(s);
        // Forget what no span can show. In larger steps, because this moves the whole list.
        if (s.at - samples.front().at > (keep + 600) * 1000LL)
            samples.erase(samples.begin(), since(s.at - keep * 1000LL));
        notify();
    }
    void setSpan(int index) {
        span = std::clamp(index, 0, int(std::size(spans)) - 1);
        notify();
    }
    void setChannel(int c) {
        channel = Channel(c);
        notify();
    }
    size_t size() const { return samples.size(); }
    // Lowest and highest value in the time shown, or nothing
    std::optional<std::pair<double, double>> range() const {
        std::optional<std::pair<double, double>> r;
        if (!samples.empty())
            for (auto it = since(start()); it != samples.end(); ++it)
                r = r ? std::pair{qMin(r->first, value(*it)), qMax(r->second, value(*it))}
                      : std::pair{value(*it), value(*it)};
        return r;
    }
    QString text(double v, bool exact = false) const {
        return QString::number(v, 'f', exact ? 3 : 2) + (channel == Voltage ? " V" : " A");
    }

  private:
    static constexpr int keep = spans[std::size(spans) - 1].seconds;
    static constexpr int gap = 5000; // ms without readings that break the line
    std::vector<Sample> samples;
    int span = 1;
    Channel channel = Voltage;
    std::optional<double> mouse;

    void notify() {
        update();
        if (changed)
            changed();
    }
    qint64 start() const { return samples.back().at - spans[span].seconds * 1000LL; }
    std::vector<Sample>::const_iterator since(qint64 at) const {
        return std::lower_bound(samples.begin(), samples.end(), at,
                                [](const Sample &s, qint64 t) { return s.at < t; });
    }
    double value(const Sample &s) const {
        return (channel == Voltage ? s.pack : s.current) / 1000.;
    }
    static QString duration(int s) {
        return s % 3600 == 0 ? QString("%1 h").arg(s / 3600)
               : s % 60 == 0 ? QString("%1 min").arg(s / 60)
                             : QString("%1 s").arg(s);
    }
    static QString ago(qint64 ms) {
        const int s = int(ms / 1000);
        return s < 1      ? QString("now")
               : s < 60   ? QString("%1 s ago").arg(s)
               : s < 3600 ? QString("%1:%2 min ago").arg(s / 60).arg(s % 60, 2, 10, QChar('0'))
                          : QString("%1:%2 h ago").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0'));
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        mouse = e->position().x();
        update();
    }
    void leaveEvent(QEvent *) override {
        mouse.reset();
        update();
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        QFont font = this->font();
        font.setPixelSize(12);
        p.setFont(font);
        const QRectF area(52, 24, width() - 68, height() - 52);
        const auto limits = range();
        const QColor ink(channel == Voltage ? "#008876" : "#3d64cc");
        const QColor muted("#627877");
        double lo = 0, hi = 4, mark = 1; // mark: distance of the lines, always 1, 2 or 5 times a power of ten
        if (limits) {
            const double pad = qMax(.04, (limits->second - limits->first) * .05);
            const double rough = (limits->second - limits->first + 2 * pad) / 4;
            const double power = std::pow(10., std::floor(std::log10(rough)));
            mark = power * (rough > 5 * power ? 10 : rough > 2 * power ? 5 : rough > power ? 2 : 1);
            lo = std::floor((limits->first - pad) / mark) * mark;
            hi = std::ceil((limits->second + pad) / mark) * mark;
            if (channel == Voltage)
                lo = qMax(0., lo);
        }
        const int seconds = spans[span].seconds;
        auto x = [&](qint64 at) { return area.right() - (samples.back().at - at) / 1000. / seconds * area.width(); };
        auto y = [&](double v) { return area.bottom() - (v - lo) / (hi - lo) * area.height(); };

        // Tint the times in which a task was running, and name them where there is room
        if (limits) {
            static const char *names[] = {"Charge", "Discharge", "Storage", "DC Power"};
            for (auto it = since(start()); it != samples.end();) {
                auto last = it, next = it + 1;
                while (next != samples.end() && next->task == it->task && next->at - last->at <= gap)
                    last = next++;
                if (it->task >= 0 && it->task < 4) {
                    const QRectF r(x(it->at), area.top(), qMax(1., x(last->at) - x(it->at)), area.height());
                    p.fillRect(r, QColor("#edf5f2"));
                    if (r.width() > p.fontMetrics().horizontalAdvance(names[it->task]) + 8) {
                        p.setPen(muted);
                        p.drawText(QRectF(r.left(), 3, r.width(), 18), Qt::AlignCenter, names[it->task]);
                    }
                }
                it = next;
            }
        }
        const int digits = qMax(0, -int(std::floor(std::log10(mark) + 1e-9)));
        for (int i = 0, lines = qRound((hi - lo) / mark); i <= lines; i++) {
            const double line = area.bottom() - i * area.height() / lines;
            p.setPen(QColor("#dde7e6"));
            p.drawLine(QPointF(area.left(), line), QPointF(area.right(), line));
            p.setPen(muted);
            if (limits)
                p.drawText(QRectF(0, line - 9, 45, 18), Qt::AlignVCenter | Qt::AlignRight,
                           QString::number(lo + i * mark, 'f', digits));
        }
        p.setPen(muted);
        for (int s = 0; s <= seconds; s += spans[span].step)
            p.drawText(QRectF(area.right() - double(s) / seconds * area.width() - 32, area.bottom() + 6, 64, 18),
                       Qt::AlignCenter, s ? "−" + duration(s) : "now");
        if (!limits) {
            p.setPen(QColor("#567371"));
            p.drawText(area, Qt::AlignCenter, empty);
            return;
        }

        // Hours of readings are far more than there are pixels. First, lowest, highest and last value of
        // every pixel column draw the same line, and no short dip gets lost.
        QPainterPath path;
        QPointF end;
        const Sample *before = nullptr;
        int column = -1;
        double first = 0, low = 0, high = 0, latest = 0;
        auto flush = [&](double at) {
            if (column < 0)
                return;
            for (double v : {low, high, latest})
                path.lineTo(at, y(v));
        };
        for (auto it = since(start()); it != samples.end(); ++it) {
            const double v = value(*it);
            const double px = x(it->at);
            const bool cut = !before || it->at - before->at > gap;
            if (cut || int(px) != column) {
                flush(column + .5);
                column = int(px);
                first = low = high = v;
                if (cut)
                    path.moveTo(column + .5, y(first));
                else
                    path.lineTo(column + .5, y(first));
            }
            low = qMin(low, v);
            high = qMax(high, v);
            latest = v;
            end = {column + .5, y(latest)};
            before = &*it;
        }
        flush(column + .5);
        p.setPen(QPen(ink, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setPen(QPen(Qt::white, 2));
        p.setBrush(ink);
        p.drawEllipse(end, 5, 5);
        if (mouse && *mouse >= area.left() && *mouse <= area.right())
            readout(p, area, x, y, ink);
    }
    template <class X, class Y> void readout(QPainter &p, const QRectF &area, X x, Y y, const QColor &ink) const {
        const Sample *best = nullptr;
        const qint64 wanted = samples.back().at -
                              qint64((area.right() - *mouse) / area.width() * spans[span].seconds * 1000.);
        const auto from = since(wanted);
        for (auto it = from == samples.begin() ? from : from - 1; it != samples.end() && it <= from; ++it)
            if (it->at >= start() && (!best || qAbs(it->at - wanted) < qAbs(best->at - wanted)))
                best = &*it;
        if (!best || qAbs(x(best->at) - *mouse) > 12) // no readings here
            return;
        const QPointF pt(x(best->at), y(value(*best)));
        p.setPen(QPen(QColor("#9fb5b2"), 1));
        p.drawLine(QPointF(pt.x(), area.top()), QPointF(pt.x(), area.bottom()));
        p.setPen(QPen(Qt::white, 2));
        p.setBrush(ink);
        p.drawEllipse(pt, 5, 5);
        const QString line = text(value(*best), true) + "   ·   " + ago(samples.back().at - best->at);
        const double w = p.fontMetrics().horizontalAdvance(line) + 20;
        QRectF box(qBound(area.left(), pt.x() - w / 2, area.right() - w), pt.y() - 40, w, 26);
        if (box.top() < area.top())
            box.moveTop(pt.y() + 14);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#122e31"));
        p.drawRoundedRect(box, 6, 6);
        p.setPen(Qt::white);
        p.drawText(box, Qt::AlignCenter, line);
    }
};
} // namespace q6
