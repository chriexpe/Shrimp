// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "encoder.h"
#include <QDir>
#include <QRect>
#include <QStringList>

struct Source {
    QString path;
    qint64 bytes = 0;
    int durationMs = 0;
    QSize size; // Display orientation and square pixels, as in the crop editor.
    bool anamorphic = false;
    double fps = 0;
    bool vfr = false;
    QString video, audio;
    int audioChannels = 0;
    int audioBps = 0;
    bool hdr = false;
    QString container;

    QDir outputDirectory() const;
};

struct Edit {
    QRect crop;
    int startMs = 0, endMs = 0;
    qint64 limit = 0; // Bytes, zero for constant quality.
    Format format = Format::Mp4;
    Encoder encoder;
    int shortSide = -1; // -1 automatic, 0 keep, positive caps the shorter edge.
    int fps = -1;       // -1 automatic, 0 original, positive caps the frame rate.
    // Only Auto can change the chosen encoder. Both alternatives have passed the local probes.
    Encoder autoHevc, cpuFallback;
    bool mute = false;
    bool preserveAudio = false;
    bool legacy = false;
    Priority priority = Priority::Balanced;
    bool qualityCompression = false; // Encode even if the original streams would fit.
    bool onlyIfSmaller = false;      // A quick compression should never publish a larger copy.
    bool anonymize = false;
};

struct Plan {
    Source source;
    Edit edit;
    QSize output;
    double outputFps = 0; // 0 = preserve source frame cadence.
    int videoBps = 0, audioBps = 0, audioChannels = 2;
    bool sample = false;
    bool useQualityPass = false;
    bool copyAudio = false;
    bool remux = false;
    bool metadataOnly = false; // The standalone action keeps all audio and video streams.
    QString error;

    int durationMs() const { return edit.endMs - edit.startMs; }
    bool fitAgain(qint64 measuredBytes, qint64 videoPacketBytes = -1);
};

QStringList thumbnailArguments(const QString &path, int ms);
QStringList probeArguments(const QString &path);
Source parseProbe(const QString &path, const QByteArray &json);
Plan planExport(const Source &source, Edit edit);
QStringList encodeArguments(const Plan &plan, Pass pass, const QString &output);
