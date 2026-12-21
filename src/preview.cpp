// SPDX-License-Identifier: GPL-3.0-or-later

#include "preview.h"
#include "tokens.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVideoFrame>

static constexpr int gripLength = 14;

Preview::Preview(QWidget *parent) : QWidget(parent) {
    setMinimumSize(320, 180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setMode(Mode::Free);
    connect(&sink, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame &video) {
        if (!video.isValid())
            return;
        frame = video.toImage();
        // toImage applies surface transforms. Frame-level transforms are separate.
        if (video.rotation() != QtVideo::Rotation::None)
            frame = frame.transformed(QTransform().rotate(int(video.rotation())));
        if (video.mirrored())
            frame = frame.transformed(QTransform::fromScale(-1, 1));
        update();
    });
}

void Preview::setSourceSize(QSize size) {
    aspect = source = size;
    select(QRect(QPoint(), size));
}

void Preview::select(QRect rect) {
    if (selection == rect)
        return;
    selection = rect;
    update();
    emit changed();
}

void Preview::setMode(Mode next) {
    drag = Drag::None;
    mode = next;
    if (mode == Mode::Classic) {
        aspect = selection.size();
        if (selection.size() == source)
            preset(source.width(), source.height());
        setToolTip(
            "Drag the crop to move it. Drag a corner to resize at a fixed ratio. Right-click to reset.");
    } else {
        setToolTip("Drag to draw a crop. Move it from inside or resize it from any corner. Right-click "
                   "to reset.");
    }
    updateCursor(mapFromGlobal(QCursor::pos()));
    update();
}

void Preview::preset(int width, int height) {
    drag = Drag::None;
    aspect = width ? QSize(width, height) : source;
    QSize size = aspect.scaled(source, Qt::KeepAspectRatio);
    // Leave room to reposition even when the chosen ratio matches the video.
    if (width && mode == Mode::Classic && size == source)
        size *= .8;
    size = size.expandedTo(QSize(2, 2)).boundedTo(source);
    select(QRect((source.width() - size.width()) / 2, (source.height() - size.height()) / 2,
                 size.width(), size.height()));
}

