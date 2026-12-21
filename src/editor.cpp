// SPDX-License-Identifier: GPL-3.0-or-later

#include "editor.h"
#include "desktop_export.h"
#include "preferences.h"
#include "presets.h"
#include "privacy.h"
#include <QAction>
#include <QButtonGroup>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFontDatabase>
#include <QListView>
#include <QShortcut>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QStylePainter>
#include <QStyledItemDelegate>

#include "appearance.h"

// The mock separates the stem and suffix. Keep the absolute path as the actual
// value so editing, copying and validation use exactly the path FFmpeg will save.
class DestinationField final : public QLineEdit {
public:
    DestinationField() {
        setObjectName("destination");
        setAccessibleName("Save to");
        connect(this, &QLineEdit::textChanged, this, &QWidget::setToolTip);
    }

protected:
    void paintEvent(QPaintEvent *event) override {
        const QFileInfo path(text());
        if (hasFocus() || !path.isAbsolute() || path.completeBaseName().isEmpty() ||
            path.suffix().isEmpty())
            return QLineEdit::paintEvent(event);
        QStylePainter p(this);
        QStyleOptionFrame frame;
        initStyleOption(&frame);
        p.drawPrimitive(QStyle::PE_PanelLineEdit, frame);
        const auto &c = Appearance::colors();
        auto bounds = rect().adjusted(11, 0, -36, 0);
        const auto suffix = "." + path.suffix();
        const int suffixWidth = fontMetrics().horizontalAdvance(suffix);
        if (suffixWidth > bounds.width() / 2) {
            p.setPen(QColor(c.primary));
            p.drawText(bounds, Qt::AlignVCenter,
                       fontMetrics().elidedText(path.fileName(), Qt::ElideMiddle, bounds.width()));
            return;
        }
        p.setPen(QColor(c.muted));
        p.drawText(bounds, Qt::AlignVCenter | Qt::AlignRight, suffix);
        bounds.adjust(0, 0, -suffixWidth - Papo::md, 0);
        p.setPen(QColor(c.primary));
        p.drawText(bounds, Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(path.completeBaseName(), Qt::ElideMiddle, bounds.width()));
    }
};

static QLabel *label(const QString &text, const QString &name = {}) {
    auto *widget = new QLabel(text);
    widget->setTextFormat(Qt::PlainText);
    widget->setObjectName(name);
    return widget;
}

static QHBoxLayout *row(QVBoxLayout *layout, const QString &title) {
    auto *line = new QHBoxLayout;
    line->setSpacing(Papo::md);
    line->addWidget(label(title));
    line->addStretch();
    layout->addLayout(line);
    return line;
}

static void setState(QWidget *widget, const char *key, const QVariant &value) {
    if (widget->property(key) == value)
        return;
    widget->setProperty(key, value);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

static QString fileSize(qint64 bytes) {
    return QLocale().formattedDataSize(bytes, 2, QLocale::DataSizeSIFormat);
}

Editor::Editor(const Source &video) : source(video), destination(new DestinationField) {
    setWindowTitle("Shrimp — " + QFileInfo(source.path).fileName());
    const auto fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    for (auto *label : {position, summary})
        label->setFont(fixed);
    for (auto *field : {from, to, amount})
        field->setFont(fixed);
    Appearance::apply(this);
    resize(640, 710);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(controls, 1);
    auto *body = new QVBoxLayout(controls);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    makeOutput(body);
    makePreview(body);
    makeSettings(body);

    auto *footer = new QHBoxLayout;
    Appearance::divider(layout);
    footer->setContentsMargins(Papo::xl, Papo::lg, Papo::xl, 14);
    footer->setSpacing(10);
    layout->addLayout(footer);
    auto *feedback = new QVBoxLayout;
    feedback->setSpacing(Papo::sm);
    footer->addLayout(feedback, 1);
    summary->setObjectName("summary");
    summary->setWordWrap(true);
    feedback->addWidget(summary);
    status->setObjectName("status");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    feedback->addWidget(status);
    status->hide();
    feedback->addWidget(progress);
    progress->setTextVisible(false);
    for (auto button : {open, folder, cancel, save})
        footer->addWidget(button);
    open->hide();
    folder->hide();
    progress->hide();
    cancel->hide();
    save->setText("Export video");
    save->setObjectName("export");

    save->setDefault(true);
    save->setShortcut(QKeySequence::Save);
    save->setToolTip("Export a new file (Ctrl+S)");
    connect(save, &QPushButton::clicked, this, &Editor::start);
    connect(cancel, &QPushButton::clicked, &job, &Export::cancel);
    connect(open, &QPushButton::clicked, this,
            [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(saved)); });
    connect(folder, &QPushButton::clicked, this,
            [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(saved).absolutePath())); });
    connect(&job, &Export::progress, this, [this](int percent, const QString &phase) {
        status->setText(phase);
        progress->setValue(percent);
    });
    connect(&job, &Export::finished, this, &Editor::finish);
    restorePreset();
    updatePlan();
    player.setVideoSink(&preview->sink);
    player.setAudioOutput(&audio);
    player.setSource(QUrl::fromLocalFile(source.path));
    player.pause();
}

