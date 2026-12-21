// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QStringList>

enum class Format { Mp4, WebM, Mkv };
enum class Priority { Balanced, Speed, Quality };
enum class Pass { Quality, Analysis, Final, Bitrate };

QString extension(Format format);

struct Encoder {
    QString codec; // ffprobe codec name, independent of the FFmpeg implementation.
    QString name;
    QString device;
    QList<Format> formats;

    bool hardware() const { return !name.startsWith("lib"); }
    bool twoPass() const { return name == "libx264" || name == "libx265" || name == "libvpx-vp9"; }
    QString codecLabel() const;
    QString label() const;
    QStringList deviceOptions() const;
    QStringList videoOptions(int bps, Pass pass, Format format,
                             Priority priority = Priority::Balanced) const;
    void prepareFrames(QStringList &filters) const;
};

// Each result passed a small synthetic encode on this machine. Run off the UI thread.
QList<Encoder> availableEncoders(bool force = false);
