// SPDX-License-Identifier: GPL-3.0-or-later

#include "appearance.h"
#include <QApplication>
#include <QFrame>
#include <QPainter>
#include <QStyleHints>

namespace Appearance {
const Papo::Palette &colors() {
    const auto scheme = qApp->styleHints()->colorScheme();
    const bool dark =
        scheme == Qt::ColorScheme::Dark ||
        (scheme == Qt::ColorScheme::Unknown && qApp->palette().window().color().lightness() < 128);
    return dark ? Papo::graphite : Papo::light;
}

void apply(QWidget *window) {
    const auto &c = colors();
    window->setObjectName("editor");
    window->setAttribute(Qt::WA_StyledBackground);
    // Papo-D7d-mock.html, video dialog. KDE supplies the native window frame and shadow.
    QString style = R"(
        QWidget { color: @primary; font-size: @body; }
        QWidget#editor { background: @pill; }
        QFrame#divider { background: @lineSubtle; border: 0; }
        QLabel, QCheckBox { background: transparent; }
        QLabel#heading { font-weight: 600; font-size: @title; }
        QPushButton#mark, QLabel#status { color: @muted; font-size: @control; }
        QLabel#status[error="true"] { color: @danger; }
        QLabel#source, QCheckBox { color: @secondary; font-size: @control; }
        QLabel#method { color: @primary; background: @lineSubtle; font-size: 11px;
                        font-weight: 600; padding: 2px 7px; border-radius: 6px; }
        QLabel#method[mode="copy"] { background: @copy; }
        QLabel#method[mode="encode"] { background: @encode; }
        QLabel#timer, QLabel#summary, QDoubleSpinBox { font-size: @control; }
        QLabel#timer { color: @secondary; }
        QLabel#summary { color: @muted; font-size: @caption; }
        QLineEdit, QComboBox, QDoubleSpinBox, QPushButton {
            background: @content; border: 1px solid @lineStrong; border-radius: 9px;
            min-height: 28px; padding: 0 10px; selection-background-color: @accentSoft;
            selection-color: @primary;
        }
        QLineEdit#destination { min-height: 30px; padding-right: 3px; }
        QDoubleSpinBox { padding: 0 4px; min-height: 26px; border-radius: @radius; }
        QDoubleSpinBox QLineEdit { background: transparent; border: none; padding: 0;
                                   min-height: 0; font-size: @control; }
        QComboBox, QPushButton { font-size: @control; }
        QComboBox { padding-right: 4px; combobox-popup: 0; }
        QComboBox::drop-down { border: none; width: 24px; }
        QComboBox::down-arrow { image: url(:/assets/chevron.svg); width: 14px; height: 14px; }
        QComboBox QListView {
            background-color: @pill; color: @primary; border: 1px solid @linePill; padding: 4px;
            selection-background-color: @accentSoft; selection-color: @link; font-size: @control;
        }
        QComboBox QListView::item { background-color: @pill; min-height: 30px; padding: 0 8px; }
        QComboBox QListView::item:selected, QComboBox QListView::item:hover {
            background-color: @accentSoft; color: @link; border-radius: @radius;
        }
        QCheckBox { spacing: 8px; }
        QCheckBox#limit { spacing: 0; }
        QCheckBox::indicator { width: 36px; height: 20px; border-radius: 10px;
                               background: @lineStrong; image: url(:/assets/off.svg); }
        QCheckBox::indicator:checked { background: @accent; image: url(:/assets/on.svg); }
        QCheckBox:focus { color: @link; }
        QCheckBox::indicator:focus { border: 1px solid @link; width: 34px; height: 18px; }
        QPushButton { background: transparent; padding: 0 12px; }
        QPushButton#preferences, QPushButton#randomizeName { padding: 0; font-size: 18px; }
        QPushButton#mark { border-color: transparent; padding: 0; }
        QPushButton:hover, QComboBox:hover { background: @hover; }
        QPushButton:pressed { background: @accentSoft; color: @link; }
        QFrame#segments { background: @sidebar; border: 1px solid @lineSubtle; border-radius: @radius; }
        QFrame#segments QPushButton { border: 1px solid transparent; border-radius: 6px;
            font-size: @control; font-weight: 500; color: @secondary; min-height: 24px; padding: 0 9px; }
        QFrame#segments QPushButton:hover { color: @primary; background: @hover; }
        QFrame#segments QPushButton:checked { background: @pill; color: @primary; border-color: @linePill; }
        QPushButton#play { background: @primary; border-radius: 16px; border: none; padding: 0; min-height: 32px; }
        QPushButton#play:hover, QPushButton#play:focus { background: @accent; }
        QPushButton#export { background: @accent; color: @accentOn; border-color: transparent; font-weight: 600; }
        QPushButton#export:hover, QPushButton#export:focus { background: @active; }
        QPushButton#export:disabled { background: @lineStrong; color: @muted; }
        QPushButton:focus, QLineEdit:focus, QComboBox:focus, QDoubleSpinBox:focus,
        QFrame#segments QPushButton:focus { border-color: @accent; }
        QDoubleSpinBox:disabled, QPushButton:disabled, QCheckBox:disabled { color: @muted; }
        QProgressBar { border: none; border-radius: 4px; background: @lineSubtle; max-height: 8px; }
        QProgressBar::chunk { background: @accent; border-radius: 4px; }
    )";
    auto px = [](int size) { return QString::number(size) + "px"; };
    auto tint = [](const char *color, int alpha) {
        const QColor value(color);
        return QString("rgba(%1,%2,%3,%4)")
            .arg(value.red())
            .arg(value.green())
            .arg(value.blue())
            .arg(alpha);
    };
    style.replace("@title", px(Papo::title))
        .replace("@body", px(Papo::body))
        .replace("@control", px(Papo::control))
        .replace("@caption", px(Papo::caption))
        .replace("@radius", px(Papo::controlRadius))
        .replace("@pill", c.pill)
        .replace("@content", c.content)
        .replace("@sidebar", c.sidebar)
        .replace("@lineSubtle", c.lineSubtle)
        .replace("@lineStrong", c.lineStrong)
        .replace("@linePill", c.linePill)
        .replace("@primary", c.primary)
        .replace("@secondary", c.secondary)
        .replace("@muted", c.muted)
        .replace("@hover", c.hover)
        .replace("@accentSoft", c.accentSoft)
        .replace("@accentOn", c.accentOn)
        .replace("@accent", c.accent)
        .replace("@link", c.link)
        .replace("@danger", c.danger)
        .replace("@copy", tint(c.success, 56))
        .replace("@encode", tint(c.warning, 64))
        .replace("@active", QColor(c.accent).lighter(&c == &Papo::graphite ? 115 : 90).name());
    window->setStyleSheet(style);
}