void Editor::makePreview(QVBoxLayout *layout) {
    preview->setSourceSize(source.size);
    layout->addWidget(preview, 1);
    seek->load(source.path, source.durationMs);
    layout->addWidget(seek);
    auto *transport = new QHBoxLayout;
    transport->setSpacing(10);
    transport->setContentsMargins(Papo::xl, 10, Papo::xl, 10);
    layout->addLayout(transport);
    play->setObjectName("play");
    play->setAccessibleName("Play");
    play->setToolTip("Play or pause (Space)");
    play->setFixedSize(32, 32);
    play->setIcon(Appearance::transport(false));
    play->setIconSize(QSize(17, 17));
    transport->addWidget(play);
    position->setObjectName("timer");
    position->setText(Timeline::clockText(0) + " / " + Timeline::clockText(source.durationMs));
    transport->addWidget(position);
    transport->addStretch();
    connect(play, &QPushButton::clicked, this, &Editor::togglePlay);
    seek->setFocus();
    auto *space = new QShortcut(Qt::Key_Space, controls);
    connect(space, &QShortcut::activated, this, &Editor::togglePlay);
    connect(&player, &QMediaPlayer::playingChanged, this, [this](bool playing) {
        play->setIcon(Appearance::transport(playing));
        play->setAccessibleName(playing ? "Pause" : "Play");
    });
    connect(&player, &QMediaPlayer::errorOccurred, this, [this](auto, const QString &message) {
        status->setText("Preview unavailable. " + message);
        status->show();
    });
    connect(seek, &QSlider::sliderPressed, &player, &QMediaPlayer::pause);
    connect(seek, &QSlider::valueChanged, this, [this](int ms) {
        player.setPosition(ms);
        position->setText(Timeline::clockText(ms) + " / " + Timeline::clockText(source.durationMs));
    });
    connect(&player, &QMediaPlayer::positionChanged, this, [this](qint64 ms) {
        if (player.isPlaying() && ms >= qRound(to->value() * 1000))
            player.pause();
        if (!seek->isSliderDown()) {
            const QSignalBlocker block(seek);
            seek->setValue(ms);
            position->setText(Timeline::clockText(ms) + " / " + Timeline::clockText(source.durationMs));
        }
    });

    connect(seek, &Timeline::trimRequested, this,
            [this](bool start, int ms) { (start ? from : to)->setValue(ms / 1000.); });
    for (auto *field : {from, to}) {
        const auto text = field == from ? "Start" : "End";
        auto *mark = new QPushButton(text);
        mark->setObjectName("mark");
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field->setAlignment(Qt::AlignCenter);
        mark->setToolTip("Set to the current preview position");
        transport->addWidget(mark);
        field->setAccessibleName(text);
        field->setObjectName(text);
        field->setDecimals(3);
        field->setSingleStep(.1);
        field->setRange(0, source.durationMs / 1000.);
        field->setSuffix(" s");
        field->setKeyboardTracking(false);
        transport->addWidget(field);
        if (field == to)
            to->setValue(to->maximum());
        connect(mark, &QPushButton::clicked, this,
                [this, field] { field->setValue(seek->value() / 1000.); });
        connect(field, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            player.pause();
            seek->setValue(qRound(value * 1000));
            updatePlan();
        });
    }
    auto *reset = new QPushButton("Reset");
    reset->setToolTip("Reset the trim to the full clip");
    transport->addWidget(reset);
    connect(reset, &QPushButton::clicked, this, [this] {
        to->setValue(to->maximum());
        from->setValue(0);
        seek->setValue(0);
    });

    Appearance::divider(layout);
    auto *details = new QHBoxLayout;
    details->setSpacing(Papo::md);
    details->setContentsMargins(Papo::xl, Papo::md, Papo::xl, Papo::md);
    method->setObjectName("method");
    details->addWidget(method);
    details->addWidget(label(QString("%1 × %2   ·   %3   ·   %4")
                                 .arg(source.size.width())
                                 .arg(source.size.height())
                                 .arg(source.video.toUpper(), fileSize(source.bytes)),
                             "source"));
    details->addStretch();
    anonymize->setObjectName("anonymize");
    anonymize->setLayoutDirection(Qt::RightToLeft);
    anonymize->setToolTip("Use a random filename and check for identifying metadata before saving.\n"
                          "Video, voices and data embedded in the media can still identify you.");
    details->addWidget(anonymize);
    details->addSpacing(Papo::md);
    mute->setObjectName("mute");
    mute->setText(source.audio.isEmpty() ? "No audio" : "Mute");
    mute->setToolTip("Remove audio from the preview and exported video");
    mute->setLayoutDirection(Qt::RightToLeft);
    mute->setEnabled(!source.audio.isEmpty());
    details->addWidget(mute);
    connect(mute, &QCheckBox::toggled, &audio, &QAudioOutput::setMuted);
    connect(mute, &QCheckBox::toggled, this, &Editor::updatePlan);
    layout->addLayout(details);
    Appearance::divider(layout);
    connect(preview, &Preview::changed, this, &Editor::updatePlan);
}

