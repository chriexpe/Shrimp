// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "encoder.h"
#include <QRect>
#include <QStringList>

struct Source {
    QString path;
    qint64 bytes = 0;
    int durationMs = 0;
    QSize size; // Display orientation and square pixels, as in the crop editor.
    bool anamorphic = false;
    double fps = 0;
    QString video, audio;
    bool hdr = false;
};

enum class Pass { Quality, Analysis, Final, Bitrate };

struct Edit {
    QRect crop;
    int startMs = 0, endMs = 0;
    qint64 limit = 0; // Bytes, zero for constant quality.
    Format format = Format::Mp4;
    Encoder encoder;
    int shortSide = -1; // -1 automatic, 0 keep, positive caps the shorter edge.
    int fps = 0;
    bool mute = false;
};

struct Plan {
    Source source;
    Edit edit;
    QSize output;
    int videoBps = 0, audioBps = 0;
    bool remux = false;
    QString error;

    int durationMs() const { return edit.endMs - edit.startMs; }
    bool fitAgain(qint64 measuredBytes);
};

QStringList thumbnailArguments(const QString &path, int ms);
QStringList probeArguments(const QString &path);
Source parseProbe(const QString &path, const QByteArray &json);
Plan planExport(const Source &source, Edit edit);
QStringList encodeArguments(const Plan &plan, Pass pass, const QString &output);