QHBoxLayout *segments(QBoxLayout *parent) {
    auto *frame = new QFrame;
    frame->setObjectName("segments");
    auto *layout = new QHBoxLayout(frame);
    layout->setContentsMargins(Papo::xs, Papo::xs, Papo::xs, Papo::xs);
    layout->setSpacing(Papo::xs);
    parent->addWidget(frame);
    return layout;
}

void divider(QVBoxLayout *parent) {
    auto *line = new QFrame;
    line->setObjectName("divider");
    line->setFixedHeight(1);
    parent->addWidget(line);
}

static QPixmap canvas() {
    QPixmap image(44, 44);
    image.setDevicePixelRatio(2.);
    image.fill(Qt::transparent);
    return image;
}

QIcon transport(bool playing) {
    auto image = canvas();
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(colors().content));
    if (playing) {
        p.drawRoundedRect(QRectF(6, 4, 3.5, 14), 1, 1);
        p.drawRoundedRect(QRectF(12.5, 4, 3.5, 14), 1, 1);
    } else {
        p.drawPolygon(QPolygon({{6, 4}, {18, 11}, {6, 18}}));
    }
    return QIcon(image);
}

QIcon shuffle() {
    auto image = canvas();
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(colors().secondary), 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(QPolygon({{2, 16}, {6, 16}, {15, 6}, {20, 6}}));
    p.drawPolyline(QPolygon({{2, 6}, {6, 6}, {8, 8}}));
    p.drawPolyline(QPolygon({{13, 14}, {15, 16}, {20, 16}}));
    for (int y : {6, 16})
        p.drawPolyline(QPolygon({{17, y - 3}, {20, y}, {17, y + 3}}));
    return QIcon(image);
}

QIcon folder() {
    auto image = canvas();
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(colors().secondary), 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolygon(QPolygon({{2, 5}, {9, 5}, {11, 7}, {20, 7}, {20, 18}, {2, 18}}));
    p.drawLine(2, 10, 20, 10);
    return QIcon(image);
}
} // namespace Appearance