void Editor::togglePlay() {
    if (job.running())
        return;
    if (player.isPlaying())
        return player.pause();
    if (player.position() < from->value() * 1000 || player.position() >= to->value() * 1000)
        player.setPosition(qRound(from->value() * 1000));
    player.play();
}

void Editor::makeSettings(QVBoxLayout *layout) {
    auto *settings = new QVBoxLayout;
    settings->setContentsMargins(Papo::xl, Papo::lg, Papo::xl, Papo::lg);
    settings->setSpacing(Papo::lg);
    layout->addLayout(settings);
    auto *crop = row(settings, "Crop");
    auto *modeButtons = Appearance::segments(crop);
    auto *modes = new QButtonGroup(this);
    for (auto mode : {Preview::Mode::Free, Preview::Mode::Classic}) {
        const bool free = mode == Preview::Mode::Free;
        auto *button = new QPushButton(free ? "Free" : "Classic");
        button->setObjectName(free ? "freeCrop" : "classicCrop");
        button->setCheckable(true);
        button->setChecked(free);
        button->setToolTip(
            free ? "Draw a rectangle or drag its corners to resize freely."
                 : "Move a crop box or drag its corners to resize with fixed proportions.");
        modes->addButton(button);
        modeButtons->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, mode] { preview->setMode(mode); });
    }
    auto *ratios = Appearance::segments(crop);
    for (auto ratio : {QSize(0, 0), QSize(1, 1), QSize(16, 9), QSize(9, 16)}) {
        auto *button = new QPushButton(
            ratio.isNull() ? "Original" : QString("%1:%2").arg(ratio.width()).arg(ratio.height()));
        crops.append(button);
        button->setCheckable(true);
        ratios->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, ratio] {
            preview->preset(ratio.width(), ratio.height());
            updatePlan();
        });
    }
    auto *size = row(settings, "Size");
    auto *presets = Appearance::segments(size);
    limited->setObjectName("limit");
    limited->setAccessibleName("Limit file size");
    limited->setToolTip("Switch off and choose Auto codec to compress without a size target.");
    limited->setChecked(true);
    amount->setObjectName("megabytes");
    amount->setAccessibleName("Maximum size in megabytes");
    amount->setButtonSymbols(QAbstractSpinBox::NoButtons);
    amount->setRange(0.1, 99999);
    amount->setSuffix(" MB");
    amount->setValue(10);
    amount->setAlignment(Qt::AlignCenter);
    amount->setToolTip("Custom limit. 1 MB = 1,000,000 bytes.");
    for (int mb : {8, 10, 16, 25, 50}) {
        auto *button = new QPushButton(QString::number(mb) + " MB");
        button->setCheckable(true);
        button->setObjectName(QString("size%1").arg(mb));
        sizes.insert(mb, button);
        presets->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, mb] {
            amount->setValue(mb);
            limited->setChecked(true);
            updatePlan();
        });
    }
    size->addWidget(amount);
    size->addWidget(limited);
    connect(limited, &QCheckBox::toggled, amount, &QWidget::setEnabled);
    connect(limited, &QCheckBox::toggled, this, &Editor::updatePlan);
    connect(amount, &QDoubleSpinBox::valueChanged, this, &Editor::updatePlan);

    auto *output = row(settings, "Convert to");
    format->addItems({"MP4", "WebM", "MKV"});
    format->setToolTip("MP4 and MKV use AAC audio. WebM uses Opus.");
    codec->setToolTip(
        "Auto can switch to H.265 for tight limits. With the size limit off, Auto compresses "
        "at constant quality and prefers AV1. Press Ctrl+R to rescan encoders.");
    codec->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    codec->setMinimumWidth(134);
    resolution->addItem("Auto size", -1);
    resolution->addItem("Keep size", 0);
    for (int side : {1080, 720, 480, 360})
        resolution->addItem(QString("Up to %1p").arg(side), side);
    resolution->setToolTip("Caps the shorter side, including for vertical video.");
    fps->addItem("Auto fps", -1);
    fps->addItem("Original fps", 0);
    fps->setToolTip("Auto reduces high frame rates first under tight size limits. "
                    "Original fps keeps every frame.");
    for (int rate : {60, 30, 24, 15})
        fps->addItem(QString("Up to %1 fps").arg(rate), rate);
    connect(format, &QComboBox::currentIndexChanged, this, [this] {
        const auto previous = encoders.value(codec->currentData().toInt());
        refreshCodecs(previous.codec, previous.hardware());
        chooseDefault();
    });
    auto choice = [this, output](QString title, QComboBox *box) {
        // KDE themes can give the native combo menu a transparent viewport.
        // Use an ordinary styled list for both the popup surface and its rows.
        box->setView(new QListView);
        box->setItemDelegate(new QStyledItemDelegate(box));
        box->setObjectName(title);
        box->setAccessibleName(title);
        output->addWidget(box);
        connect(box, &QComboBox::currentIndexChanged, this, &Editor::updatePlan);
    };
    choice("Format", format);
    choice("Video codec", codec);
    choice("Resolution", resolution);
    choice("Frame rate", fps);
}

