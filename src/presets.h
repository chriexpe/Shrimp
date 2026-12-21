// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "plan.h"

struct Preset {
    double megabytes = 10;
    bool limited = true;
    Format format = Format::Mp4;
    QString codec;
    bool gpu = false;
    int shortSide = -1;
    int fps = -1;
    bool mute = false;
    bool anonymize = false;
    // Only Dolphin compression shortcuts read the separate preferences file.
    bool shortcut = false;
    bool preserveAudio = false;
    Priority priority = Priority::Balanced;
};

Preset readPreset();
int preferredEncoder(const QList<Encoder> &encoders, Format format, const QString &codec, bool gpu);
Plan autoCodecPlan(const Source &source, Edit edit, const QList<Encoder> &encoders, bool gpu);
