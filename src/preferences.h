// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "presets.h"

class QWidget;

Preset compressionPreset(const QString &target);
QString bestQualityCodec(const QList<Encoder> &encoders, Format format);
void showPreferences(QWidget *parent, const QList<Encoder> &encoders);