void Editor::makeOutput(QVBoxLayout *layout) {
    auto *header = new QHBoxLayout;
    header->setContentsMargins(Papo::xl, 14, Papo::xl, Papo::lg);
    header->setSpacing(10);
    layout->addLayout(header);
    header->addWidget(label("Edit video", "heading"));
    header->addWidget(destination, 1);
    auto *shuffle = new QPushButton;
    shuffle->setObjectName("randomizeName");
    shuffle->setAccessibleName("Generate random filename");
    shuffle->setToolTip("Generate a random filename without changing export settings");
    shuffle->setFixedSize(32, 32);
    shuffle->setIcon(Appearance::shuffle());
    shuffle->setIconSize(QSize(18, 18));
    header->addWidget(shuffle);
    connect(shuffle, &QPushButton::clicked, this, &Editor::randomizeName);
    preferencesButton->setObjectName("preferences");
    preferencesButton->setAccessibleName("Compression preferences");
    preferencesButton->setToolTip("Dolphin compression preferences (Ctrl+,)");
    preferencesButton->setFixedSize(32, 32);
    preferencesButton->setIcon(QIcon::fromTheme("settings-configure"));
    if (preferencesButton->icon().isNull())
        preferencesButton->setText(QStringLiteral("⚙"));
    preferencesButton->setShortcut(QKeySequence("Ctrl+,"));
    header->addWidget(preferencesButton);
    connect(preferencesButton, &QPushButton::clicked, this, [this] { showPreferences(this, encoders); });
    auto *pick = destination->addAction(Appearance::folder(), QLineEdit::TrailingPosition);
    pick->setText("Save to…");
    const bool folderOnly = qEnvironmentVariableIsSet("FLATPAK_ID");
    pick->setToolTip(folderOnly ? "Choose the output folder" : "Choose the output file");
    connect(pick, &QAction::triggered, this, &Editor::browse);
    connect(anonymize, &QCheckBox::toggled, this, [this, pick, folderOnly](bool enabled) {
        destination->setReadOnly(enabled);
        pick->setToolTip(enabled || folderOnly ? "Choose the output folder" : "Choose the output file");
        if (enabled) {
            previousName = QFileInfo(destination->text()).completeBaseName();
            randomizeName();
        } else {
            const auto dir = QFileInfo(destination->text()).dir();
            const auto suffix = "." + extension(Format(format->currentIndex()));
            destination->setText(previousName.isEmpty() ? QString()
                                                        : dir.filePath(previousName + suffix));
            chooseDefault();
        }
    });
    connect(destination, &QLineEdit::textChanged, this, &Editor::updatePlan);
}

