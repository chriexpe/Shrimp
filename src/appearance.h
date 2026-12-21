// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "tokens.h"
#include <QHBoxLayout>
#include <QIcon>
#include <QWidget>

namespace Appearance {
const Papo::Palette &colors();
void apply(QWidget *window);
QHBoxLayout *segments(QBoxLayout *parent);
void divider(QVBoxLayout *parent);
QIcon transport(bool playing);
QIcon folder();
QIcon shuffle();
} // namespace Appearance
