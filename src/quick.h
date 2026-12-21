// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "presets.h"

Plan quickPlan(const Source &source, const QList<Encoder> &encoders, const Preset &preset);
QString quickDestination(const Plan &plan);
bool chooseConversion(const Source &source, const QList<Encoder> &encoders, Preset &preset);
int runQuick(const Source &source, Preset preset, bool convert);
int runAnonymize(const Source &source);