void Editor::randomizeName() {
    const QFileInfo current(destination->text());
    const auto dir = current.isAbsolute() ? current.dir() : source.outputDirectory();
    destination->setText(randomDestination(dir, Format(format->currentIndex())));
}

void Editor::chooseDefault() {
    const auto suffix = "." + extension(Format(format->currentIndex()));
    if (!destination->text().isEmpty() && destination->text() != suggested) {
        const QFileInfo custom(destination->text());
        destination->setText(custom.dir().filePath(custom.completeBaseName() + suffix));
        return;
    }
    if (outputBase.isEmpty()) {
        const QFileInfo input(source.path);
        outputBase = source.outputDirectory().filePath(input.completeBaseName() + "-edited");
    }
    suggested = outputBase + suffix;
    for (int i = 2; QFileInfo::exists(suggested); ++i)
        suggested = outputBase + "-" + QString::number(i) + suffix;
    destination->setText(suggested);
}

void Editor::browse() {
    // Export stages temporary files beside the result. Ask the portal for a directory
    // instead of a single save-file grant, which cannot accommodate those files.
    if (anonymize->isChecked() || qEnvironmentVariableIsSet("FLATPAK_ID")) {
        const QFileInfo current(destination->text());
        const auto folder = QFileDialog::getExistingDirectory(this, "Save to folder", current.path());
        if (!folder.isEmpty())
            destination->setText(QDir(folder).filePath(current.fileName()));
        return;
    }
    const auto suffix = "." + extension(plan.edit.format);
    auto path = QFileDialog::getSaveFileName(this, "Save a new video", destination->text(),
                                             "Video (*" + suffix + ")", nullptr,
                                             QFileDialog::DontConfirmOverwrite);
    if (!path.isEmpty())
        destination->setText(path.endsWith(suffix, Qt::CaseInsensitive) ? path : path + suffix);
}

