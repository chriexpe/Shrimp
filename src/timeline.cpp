// SPDX-License-Identifier: GPL-3.0-or-later

#include "timeline.h"
#include "appearance.h"
#include "plan.h"
#include <QFontDatabase>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

static constexpr int inset = Papo::stageInset;
static constexpr int handle = 14;

QString Timeline::clockText(int ms) {
    const int seconds = ms / 1000;
    return QString("%1:%2.%3").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0')).arg(ms / 100 % 10);
}

Timeline::Timeline() : QSlider(Qt::Horizontal) {
    setFixedHeight(Papo::timelineHeight);
    setMouseTracking(true);
    setAccessibleName("Preview position");
    setToolTip("Drag the white handles to trim, or click the strip to seek.");
    connect(&decoder, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const auto bytes = decoder.readAllStandardOutput();
        if (!code && status == QProcess::NormalExit)
            frames[index].loadFromData(bytes, "PNG");
        if (!index && !frames.front().isNull())
            emit firstThumbnail(frames.front());
        ++index;
        update();
        if (index < frames.size())
            nextFrame();
    });
}

Timeline::~Timeline() {
    decoder.disconnect(this);
    if (decoder.state() != QProcess::NotRunning) {
        decoder.kill();
        decoder.waitForFinished();
    }
}

void Timeline::load(const QString &file, int durationMs) {
    path = file;
    setRange(0, durationMs);
    setSingleStep(100);
    setPageStep(1000);
    end = durationMs;
    QTimer::singleShot(0, this, &Timeline::nextFrame);
}

void Timeline::nextFrame() {
    // Seek independently so a long recording doesn't need to be decoded in full.
    const int ms = qRound((index + .5) * maximum() / frames.size());
    decoder.start("ffmpeg", thumbnailArguments(path, ms));
}

void Timeline::setTrim(int startMs, int endMs) {
    start = startMs;
    end = endMs;
    update();
}

int Timeline::pixel(int ms) const {
    return inset + qRound(double(ms) * (width() - 2 * inset) / maximum());
}

Timeline::Part Timeline::partAt(int x) const {
    const int left = qAbs(x - pixel(start));
    const int right = qAbs(x - pixel(end));
    if (qMin(left, right) > handle / 2 + 3)
        return Part::Position;
    if (left == right)
        return x <= pixel(start) ? Part::Start : Part::End;
    return left < right ? Part::Start : Part::End;
}

void Timeline::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton)
        return;
    active = partAt(event->pos().x());
    setSliderDown(true);
    if (active == Part::Position)
        drag(event->pos().x());
}

void Timeline::mouseMoveEvent(QMouseEvent *event) {
    if (isSliderDown())
        drag(event->pos().x());
    else
        setCursor(partAt(event->pos().x()) == Part::Position ? Qt::PointingHandCursor
                                                             : Qt::SizeHorCursor);
}

void Timeline::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton)
        setSliderDown(false);
}

void Timeline::drag(int x) {
    const double fraction = qBound(0., double(x - inset) / (width() - 2 * inset), 1.);
    const int ms = qRound(fraction * maximum());
    if (active == Part::Position)
        setValue(ms);
    else if (active == Part::Start)
        emit trimRequested(true, qMax(0, qMin(ms, end - 100)));
    else
        emit trimRequested(false, qMax(ms, start + qMin(100, maximum() - start)));
}

void Timeline::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.fillRect(rect(), QColor(Papo::stage));
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRect strip(inset, Papo::stageInset, width() - 2 * inset, Papo::stripHeight);
    p.save();
    QPainterPath outline;
    outline.addRoundedRect(strip, 6, 6);
    p.setClipPath(outline);

    for (int i = 0; i < int(frames.size()); ++i) {
        const int left = i * strip.width() / int(frames.size());
        const int right = (i + 1) * strip.width() / int(frames.size());
        const int gap = i == 0 ? 0 : Papo::xs;
        const QRect cell(strip.x() + left + gap, strip.y(), right - left - gap, strip.height());
        if (frames[i].isNull()) {
            p.fillRect(cell, QColor(Papo::graphite.pill));
            continue;
        }
        QRect crop(QPoint(), cell.size().scaled(frames[i].size(), Qt::KeepAspectRatio));
        crop.moveCenter(frames[i].rect().center());
        p.drawImage(cell, frames[i], crop);
    }
    p.restore();
    const int a = pixel(start), b = pixel(end);
    const QColor dim(0, 0, 0, Papo::scrimAlpha);
    p.fillRect(strip.x(), strip.y(), a - strip.x(), strip.height(), dim);
    p.fillRect(b, strip.y(), width() - inset - b, strip.height(), dim);
    p.setPen(QPen(Qt::white, 2));
    if (b > a)
        p.drawRoundedRect(QRectF(a, strip.y() - 1, b - a, strip.height() + 2), 6, 6);
    QColor grip(Papo::stage);
    grip.setAlphaF(.55);
    for (int x : {a, b}) {
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(x - handle / 2, strip.center().y() - 21, handle, 44), 5, 5);
        p.setPen(QPen(grip, 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(x, strip.center().y() - 7, x, strip.center().y() + 9);
    }

    const int x = pixel(value());
    p.setPen(QPen(QColor(Appearance::colors().accent), hasFocus() ? 3 : 2));
    p.drawLine(x, strip.top() - 10, x, strip.bottom() + 10);
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(11);
    p.setFont(font);
    const auto stamp = clockText(value());
    const int w = p.fontMetrics().horizontalAdvance(stamp) + 8;
    const QRect bubble(qBound(4, x - w / 2, width() - w - 4), 0, w, 16);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 153));
    p.drawRoundedRect(bubble, 4, 4);
    p.setPen(Qt::white);
    p.drawText(bubble, Qt::AlignCenter, stamp);
}
