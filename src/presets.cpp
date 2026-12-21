// SPDX-License-Identifier: GPL-3.0-or-later

#include "presets.h"
#include "editor.h"
#include <QFutureWatcher>
#include <QSettings>
#include <QShortcut>
#include <QtConcurrentRun>

static QSettings settings() {
    return QSettings(QSettings::IniFormat, QSettings::UserScope, "shrimp", "presets");
}

Preset readPreset() {
    const auto values = settings();
    Preset preset;
    const double mb = values.value("megabytes", 10).toDouble();
    if (mb >= 0.1 && mb <= 99999)
        preset.megabytes = mb;
    preset.limited = values.value("limited", true).toBool();
    const auto container = values.value("format").toString();
    for (auto format : {Format::Mp4, Format::WebM, Format::Mkv})
        if (extension(format) == container)
            preset.format = format;
    preset.codec = values.value("codec").toString();
    preset.gpu = values.value("gpu", false).toBool();
    preset.mute = values.value("mute", false).toBool();
    preset.anonymize = values.value("anonymize", false).toBool();
    const auto side = values.value("Resolution", -1).toInt();
    if (QList<int>{0, 1080, 720, 480, 360}.contains(side))
        preset.shortSide = side;
    const auto fps = values.value("Frame rate", -1).toInt();
    if (QList<int>{0, 60, 30, 24, 15}.contains(fps))
        preset.fps = fps;
    return preset;
}

void Editor::restorePreset() {
    const auto preset = readPreset();
    amount->setValue(preset.megabytes);
    limited->setChecked(preset.limited);
    resolution->setCurrentIndex(resolution->findData(preset.shortSide));
    fps->setCurrentIndex(fps->findData(preset.fps));
    mute->setChecked(!source.audio.isEmpty() && preset.mute);
    format->setCurrentIndex(int(preset.format));
    chooseDefault();
    anonymize->setChecked(preset.anonymize);

    auto *rescan = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
    connect(rescan, &QShortcut::activated, this, [this] {
        if (checking || job.running())
            return;
        const auto current = encoders.value(codec->currentData().toInt());
        loadEncoders(current.codec, current.hardware(), true);
    });
    loadEncoders(preset.codec, preset.gpu, false);
}

void Editor::loadEncoders(QString preferred, bool gpu, bool force) {
    // Keep the preview and editing controls responsive while testing local drivers.
    checking = true;
    preferencesButton->setEnabled(false);
    codec->clear();
    codec->addItem("Checking…");
    codec->setEnabled(false);
    auto *watcher = new QFutureWatcher<QList<Encoder>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, preferred, gpu] {
        encoders = watcher->result();
        watcher->deleteLater();
        checking = false;
        preferencesButton->setEnabled(true);
        refreshCodecs(preferred, gpu);
        updatePlan();
    });
    watcher->setFuture(QtConcurrent::run(availableEncoders, force));
}

int preferredEncoder(const QList<Encoder> &encoders, Format container, const QString &preferred,
                     bool gpu) {
    const QString fallback = container == Format::WebM ? "vp9" : "h264";
    int best = -1;
    int bestScore = -1;
    for (int i = 0; i < encoders.size(); ++i) {
        const auto &item = encoders[i];
        if (!item.formats.contains(container))
            continue;
        // Prefer the same codec on another backend if the saved GPU is unavailable.
        const int score = (item.codec == preferred  ? 4
                           : item.codec == fallback ? 2
                                                    : 0) +
                          (item.hardware() == gpu);
        if (score > bestScore) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

Plan autoCodecPlan(const Source &source, Edit edit, const QList<Encoder> &encoders, bool gpu) {
    const auto index = preferredEncoder(encoders, edit.format, {}, gpu);
    if (index < 0) {
        Plan plan;
        plan.error = "No working video encoder for this format. Check your FFmpeg installation.";
        return plan;
    }
    if (!edit.limit) {
        // Unlimited Auto optimizes for visual quality at the selected geometry.
        // Choose the codec before applying the CPU or GPU preference.
        edit.qualityCompression = true;
        edit.encoder = encoders[index];
        for (const auto &codec : {"av1", "hevc"}) {
            const int candidate = preferredEncoder(encoders, edit.format, codec, gpu);
            if (candidate >= 0 && encoders[candidate].codec == codec) {
                edit.encoder = encoders[candidate];
                break;
            }
        }
        return planExport(source, edit);
    }
    // Preserve compatible streams even if Auto would choose a different codec for encoding.
    for (const auto &encoder : encoders) {
        if (encoder.codec == source.video && encoder.formats.contains(edit.format)) {
            edit.encoder = encoder;
            const auto copy = planExport(source, edit);
            if (copy.remux)
                return copy;
            break;
        }
    }
    edit.encoder = encoders[index];
    for (const auto &encoder : encoders) {
        if (!encoder.formats.contains(edit.format) || encoder.hardware())
            continue;
        if (edit.encoder.codec == "h264" && encoder.name == "libx265")
            edit.autoHevc = encoder;
        if (edit.encoder.hardware() && encoder.codec == edit.encoder.codec)
            edit.cpuFallback = encoder;
    }
    return planExport(source, edit);
}

void Editor::refreshCodecs(QString preferred, bool gpu) {
    if (checking)
        return;
    const auto container = Format(format->currentIndex());
    const auto best = preferredEncoder(encoders, container, preferred, gpu);
    const QSignalBlocker block(codec);
    codec->clear();
    if (best >= 0)
        codec->addItem("Auto", -1);
    for (int i = 0; i < encoders.size(); ++i) {
        const auto &item = encoders[i];
        if (!item.formats.contains(container))
            continue;
        const int index = codec->count();
        codec->addItem(item.label(), i);
        codec->setItemData(index, (item.name + " " + item.device).trimmed(), Qt::ToolTipRole);
    }
    const bool automatic = preferred.isEmpty() || preferred == "auto";
    codec->setCurrentIndex(codec->findData(automatic ? -1 : best));
    codec->setEnabled(codec->count() > 0);
}

void Editor::savePreset() const {
    auto values = settings();
    values.setValue("limited", limited->isChecked());
    values.setValue("anonymize", anonymize->isChecked());
    values.setValue("megabytes", amount->value());
    values.setValue("format", extension(plan.edit.format));
    const bool automatic = codec->currentData().toInt() == -1;
    values.setValue("codec", automatic ? "auto" : plan.edit.encoder.codec);
    values.setValue("gpu", !automatic && plan.edit.encoder.hardware());
    for (auto *box : {resolution, fps})
        values.setValue(box->objectName(), box->currentData());
    if (!source.audio.isEmpty())
        values.setValue("mute", mute->isChecked());
}