void Editor::updatePlan() {
    Edit edit;
    edit.crop = preview->crop();
    edit.startMs = qRound(from->value() * 1000);
    edit.endMs = qRound(to->value() * 1000);
    edit.limit = limited->isChecked() ? qRound64(amount->value() * 1000000) : 0;
    edit.format = Format(format->currentIndex());
    const bool ready = !checking && codec->currentIndex() >= 0;
    const auto index = codec->currentData().toInt();
    if (ready && index >= 0)
        edit.encoder = encoders.at(index);
    edit.shortSide = resolution->currentData().toInt();
    edit.fps = fps->currentData().toInt();
    edit.mute = mute->isChecked();
    edit.anonymize = anonymize->isChecked();
    plan = ready && index < 0 ? autoCodecPlan(source, edit, encoders, !edit.limit)
                              : planExport(source, edit);
    if (checking)
        plan.error = "Checking available encoders…";
    else if (codec->currentIndex() < 0)
        plan.error = "No working video encoder for this format. Check your FFmpeg installation.";
    seek->setTrim(edit.startMs, edit.endMs);
    const QSize size = edit.crop.size();
    const bool full = size == source.size;
    crops[0]->setChecked(full);
    crops[1]->setChecked(!full && size.width() == size.height());
    crops[2]->setChecked(!full && qAbs(size.width() * 9 - size.height() * 16) < 16);
    crops[3]->setChecked(!full && qAbs(size.height() * 9 - size.width() * 16) < 16);
    for (const auto &[mb, button] : sizes.asKeyValueRange())
        button->setChecked(edit.limit == mb * 1000000);
    method->setText(checking                ? "Checking…"
                    : !plan.error.isEmpty() ? "Check settings"
                    : plan.remux            ? "Stream copy"
                                            : "Re-encode");
    setState(method, "mode", !plan.error.isEmpty() ? "idle" : plan.remux ? "copy" : "encode");
    const auto target = edit.limit ? QString("≤ %1 MB").arg(QLocale().toString(amount->value(), 'g', 7))
                        : plan.edit.qualityCompression ? "Auto quality"
                                                       : "Constant quality";
    summary->setText(plan.error.isEmpty()
                         ? QString("%1  ·  %2 × %3  ·  %4  ·  %5")
                               .arg(extension(edit.format).toUpper())
                               .arg((plan.sample && edit.shortSide < 0 ? "≈" : QString()) +
                                    QString::number(plan.output.width()))
                               .arg(plan.output.height())
                               .arg(Timeline::clockText(plan.durationMs()), target)
                     : checking ? "Preparing export"
                                : "Adjust export settings");
    QString error = plan.error;
    if (error.isEmpty() &&
        (!QDir::isAbsolutePath(destination->text()) ||
         !destination->text().endsWith("." + extension(edit.format), Qt::CaseInsensitive)))
        error = "Choose an absolute path with the selected format’s extension.";
    if (error.isEmpty() && QFileInfo::exists(destination->text()))
        error = "This file already exists. Choose a different name.";
    save->setEnabled(error.isEmpty());
    status->setToolTip({});
    setState(status, "error", !checking && !error.isEmpty());
    status->setText(checking ? QString() : error);
    status->setVisible(!status->text().isEmpty());
    open->hide();
    folder->hide();
}

void Editor::start() {
    player.pause();
    folder->hide();
    open->hide();
    status->setToolTip({});
    setState(status, "error", false);
    status->show();
    controls->setEnabled(false);
    progress->show();
    cancel->show();
    save->hide();
    trackExport(job, plan, destination->text());
    job.start(plan, destination->text());
}

void Editor::finish(const QString &path, const QString &error) {
    controls->setEnabled(true);
    progress->hide();
    cancel->hide();
    save->show();
    if (path.isEmpty()) {
        setState(status, "error", !error.isEmpty());
        status->setToolTip(error);
        status->setText(error.isEmpty() ? "Export cancelled." : error.left(180));
        return;
    }
    savePreset();
    saved = path;
    if (anonymize->isChecked()) {
        randomizeName();
    } else if (path != suggested) {
        const QFileInfo result(path);
        outputBase = result.dir().filePath(result.completeBaseName());
        suggested = path;
    }
    chooseDefault();
    status->show();
    status->setText("Saved " + QFileInfo(path).fileName() + " · " + fileSize(QFileInfo(path).size()));
    open->show();
    folder->show();
}
