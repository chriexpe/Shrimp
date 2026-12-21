// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "plan.h"
#include <QDir>

QString randomDestination(const QDir &dir, Format format);
Plan anonymizePlan(const Source &source);
bool cleanMetadata(const QByteArray &probe);
