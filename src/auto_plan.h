// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "plan.h"
#include <atomic>

extern const QStringList localInput;
QString cadenceFilter(const Plan &plan, double fps);
QStringList frameFilters(const Plan &plan, QSize output);
QSize scaledDimensions(QSize crop, int targetShort);
double comfortableBps(QSize dim, double fps, const QString &codec);
int priorShortSide(QSize crop, double fps, int videoBps, const QString &codec, double demand = 0.5);
void refineAutoPlan(Plan &plan, const QString &scratchDir, const std::atomic_bool &cancelled);
qint64 measureVideoPacketBytes(const QString &path, const std::atomic_bool &cancelled);
