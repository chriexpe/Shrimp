// SPDX-License-Identifier: GPL-3.0-or-later

#include "quick.h"
#include "appearance.h"
#include "desktop_export.h"
#include "preferences.h"
#include "privacy.h"
#include <QApplication>
#include <QButtonGroup>
#include <QDir>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTimer>
#include <limits>
#include <memory>

static Edit quickEdit(const Source &source, const Preset &preset) {
    Edit edit;
    edit.crop = QRect(QPoint(), source.size);
    edit.endMs = source.durationMs;
    edit.format = preset.format;
    edit.limit = preset.limited ? qRound64(preset.megabytes * 1000000) : 0;
    edit.shortSide = preset.shortSide;
    edit.fps = preset.fps;
    edit.mute = preset.mute && !source.audio.isEmpty();
    edit.anonymize = preset.anonymize;
    edit.priority = preset.priority;
    edit.preserveAudio = preset.preserveAudio;
    edit.legacy = preset.codec == "legacy";
    edit.qualityCompression = !preset.limited && (preset.shortcut || preset.codec == "auto");
    edit.onlyIfSmaller = edit.qualityCompression &&
                         (preset.shortcut || (!edit.mute && edit.fps <= 0 && edit.shortSide <= 0));
    return edit;
}

Plan quickPlan(const Source &source, const QList<Encoder> &encoders, const Preset &preset) {
    auto edit = quickEdit(source, preset);
    if (preset.codec == "auto") {
        const bool gpu = preset.gpu || (!preset.shortcut && !preset.limited);
        return autoCodecPlan(source, edit, encoders, gpu);
    }
    const auto desired = edit.legacy              ? QString("h264")
                         : preset.codec == "best" ? bestQualityCodec(encoders, edit.format)
                                                  : preset.codec;
    const int index = preferredEncoder(encoders, edit.format, desired, preset.gpu);
    if (index < 0 || encoders[index].codec != desired) {
        Plan failed;
        failed.error =
            preset.shortcut
                ? "This video codec is unavailable. Check Dolphin compression preferences in Shrimp."
                : "This video codec is unavailable. Open the editor to choose another encoder.";
        return failed;
    }
    edit.encoder = encoders[index];
    if (preset.shortcut && preset.limited && edit.encoder.hardware()) {
        const auto &cpu = encoders[preferredEncoder(encoders, edit.format, desired, false)];
        if (!cpu.hardware() && cpu.codec == desired)
            edit.cpuFallback = cpu;
    }
    return planExport(source, edit);
}

QString quickDestination(const Plan &plan) {
    const QFileInfo input(plan.source.path);
    const auto dir = plan.source.outputDirectory();
    const auto &edit = plan.edit;
    if (edit.anonymize)
        return randomDestination(dir, edit.format);
    const auto tag = edit.limit                ? QString::number(edit.limit / 1000000., 'g', 7) + "MB"
                     : edit.qualityCompression ? QString("compressed")
                                               : edit.encoder.codec;
    const auto base = dir.filePath(input.completeBaseName() + "-" + tag);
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
            preset.fps = 0;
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

static int runQuickExport(const Plan &plan, std::function<Plan()> prepare = {});

int runAnonymize(const Source &source) {
    return runQuickExport(anonymizePlan(source));
}

int runQuick(const Source &source, Preset preset, bool convert) {
    // A size shortcut already determines the filename. Start its Plasma job before
    // discovery so even a cold cache can be checked and cancelled without a window.
    if (!convert && (preset.shortcut || preset.limited || preset.codec == "auto")) {
        Plan plan;
        plan.source = source;
        plan.edit = quickEdit(source, preset);
        return runQuickExport(
            plan, [source, preset] { return quickPlan(source, availableEncoders(), preset); });
    }
    qApp->setQuitOnLastWindowClosed(false);
    const auto encoders = availableEncoders();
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
    return runQuickExport(plan);
}

static int runQuickExport(const Plan &plan, std::function<Plan()> prepare) {
    qApp->setQuitOnLastWindowClosed(false);
    const auto path = quickDestination(plan);
    Export task;
    // QProgressDialog starts its own force-show timer even if show() is never called.
    std::unique_ptr<QProgressDialog> fallback;
    if (!trackExport(task, plan, path)) {
        fallback = std::make_unique<QProgressDialog>("Preparing export…", "Cancel", 0, 100);
        fallback->setWindowFlag(Qt::WindowMinimizeButtonHint);
        fallback->setAttribute(Qt::WA_ShowWithoutActivating);
        fallback->setMinimumDuration(std::numeric_limits<int>::max());
        QTimer::singleShot(400, fallback.get(), &QWidget::showMinimized);
        QObject::connect(fallback.get(), &QProgressDialog::canceled, &task, &Export::cancel);
        QObject::connect(&task, &Export::progress, fallback.get(),
                         [&](int percent, const QString &phase) {
                             fallback->setLabelText(phase);
                             fallback->setValue(percent);
                         });
    }
    QObject::connect(
        &task, &Export::finished, &task,
        [&](const QString &, const QString &error) {
            if (fallback) {
                fallback.reset();
                if (!error.isEmpty())
                    QMessageBox::warning(nullptr, "Shrimp", error.left(500));
            }
            qApp->exit(error.isEmpty() ? 0 : 1);
        },
        Qt::QueuedConnection);
    QTimer::singleShot(0, &task, [&] {
        if (prepare)
            task.prepareAndStart(std::move(prepare), path);
        else
            task.start(plan, path);
    });
    return qApp->exec();
}
