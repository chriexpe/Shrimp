// SPDX-License-Identifier: GPL-3.0-or-later

#include "preferences.h"
#include "appearance.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QGridLayout>
#include <QLabel>
#include <QListView>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStyledItemDelegate>
#include <algorithm>

namespace {
QSettings preferences() {
    return QSettings(QSettings::IniFormat, QSettings::UserScope, "shrimp", "preferences");
}

bool preferGpu(const QString &backend, const QString &priority) {
    return backend == "gpu" || (backend != "cpu" && priority != "quality");
}

bool supports(const QList<Encoder> &encoders, Format format, const QString &codec) {
    return std::any_of(encoders.cbegin(), encoders.cend(), [&](const Encoder &encoder) {
        return encoder.codec == codec && encoder.formats.contains(format);
    });
}
} // namespace

QString bestQualityCodec(const QList<Encoder> &encoders, Format format) {
    // A preference order, not an estimate of the quality of an individual clip.
    for (const auto *codec : {"vvc", "av1", "hevc", "vp9", "h264"})
        if (supports(encoders, format, codec))
            return codec;
    return {};
}

Preset compressionPreset(const QString &target) {
    const auto values = preferences();
    Preset preset;
    preset.shortcut = true;
    preset.limited = target != "auto";
    if (preset.limited)
        preset.megabytes = target.toInt();
    preset.codec = values.value("codec", "auto").toString();
    if (preset.codec != "legacy") {
        for (const auto format : {Format::WebM, Format::Mkv})
            if (values.value("format").toString() == extension(format))
                preset.format = format;
    }
    const auto priority = values.value("priority").toString();
    preset.priority = priority == "speed"     ? Priority::Speed
                      : priority == "quality" ? Priority::Quality
                                              : Priority::Balanced;
    preset.gpu = preferGpu(values.value("encoder").toString(), priority);
    const auto fps = values.value("fps", -1).toInt();
    preset.fps = fps == 0 || fps == 30 ? fps : -1;
    const auto audio = values.value("audio").toString();
    preset.mute = audio == "remove";
    preset.preserveAudio = audio == "preserve";
    preset.anonymize = values.value("anonymize", false).toBool();
    return preset;
}

