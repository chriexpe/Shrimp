// SPDX-License-Identifier: GPL-3.0-or-later

#include "quick.h"
#include "appearance.h"
#include "desktop_export.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <QtConcurrentRun>

Plan quickPlan(const Source &source, const QList<Encoder> &encoders, const Preset &preset) {
    Edit edit;
    edit.crop = QRect(QPoint(), source.size);
    edit.endMs = source.durationMs;
    edit.format = preset.format;
    edit.limit = preset.limited ? qRound64(preset.megabytes * 1000000) : 0;
    edit.shortSide = preset.shortSide;
    edit.fps = preset.fps;
    edit.mute = preset.mute && !source.audio.isEmpty();
    const int index = preferredEncoder(encoders, preset.format, preset.codec, preset.gpu);
    if (index < 0 || encoders[index].codec != preset.codec) {
        Plan failed;
        failed.error = "This video codec is unavailable. Open the editor to choose another encoder.";
        return failed;
    }
    edit.encoder = encoders[index];
    return planExport(source, edit);
}

QString quickDestination(const Plan &plan) {
    const QFileInfo input(plan.source.path);
    const auto &edit = plan.edit;
    const auto tag =
        edit.limit ? QString::number(edit.limit / 1000000., 'g', 7) + "MB" : edit.encoder.codec;
    const auto base = input.dir().filePath(input.completeBaseName() + "-" + tag);
    const auto suffix = "." + extension(edit.format);
    auto path = base + suffix;
    for (int i = 2; QFileInfo::exists(path) || QFileInfo(path).isSymLink(); ++i)
        path = base + "-" + QString::number(i) + suffix;
    return path;
}

bool chooseConversion(const Source &source, const QList<Encoder> &encoders, Preset &preset) {
    QDialog dialog;
    dialog.setWindowTitle("Convert video — Shrimp");
    Appearance::apply(&dialog);
    auto *body = new QVBoxLayout(&dialog);
    body->setSizeConstraint(QLayout::SetFixedSize);
    body->setContentsMargins(Papo::xl, Papo::xl, Papo::xl, 14);
    body->setSpacing(Papo::lg);
    auto *name = new QLabel;
    name->setObjectName("heading");
    name->setTextFormat(Qt::PlainText);
    name->setText(
        name->fontMetrics().elidedText(QFileInfo(source.path).fileName(), Qt::ElideMiddle, 300));
    name->setToolTip(source.path);
    body->addWidget(name);
    auto *formats = Appearance::segments(body);
    QButtonGroup group(&dialog);
    auto *hint = new QLabel("Choose a codec to save a new copy.");
    hint->setObjectName("status");
    body->addWidget(hint);
    auto *grid = new QGridLayout;
    grid->setSpacing(Papo::md);
    body->addLayout(grid);
    QList<QPushButton *> choices;
    int row = -1;
    QString last;
    for (const auto &encoder : encoders) {
        auto *button = new QPushButton(encoder.label());
        button->setMinimumWidth(128);
        button->setAutoDefault(false);
        button->setToolTip((encoder.name + " " + encoder.device).trimmed());
        if (last != encoder.codec)
            ++row;
        last = encoder.codec;
        grid->addWidget(button, row, encoder.hardware() ? 1 : 0);
        choices.append(button);
        QObject::connect(button, &QPushButton::clicked, &dialog, [&, encoder] {
            preset = {};
            preset.limited = false;
            preset.format = Format(group.checkedId());
            preset.codec = encoder.codec;
            preset.gpu = encoder.hardware();
            dialog.accept();
        });
    }
    QObject::connect(&group, &QButtonGroup::idClicked, &dialog, [&](int id) {
        for (int i = 0; i < choices.size(); ++i)
            choices[i]->setVisible(encoders[i].formats.contains(Format(id)));
    });
    QPushButton *initial = nullptr;
    for (auto format : {Format::Mp4, Format::WebM, Format::Mkv}) {
        if (preferredEncoder(encoders, format, {}, false) < 0)
            continue;
        auto *button = new QPushButton(format == Format::WebM ? "WebM" : extension(format).toUpper());
        button->setAutoDefault(false);
        button->setCheckable(true);
        group.addButton(button, int(format));
        formats->addWidget(button);
        if (!initial || preset.format == format)
            initial = button;
    }
    if (!initial)
        return false;
    initial->click();
    Appearance::divider(body);
    auto *cancel = new QPushButton("Cancel");
    cancel->setAutoDefault(false);
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    body->addWidget(cancel, 0, Qt::AlignRight);
    return dialog.exec() == QDialog::Accepted;
}

int runQuick(const Source &source, Preset preset, bool convert) {
    qApp->setQuitOnLastWindowClosed(false);
    QProgressDialog checking("Checking available encoders…", "Cancel", 0, 0);
    QTimer delay;
    delay.setSingleShot(true);
    QObject::connect(&delay, &QTimer::timeout, &checking, &QProgressDialog::show);
    delay.start(400);
    QFutureWatcher<QList<Encoder>> watcher;
    QEventLoop wait;
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &wait, &QEventLoop::quit);
    QObject::connect(&checking, &QProgressDialog::canceled, &wait, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run(availableEncoders, false));
    wait.exec();
    delay.stop();
    if (checking.wasCanceled())
        return 0;
    checking.reset();
    const auto encoders = watcher.result();
    if (encoders.isEmpty()) {
        QMessageBox::warning(nullptr, "Shrimp", "No working video encoders found. Check FFmpeg.");
        return 1;
    }
    if (convert && !chooseConversion(source, encoders, preset))
        return 0;
    const auto plan = quickPlan(source, encoders, preset);
    if (!plan.error.isEmpty()) {
        QMessageBox::warning(nullptr, "Shrimp", plan.error);
        return 1;
    }
    const auto path = quickDestination(plan);
    Export task;
    QProgressDialog fallback("Preparing export…", "Cancel", 0, 100);
    const bool tracked = trackExport(task, plan, path);
    if (!tracked) {
        fallback.show();
        QObject::connect(&fallback, &QProgressDialog::canceled, &task, &Export::cancel);
        QObject::connect(&task, &Export::progress, &fallback, [&](int percent, const QString &phase) {
            fallback.setLabelText(phase);
            fallback.setValue(percent);
        });
    }
    QObject::connect(
        &task, &Export::finished, &task,
        [&](const QString &result, const QString &error) {
            if (!tracked) {
                fallback.hide();
                if (!error.isEmpty())
                    QMessageBox::warning(nullptr, "Shrimp", error.left(500));
                else if (!result.isEmpty())
                    QMessageBox::information(nullptr, "Shrimp", "Saved " + result);
            }
            qApp->exit(error.isEmpty() ? 0 : 1);
        },
        Qt::QueuedConnection);
    QTimer::singleShot(0, &task, [&] { task.start(plan, path); });
    return qApp->exec();
}
