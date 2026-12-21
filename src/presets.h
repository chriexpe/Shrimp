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
    int fps = 0;
    bool mute = false;
};

Preset readPreset();
int preferredEncoder(const QList<Encoder> &encoders, Format format, const QString &codec, bool gpu);
