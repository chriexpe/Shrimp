// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QImage>
#include <QProcess>
#include <QSlider>
#include <array>

// The slider value is the playback position. The two handles select the exported range.
class Timeline : public QSlider {
    Q_OBJECT
public:
    Timeline();
    ~Timeline() override;
    void load(const QString &file, int durationMs);
    void setTrim(int startMs, int endMs);
    bool thumbnailsReady() const { return index == frames.size(); }
    static QString clockText(int ms);

signals:
    void firstThumbnail(const QImage &image);
    void trimRequested(bool start, int ms);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    enum class Part { Position, Start, End };
    Part partAt(int x) const;
    int pixel(int ms) const;
    void drag(int x);
    void nextFrame();

    int start = 0, end = 0;
    Part active = Part::Position;
    QString path;
    QProcess decoder;
    std::array<QImage, 10> frames;
    size_t index = 0;
};
