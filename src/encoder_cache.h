// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "encoder.h"

// The cache stores which built-in candidates worked, never FFmpeg arguments.
namespace EncoderCache {
QString signature(const QList<Encoder> &candidates);
QList<Encoder> read(const QString &signature, const QList<Encoder> &candidates);
void write(const QString &signature, const QList<Encoder> &encoders);
} // namespace EncoderCache
