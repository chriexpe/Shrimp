// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QVideoSink>
#include <QWidget>

class Preview : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Free, Classic };

    explicit Preview(QWidget *parent = nullptr);
    QVideoSink sink;
    QRect crop() const { return selection; }
    void setSourceSize(QSize size);
    void setMode(Mode mode);
    void preset(int width, int height);
    bool hasFrame() const { return !frame.isNull(); }

signals:
    void changed();

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    enum class Drag { None, Draw, Move, TopLeft, TopRight, BottomLeft, BottomRight };

    QRect canvas() const;
    QRectF cropBox() const;
    QPoint sourcePoint(QPoint point) const;
    Drag gestureAt(QPoint point) const;
    void updateCursor(QPoint point);
    void resizeCorner(QPoint delta);
    void select(QRect rect);
    QImage frame;
    QSize source, aspect;
    QRect selection, initial;
    QPoint anchor;
    Mode mode = Mode::Free;
    Drag drag = Drag::None;
};