void showPreferences(QWidget *parent, const QList<Encoder> &encoders) {
    QDialog dialog(parent);
    dialog.setWindowTitle("Preferences — Shrimp");
    Appearance::apply(&dialog);
    auto *body = new QVBoxLayout(&dialog);
    body->setContentsMargins(Papo::xl, Papo::xl, Papo::xl, Papo::xl);
    body->setSpacing(Papo::lg);
    auto *heading = new QLabel("Dolphin compression");
    heading->setObjectName("heading");
    body->addWidget(heading);
    auto *description = new QLabel("Applies to the four Compress shortcuts. The editor and Export with "
                                   "Last Settings keep their own settings.");
    description->setObjectName("source");
    description->setWordWrap(true);
    body->addWidget(description);
    Appearance::divider(body);
    auto *form = new QGridLayout;
    form->setHorizontalSpacing(Papo::xl);
    form->setVerticalSpacing(Papo::md);
    form->setColumnStretch(1, 1);
    body->addLayout(form);
    QList<QComboBox *> fields;
    auto field = [&](const QString &title, const QString &key) {
        auto *box = new QComboBox;
        box->setView(new QListView);
        box->setItemDelegate(new QStyledItemDelegate(box));
        box->setObjectName(key);
        box->setAccessibleName(title);
        box->setMinimumWidth(210);
        auto *label = new QLabel(title);
        label->setBuddy(box);
        const int row = fields.size();
        form->addWidget(label, row, 0);
        form->addWidget(box, row, 1);
        fields.append(box);
        return box;
    };
    auto *format = field("Output format", "format");
    format->addItem("MP4", "mp4");
    format->addItem("WebM", "webm");
    format->addItem("MKV", "mkv");
    auto *codec = field("Video codec", "codec");
    auto *backend = field("Encoder", "encoder");
    backend->addItem("Auto", "auto");
    backend->addItem("Prefer GPU", "gpu");
    backend->addItem("Prefer CPU", "cpu");
    auto *priority = field("Priority", "priority");
    priority->addItem("Balanced", "balanced");
    priority->addItem("Speed", "speed");
    priority->addItem("Quality", "quality");
    priority->setToolTip("Speed skips sample encodes. Quality favors slower encoder settings and "
                         "software when Encoder is Auto.");
    auto *fps = field("Frame rate", "fps");
    fps->addItem("Auto", -1);
    fps->addItem("Original fps", 0);
    fps->addItem("Up to 30 fps", 30);
    auto *audio = field("Audio", "audio");
    audio->addItem("Auto", "auto");
    audio->addItem("Preserve", "preserve");
    audio->addItem("Remove", "remove");
    audio->setToolTip("Preserve copies compatible audio and reserves its bitrate. Other tracks are "
                      "converted to AAC or Opus.");
    auto *anonymize = new QCheckBox("Anonymize output");
    anonymize->setObjectName("anonymize");
    anonymize->setToolTip(
        "Use a random filename and verify metadata removal for every compression shortcut.");
    body->addWidget(anonymize);
    auto *hint = new QLabel;
    hint->setObjectName("status");
    hint->setWordWrap(true);
    hint->setMinimumHeight(hint->fontMetrics().lineSpacing() * 2);
    body->addWidget(hint);
    Appearance::divider(body);
    auto *actions = new QHBoxLayout;
    body->addLayout(actions);
    auto *reset = new QPushButton("Defaults");
    auto *cancel = new QPushButton("Cancel");
    auto *save = new QPushButton("Save");
    save->setObjectName("export");
    save->setDefault(true);
    actions->addWidget(reset);
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(save);

    auto refresh = [&] {
        const auto container = Format(format->currentIndex());
        const auto choice = codec->currentData().toString();
        const bool legacy = choice == "legacy";
        format->setEnabled(!legacy);
        const bool gpu =
            preferGpu(backend->currentData().toString(), priority->currentData().toString());
        const auto preferred = choice == "best" ? bestQualityCodec(encoders, container)
                               : legacy         ? QString("h264")
                                                : choice;
        const int index = preferredEncoder(encoders, container, preferred, gpu);
        save->setEnabled(index >= 0);
        if (index < 0)
            hint->setText(
                "No working encoders for this format. Try another format or rescan with Ctrl+R.");
        else if (legacy)
            hint->setText("Legacy uses MP4, H.264 and AAC for compatibility with older players.");
        else if (choice == "auto")
            hint->setText("Shrimp chooses a codec based on the file size limit and available encoders.");
        else if (choice == "best")
            hint->setText("Best Quality prefers " + encoders[index].label() +
                          " here. Newer codecs may need newer players.");
        else
            hint->setText("Uses " + encoders[index].label() +
                          " for compression. Shrimp can switch encoders within this codec if needed.");
    };
    auto populateCodecs = [&](const QString &selected) {
        const QSignalBlocker block(codec);
        const auto container = Format(format->currentIndex());
        codec->clear();
        codec->addItem("Auto", "auto");
        if (supports(encoders, Format::Mp4, "h264"))
            codec->addItem("Legacy", "legacy");
        codec->addItem("Best Quality", "best");
        for (const auto &item : encoders)
            if (item.formats.contains(container) && codec->findData(item.codec) < 0)
                codec->addItem(item.codecLabel(), item.codec);
        codec->setCurrentIndex(qMax(0, codec->findData(selected)));
        refresh();
    };
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog,
                     [&] { populateCodecs(codec->currentData().toString()); });
    QObject::connect(codec, &QComboBox::currentIndexChanged, &dialog, [&] {
        if (codec->currentData().toString() == "legacy")
            format->setCurrentIndex(int(Format::Mp4));
        refresh();
    });
    for (auto *field : {backend, priority})
        QObject::connect(field, &QComboBox::currentIndexChanged, &dialog, refresh);
    auto values = preferences();
    auto load = [&](bool defaults) {
        anonymize->setChecked(!defaults && values.value("anonymize", false).toBool());
        for (auto *box : fields) {
            if (box == codec)
                continue;
            const QSignalBlocker block(box);
            auto value = values.value(box->objectName());
            if (box == fps && value.isValid())
                value = value.toInt();
            if (box == format && values.value("codec").toString() == "legacy")
                value = "mp4";
            box->setCurrentIndex(defaults ? 0 : qMax(0, box->findData(value)));
        }
        populateCodecs(defaults ? QString("auto") : values.value("codec").toString());
    };
    load(false);
    QObject::connect(reset, &QPushButton::clicked, &dialog, [&] { load(true); });
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(save, &QPushButton::clicked, &dialog, [&] {
        values.setValue("anonymize", anonymize->isChecked());
        for (const auto *box : fields)
            values.setValue(box->objectName(), box->currentData());
        values.sync();
        if (values.status() != QSettings::NoError) {
            QMessageBox::warning(&dialog, "Shrimp", "Could not save compression preferences.");
            return;
        }
        dialog.accept();
    });
    dialog.setFixedWidth(416);
    dialog.adjustSize();
    dialog.exec();
}
