// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "export.h"

// Returns false if the desktop has no running Plasma job server.
bool trackExport(Export &task, const Plan &plan, const QString &destination);