QRect Preview::canvas() const {
    QRect area(QPoint(), source.scaled(size(), Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    area.moveCenter(rect().center());
    return area;
}

// The right and bottom edges are exclusive, as in FFmpeg's x, y, width, height.
QRectF Preview::cropBox() const {
    const auto area = canvas();
    const QTransform map(double(area.width()) / source.width(), 0, 0,
                         double(area.height()) / source.height(), area.x(), area.y());
    return map.mapRect(QRectF(selection));
}

QPoint Preview::sourcePoint(QPoint point) const {
    const auto area = canvas();
    const auto relative = point - area.topLeft();
    return {qRound(relative.x() * double(source.width()) / area.width()),
            qRound(relative.y() * double(source.height()) / area.height())};
}

Preview::Drag Preview::gestureAt(QPoint point) const {
    if (source.isEmpty())
        return Drag::None;
    if (selection.size() != source || mode == Mode::Classic) {
        const auto box = cropBox();
        const bool left = point.x() < box.center().x();
        const bool top = point.y() < box.center().y();
        // Cover the entire visible grip. Keep the outside hit area usable even
        // when the crop is too small to grab from the inside.
        const double dx = left ? point.x() - box.left() : box.right() - point.x();
        const double dy = top ? point.y() - box.top() : box.bottom() - point.y();
        const auto nearEdge = [](double offset, double length) {
            return offset >= -10 && offset <= qMin(gripLength + 4., length / 3);
        };
        if (nearEdge(dx, box.width()) && nearEdge(dy, box.height())) {
            if (top)
                return left ? Drag::TopLeft : Drag::TopRight;
            return left ? Drag::BottomLeft : Drag::BottomRight;
        }
        if (box.contains(point))
            return Drag::Move;
    }
    if (mode == Mode::Free && canvas().contains(point))
        return Drag::Draw;
    return Drag::None;
}

void Preview::updateCursor(QPoint point) {
    switch (drag == Drag::None ? gestureAt(point) : drag) {
    case Drag::TopLeft:
    case Drag::BottomRight:
        setCursor(Qt::SizeFDiagCursor);
        break;
    case Drag::TopRight:
    case Drag::BottomLeft:
        setCursor(Qt::SizeBDiagCursor);
        break;
    case Drag::Move:
        setCursor(drag == Drag::Move ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
        break;
    case Drag::Draw:
        setCursor(Qt::CrossCursor);
        break;
    case Drag::None:
        unsetCursor();
        break;
    }
}

void Preview::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::RightButton) {
        preset(0, 0);
        updateCursor(event->pos());
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    drag = gestureAt(event->pos());
    anchor = sourcePoint(event->pos());
    initial = selection;
    update();
    updateCursor(event->pos());
}

void Preview::resizeCorner(QPoint delta) {
    const bool left = drag == Drag::TopLeft || drag == Drag::BottomLeft;
    const bool top = drag == Drag::TopLeft || drag == Drag::TopRight;
    const int x = left ? initial.x() + initial.width() : initial.x();
    const int y = top ? initial.y() + initial.height() : initial.y();
    const int maxW = left ? x : source.width() - x;
    const int maxH = top ? y : source.height() - y;
    int w = initial.width() + (left ? -delta.x() : delta.x());
    int h = initial.height() + (top ? -delta.y() : delta.y());
    if (mode == Mode::Classic) {
        // Project the pointer onto the locked diagonal, then stop at the first frame edge.
        const double a = aspect.width(), b = aspect.height();
        const double scale = qMin((a * w + b * h) / (a * a + b * b), qMin(maxW / a, maxH / b));
        const double minimum = qMax(2 / a, 2 / b);
        w = qRound(a * qMax(minimum, scale));
        h = qRound(b * qMax(minimum, scale));
    }
    w = qBound(2, w, maxW);
    h = qBound(2, h, maxH);
    select(QRect(left ? x - w : x, top ? y - h : y, w, h));
}

void Preview::mouseMoveEvent(QMouseEvent *event) {
    if (drag == Drag::None) {
        updateCursor(event->pos());
        return;
    }
    auto point = sourcePoint(event->pos());
    if (drag == Drag::Move) {
        auto pos = initial.topLeft() + point - anchor;
        pos.setX(qBound(0, pos.x(), source.width() - initial.width()));
        pos.setY(qBound(0, pos.y(), source.height() - initial.height()));
        select(QRect(pos, initial.size()));
    } else if (drag == Drag::Draw) {
        point.setX(qBound(0, point.x(), source.width()));
        point.setY(qBound(0, point.y(), source.height()));
        const auto delta = point - anchor;
        if (qAbs(delta.x()) >= 2 && qAbs(delta.y()) >= 2)
            select({qMin(anchor.x(), point.x()), qMin(anchor.y(), point.y()), qAbs(delta.x()),
                    qAbs(delta.y())});
    } else {
        resizeCorner(point - anchor);
    }
}

void Preview::mouseReleaseEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        drag = Drag::None;
        update();
        updateCursor(event->pos());
    }
}

void Preview::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(Papo::stage));
    if (frame.isNull() || source.isEmpty()) {
        painter.setPen(Qt::white);
        painter.drawText(rect(), Qt::AlignCenter, "Loading preview…");
        return;
    }
    const auto area = canvas();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(area, frame);
    if (selection.size() == source && mode == Mode::Free)
        return;
    const auto box = cropBox().toRect();
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath mask;
    mask.addRect(area);
    const QRectF frameRect = QRectF(box).adjusted(1, 1, -1, -1);
    mask.addRoundedRect(frameRect, Papo::cardRadius, Papo::cardRadius);
    painter.fillPath(mask, QColor(0, 0, 0, Papo::scrimAlpha));
    painter.setPen(QPen(Qt::white, 2));
    painter.drawRoundedRect(frameRect, Papo::cardRadius, Papo::cardRadius);
    if (drag != Drag::None) {
        painter.setPen(QColor(255, 255, 255, 90));
        for (int i : {1, 2}) {
            const int x = box.x() + box.width() * i / 3;
            const int y = box.y() + box.height() * i / 3;
            painter.drawLine(x, box.top(), x, box.bottom());
            painter.drawLine(box.left(), y, box.right(), y);
        }
    }

    // L-shaped grips remain visible when the selection is flush with the canvas.
    const int arm = qMin(gripLength, qMin(box.width(), box.height()) / 3);
    for (const auto corner : {box.topLeft(), box.topRight(), box.bottomLeft(), box.bottomRight()}) {
        const int sx = corner.x() == box.left() ? 1 : -1;
        const int sy = corner.y() == box.top() ? 1 : -1;
        const QPoint origin = corner - QPoint(sx * 2, sy * 2);
        const QPolygon grip({origin + QPoint(sx * arm, 0), origin, origin + QPoint(0, sy * arm)});
        painter.setPen(QPen(QColor(0, 0, 0, 150), 6, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        painter.drawPolyline(grip);
        painter.setPen(QPen(Qt::white, 3, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        painter.drawPolyline(grip);
    }
}
