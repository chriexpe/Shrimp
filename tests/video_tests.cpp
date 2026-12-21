// SPDX-License-Identifier: GPL-3.0-or-later

#include "appearance.h"
#include "editor.h"
#include "encoder_cache.h"
#include "quick.h"
#include <QAbstractItemView>
#include <QCryptographicHash>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStyleOptionComboBox>
#include <QTest>
#include <QTimer>

static Source probe(const QString &path) {
    QProcess process;
    process.start("ffprobe", probeArguments(path));
    if (!process.waitForFinished() || process.exitCode())
        return {};
    return parseProbe(path, process.readAllStandardOutput());
}

static QByteArray digest(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return hash.result();
}

static void dragCrop(Preview *view, QPoint start, QPoint end) {
    QTest::mousePress(view, Qt::LeftButton, {}, start);
    QTest::mouseMove(view, end);
    QTest::mouseRelease(view, Qt::LeftButton, {}, end);
}

class VideoTests : public QObject {
    Q_OBJECT
    QTemporaryDir dir;
    Source source;
    QByteArray original;
    Edit edit;

private slots:
    void initTestCase() {
        QVERIFY(dir.isValid());
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        auto input = dir.filePath("It's a clip $[1].mp4");
        QProcess generate;
        generate.start("ffmpeg", {"-v",   "error",
                                  "-f",   "lavfi",
                                  "-i",   "testsrc2=size=640x360:rate=30",
                                  "-f",   "lavfi",
                                  "-i",   "sine",
                                  "-t",   "5",
                                  "-vf",  "drawbox=x=540:y=0:w=100:h=360:color=cyan:t=fill",
                                  "-c:v", "libx264",
                                  "-crf", "15",
                                  "-c:a", "aac",
                                  input});
        QVERIFY(generate.waitForFinished());
        QCOMPARE(generate.exitCode(), 0);
        original = digest(input);
        QVERIFY(!original.isEmpty());
        source = probe(input);
        QCOMPARE(source.durationMs, 5000);
        QCOMPARE(source.size, QSize(640, 360));
        QCOMPARE(source.audio, "aac");
    }

    void init() {
        QSettings(QSettings::IniFormat, QSettings::UserScope, "shrimp", "presets").clear();
        edit = {};
        edit.crop = QRect(QPoint(), source.size);
        edit.endMs = source.durationMs;
    }

    void budget() {
        Source longClip = source;
        longClip.durationMs = edit.endMs = 60000;
        longClip.size = QSize(1080, 1920);
        edit.crop = QRect(QPoint(), longClip.size);
        longClip.bytes = 50000000;
        edit.limit = 8000000;
        auto plan = planExport(longClip, edit);
        QCOMPARE(plan.videoBps, 917333);
        QCOMPARE(plan.output, QSize(480, 854));
        QVERIFY(plan.fitAgain(9500000));
        QVERIFY(plan.videoBps < 750000);
        edit.limit = 100000;
        QVERIFY(!planExport(longClip, edit).error.isEmpty());
        edit.startMs = 59999;
        QVERIFY(!planExport(longClip, edit).error.isEmpty());
    }

    void exports_data() {
        QTest::addColumn<Format>("format");
        QTest::addColumn<bool>("sound");
        QTest::addColumn<int>("limit");
        QTest::newRow("MP4 two pass") << Format::Mp4 << true << 160000;
        QTest::newRow("VP9 two pass") << Format::WebM << false << 120000;
        QTest::newRow("MKV quality") << Format::Mkv << true << 0;
    }

    void exports() {
        QFETCH(Format, format);
        QFETCH(bool, sound);
        QFETCH(int, limit);
        edit.format = format;
        edit.limit = limit;
        edit.startMs = 1000;
        edit.endMs = 4000;
        edit.mute = !sound;
        edit.fps = 24;
        edit.shortSide = 0;
        edit.crop = QRect(33, 17, 480, 320);
        auto plan = planExport(source, edit);
        QVERIFY(plan.error.isEmpty() && !plan.remux);
        Export job;
        QSignalSpy done(&job, &Export::finished);
        QSignalSpy progress(&job, &Export::progress);
        const auto path = dir.filePath("my result." + extension(format));
        job.start(plan, path);
        QVERIFY(done.wait(30000));
        QVERIFY2(done[0][1].toString().isEmpty(), qPrintable(done[0][1].toString()));
        QCOMPARE(done[0][0].toString(), path);
        QVERIFY(progress.count() >= 2);
        if (limit)
            QCOMPARE(progress[0][1].toString(), "Analyzing");
        auto result = probe(path);
        QVERIFY(result.bytes > 0 && (!limit || result.bytes <= limit));
        QCOMPARE(result.size, QSize(480, 320));
        QCOMPARE(result.video, format == Format::WebM ? "vp9" : "h264");
        const auto reversePath = dir.filePath("reverse-" + extension(format) + ".mp4");
        Edit back;
        back.crop = QRect(QPoint(), result.size);
        back.endMs = result.durationMs;
        done.clear();
        job.start(planExport(result, back), reversePath);
        QVERIFY(done.wait(10000));
        QCOMPARE(probe(reversePath).video, "h264");
        QCOMPARE(!result.audio.isEmpty(), sound);
        QCOMPARE(result.fps, 24.);
        QVERIFY(qAbs(result.durationMs - 3000) < 100);
        QCOMPARE(digest(source.path), original);
    }

    void encoderCache() {
        const Encoder cpu{"h264", "libx264", {}, {}};
        const Encoder gpu{"av1", "av1_vaapi", "/dev/dri/renderD128", {}};
        const QList<Encoder> candidates{cpu, gpu};
        const auto key = EncoderCache::signature(candidates);
        QVERIFY(key != EncoderCache::signature({cpu}));
        auto working = gpu;
        working.formats = {Format::Mp4, Format::WebM};
        EncoderCache::write(key, {working});
        const auto cached = EncoderCache::read(key, candidates);
        QCOMPARE(cached.size(), 1);
        QCOMPARE(cached[0].name, working.name);
        QCOMPARE(cached[0].device, working.device);
        QCOMPARE(cached[0].formats, working.formats);
        QVERIFY(EncoderCache::read("stale", candidates).isEmpty());
        QVERIFY(EncoderCache::read(key, {cpu}).isEmpty());

        QFile file(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/encoders.json");
        QVERIFY(file.fileName().startsWith(dir.path() + "/"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto data = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        data["created"] = QDateTime::currentSecsSinceEpoch() - 8 * 86400;
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(data).toJson());
        file.close();
        QVERIFY(EncoderCache::read(key, candidates).isEmpty());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{bad cache");
        file.close();
        QVERIFY(EncoderCache::read(key, candidates).isEmpty());
    }

    void availableCodecs_data() {
        QTest::addColumn<int>("index");
        const auto list = availableEncoders();
        QVERIFY(!list.isEmpty());
        for (int i = 0; i < list.size(); ++i)
            QTest::newRow(qPrintable(list[i].name)) << i;
    }

    void availableCodecs() {
        QFETCH(int, index);
        edit.encoder = availableEncoders().at(index);
        edit.format = edit.encoder.formats.first();
        edit.startMs = 1000;
        edit.endMs = 4000;
        edit.shortSide = 0;
        edit.limit = 220000;
        edit.crop = QRect(32, 16, 512, 320);
        const auto plan = planExport(source, edit);
        QVERIFY(plan.error.isEmpty());
        QVERIFY(!plan.remux);
        Export job;
        QSignalSpy done(&job, &Export::finished);
        const auto path = dir.filePath(edit.encoder.name + "." + extension(edit.format));
        job.start(plan, path);
        QVERIFY(done.wait(15000));
        QVERIFY2(done[0][1].toString().isEmpty(), qPrintable(done[0][1].toString()));
        const auto result = probe(path);
        QCOMPARE(result.video, edit.encoder.codec);
        QCOMPARE(result.size, edit.crop.size());
        QCOMPARE(result.audio, edit.format == Format::WebM ? "opus" : "aac");
        QVERIFY(result.bytes > 0 && result.bytes <= edit.limit);
        QVERIFY(qAbs(result.durationMs - 3000) < 120);
    }

    void codecControlsCopyAndMux() {
        edit.encoder = {"hevc", "libx265", {}, {Format::Mp4, Format::Mkv}};
        const auto plan = planExport(source, edit);
        QVERIFY(!plan.remux);
        auto matching = source;
        matching.video = "hevc";
        QVERIFY(planExport(matching, edit).remux);
        edit.format = Format::WebM;
        QVERIFY(!planExport(matching, edit).error.isEmpty());
        edit.format = Format::Mp4;
        edit.encoder = {"vvc", "libvvenc", {}, {Format::Mp4}};
        const auto args = encodeArguments(planExport(source, edit), Pass::Quality, "sample.mp4");
        QVERIFY(args.contains("libvvenc"));
        QVERIFY(args.contains("yuv420p10le"));
        QVERIFY(!args.contains("-pass"));
    }

    void editorTokens() {
        Editor window(source);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton *>("export")->isEnabled(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<Timeline *>()->thumbnailsReady(), 10000);
        const auto &c = Appearance::colors();
        const auto image = window.grab().toImage();
        QCOMPARE(image.pixelColor(4, 4), QColor(c.pill));
        QCOMPARE(window.findChild<QLabel *>("heading")->font().pixelSize(), Papo::title);
        QCOMPARE(window.findChild<QLabel *>("heading")->font().family(), QApplication::font().family());
        const auto fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
        QCOMPARE(window.findChild<QLabel *>("timer")->font().family(), fixed);
        QCOMPARE(window.findChild<QLabel *>("summary")->font().family(), fixed);
        for (auto *field : window.findChildren<QDoubleSpinBox *>()) {
            QCOMPARE(field->font().family(), fixed);
            QCOMPARE(field->findChild<QLineEdit *>()->font().family(), fixed);
        }
        QCOMPARE(window.findChild<QLabel *>("summary")->font().pixelSize(), Papo::caption);
        QCOMPARE(window.findChild<QPushButton *>("export")->height(), 30);
        auto *field = window.findChild<QLineEdit *>("destination");
        QCOMPARE(field->height(), 32);
        const auto path = field->text();
        field->setFocus();
        field->selectAll();
        QCOMPARE(field->selectedText(), path);
        field->clearFocus();
        QCOMPARE(field->text(), path);
        auto *format = window.findChild<QComboBox *>("Format");
        auto *box = window.findChild<QComboBox *>("Video codec");
        for (int container = 0; container < format->count(); ++container) {
            format->setCurrentIndex(container);
            QStyleOptionComboBox option;
            option.initFrom(box);
            const auto fieldRect = box->style()->subControlRect(QStyle::CC_ComboBox, &option,
                                                                QStyle::SC_ComboBoxEditField, box);
            for (int index = 0; index < box->count(); ++index) {
                const auto text = box->itemText(index);
                QVERIFY2(fieldRect.width() >= box->fontMetrics().horizontalAdvance(text),
                         qPrintable(text));
            }
        }
    }

    void opaqueDropdowns() {
        Editor window(source);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton *>("export")->isEnabled(), 15000);
        const auto boxes = window.findChildren<QComboBox *>();
        QCOMPARE(boxes.size(), 4);
        for (auto *box : boxes) {
            box->showPopup();
            auto *view = box->view();
            QTRY_VERIFY(view->isVisible());
            QCOMPARE(view->viewport()->palette().window().color().alpha(), 255);
            QTest::keyClick(view, Qt::Key_Down);
            QTRY_COMPARE(view->currentIndex().row(), 1);
            const auto image = view->viewport()->grab().toImage();
            const auto scale = image.devicePixelRatio();
            const auto rowColor = [&](int row) {
                const auto item = view->visualRect(box->model()->index(row, 0));
                return image.pixelColor(QPoint(item.right() - 8, item.center().y()) * scale);
            };
            QCOMPARE(rowColor(0).alpha(), 255);
            QCOMPARE(rowColor(1).alpha(), 255);
            QVERIFY(rowColor(0) != rowColor(1));
            if (qEnvironmentVariableIsSet("SHRIMP_POPUPS"))
                view->window()->grab().save(qEnvironmentVariable("SHRIMP_POPUPS") + box->objectName() +
                                            ".png");
            QTest::keyClick(view, Qt::Key_Escape);
            QTRY_VERIFY(!view->isVisible());
        }
    }

    void quickActions() {
        QList<Encoder> encoders{
            {"h264", "libx264", {}, {Format::Mp4, Format::Mkv}},
            {"h264", "h264_vaapi", "/dev/dri/renderD128", {Format::Mp4, Format::Mkv}},
            {"hevc", "libx265", {}, {Format::Mp4, Format::Mkv}},
            {"hevc", "hevc_vaapi", "/dev/dri/renderD128", {Format::Mp4, Format::Mkv}},
            {"av1", "libsvtav1", {}, {Format::Mp4, Format::WebM, Format::Mkv}},
            {"av1", "av1_vaapi", "/dev/dri/renderD128", {Format::Mp4, Format::WebM, Format::Mkv}},
            {"vp9", "libvpx-vp9", {}, {Format::WebM, Format::Mkv}}};
        Preset preset;
        preset.codec = "h264";
        preset.gpu = true;
        for (auto size : {8, 16, 25}) {
            preset.megabytes = size;
            auto plan = quickPlan(source, encoders, preset);
            QVERIFY(plan.error.isEmpty());
            QCOMPARE(plan.edit.limit, size * 1000000);
            QCOMPARE(plan.edit.encoder.name, "h264_vaapi");
            QVERIFY(!plan.edit.mute);
            QCOMPARE(plan.edit.crop.size(), source.size);
            QCOMPARE(plan.durationMs(), source.durationMs);
            const auto path = quickDestination(plan);
            QVERIFY(path.endsWith(QString("-%1MB.mp4").arg(size)));
            QFile placeholder(path);
            QVERIFY(placeholder.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            QVERIFY(quickDestination(plan).endsWith(QString("-%1MB-2.mp4").arg(size)));
        }
        preset.mute = true;
        preset.fps = 15;
        QTimer::singleShot(50, this, [&] {
            auto *dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            QTimer::singleShot(2000, dialog, &QWidget::close);
            auto button = [dialog](const QString &name) -> QPushButton * {
                for (auto *b : dialog->findChildren<QPushButton *>())
                    if (b->text() == name)
                        return b;
                return nullptr;
            };
            if (qEnvironmentVariableIsSet("SHRIMP_PICKER"))
                dialog->grab().save(qEnvironmentVariable("SHRIMP_PICKER"));
            QVERIFY(button("H.265 · GPU") && button("H.265 · GPU")->isVisible());
            QVERIFY(button("VP9 · CPU") && !button("VP9 · CPU")->isVisible());
            QVERIFY(button("WebM"));
            button("WebM")->click();
            QVERIFY(!button("H.265 · GPU")->isVisible());
            QVERIFY(button("VP9 · CPU")->isVisible());
            button("VP9 · CPU")->click();
        });
        QVERIFY(chooseConversion(source, encoders, preset));
        auto converted = quickPlan(source, encoders, preset);
        QCOMPARE(converted.edit.format, Format::WebM);
        QCOMPARE(converted.edit.encoder.name, "libvpx-vp9");
        QCOMPARE(converted.edit.limit, 0);
        QVERIFY(!converted.edit.fps && !converted.edit.mute);
        QVERIFY(quickDestination(converted).endsWith("-vp9.webm"));
        encoders.removeLast();
        QVERIFY(!quickPlan(source, encoders, preset).error.isEmpty());
    }

    void reuseSuccessfulPreset() {
        Editor window(source);
        window.show();
        auto *save = window.findChild<QPushButton *>("export");
        QTRY_VERIFY_WITH_TIMEOUT(save->isEnabled(), 15000);
        auto *format = window.findChild<QComboBox *>("Format");
        auto *codec = window.findChild<QComboBox *>("Video codec");
        format->setCurrentIndex(int(Format::Mkv));
        const auto chosen = codec->findText("H.265 · GPU");
        if (chosen >= 0)
            codec->setCurrentIndex(chosen);
        else
            codec->setCurrentIndex(codec->count() - 1);
        const auto selected = codec->currentText();
        window.findChild<QDoubleSpinBox *>("megabytes")->setValue(12.34);
        auto *resolution = window.findChild<QComboBox *>("Resolution");
        resolution->setCurrentIndex(resolution->findData(480));
        auto *fps = window.findChild<QComboBox *>("Frame rate");
        fps->setCurrentIndex(fps->findData(24));
        window.findChild<QCheckBox *>("mute")->setChecked(true);
        window.findChild<QCheckBox *>("limit")->setChecked(false);
        window.findChild<QDoubleSpinBox *>("Start")->setValue(2.0);
        window.findChild<Preview *>()->preset(1, 1);
        const auto path = dir.filePath("preset.mkv");
        window.findChild<QLineEdit *>("destination")->setText(path);
        QTest::mouseClick(save, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path), 15000);
        QVERIFY(probe(path).audio.isEmpty());
        window.findChild<QDoubleSpinBox *>("megabytes")->setValue(99);
        const auto quick = quickPlan(source, availableEncoders(), readPreset());
        QVERIFY(quick.error.isEmpty());
        QCOMPARE(quick.edit.encoder.label(), selected);
        QCOMPARE(quick.edit.format, Format::Mkv);
        QCOMPARE(quick.edit.shortSide, 480);
        QCOMPARE(quick.edit.fps, 24);
        QCOMPARE(quick.edit.limit, 0);
        QVERIFY(quick.edit.mute);
        QCOMPARE(quick.durationMs(), source.durationMs);
        QCOMPARE(quick.edit.crop.size(), source.size);
        Editor next(source);
        next.show();
        QTRY_VERIFY(next.findChild<QPushButton *>("export")->isEnabled());
        QCOMPARE(next.findChild<QComboBox *>("Format")->currentIndex(), int(Format::Mkv));
        QCOMPARE(next.findChild<QComboBox *>("Video codec")->currentText(), selected);
        QCOMPARE(next.findChild<QComboBox *>("Resolution")->currentData().toInt(), 480);
        QCOMPARE(next.findChild<QComboBox *>("Frame rate")->currentData().toInt(), 24);
        QVERIFY(next.findChild<QCheckBox *>("mute")->isChecked());
        QVERIFY(!next.findChild<QCheckBox *>("limit")->isChecked());
        QCOMPARE(next.findChild<QDoubleSpinBox *>("megabytes")->value(), 12.34);
        QCOMPARE(next.findChild<QDoubleSpinBox *>("Start")->value(), 0.);
        QCOMPARE(next.findChild<Preview *>()->crop().size(), source.size);
        QVERIFY(next.findChild<QLineEdit *>("destination")->text() != path);
    }

    void cancelAndProtectDestination() {
        Export job;
        QSignalSpy done(&job, &Export::finished);
        auto plan = planExport(source, edit);
        QVERIFY(plan.remux);
        job.start(plan, source.path);
        QCOMPARE(done.count(), 1);
        QVERIFY(!done.takeFirst()[1].toString().isEmpty());
        auto path = dir.filePath("cancelled.mp4");
        job.start(plan, path);
        job.cancel();
        QTRY_COMPARE(done.count(), 1);
        QVERIFY(!QFileInfo::exists(path));
        done.clear();
        job.start(plan, path);
        QFile competing(path);
        QVERIFY(competing.open(QIODevice::WriteOnly));
        competing.write("keep");
        competing.close();
        QVERIFY(done.wait());
        QVERIFY(!done.takeFirst()[1].toString().isEmpty());
        QCOMPARE(QFileInfo(path).size(), 4);
        QVERIFY(QDir(dir.path()).entryList({".shrimp-*"}, QDir::Dirs | QDir::Hidden).isEmpty());
        QCOMPARE(digest(source.path), original);
    }

    void phoneRotation() {
        const auto path = dir.filePath("phone.mp4");
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-display_rotation", "90", "-i",
                                              source.path, "-c", "copy", path}),
                 0);
        const auto phone = probe(path);
        QCOMPARE(phone.size, QSize(360, 640));
        Editor window(phone);
        window.show();
        auto *view = window.findChild<Preview *>();
        QTRY_VERIFY_WITH_TIMEOUT(view->hasFrame(), 5000);
        auto capture = view->grab().toImage();
        // The cyan band on the right rotates to the top, red to the bottom.
        const auto top = capture.pixelColor(capture.width() / 2, capture.height() / 12);
        const auto bottom = capture.pixelColor(capture.width() / 2, capture.height() * 11 / 12);
        QVERIFY2(top.blue() > 150 && bottom.blue() < 100,
                 qPrintable(top.name() + " / " + bottom.name()));

        edit.crop = QRect(0, 0, 360, 240);
        edit.limit = 250000;
        Export job;
        QSignalSpy done(&job, &Export::finished);
        const auto output = dir.filePath("portrait crop.mp4");
        job.start(planExport(phone, edit), output);
        QVERIFY(done.wait(15000));
        QVERIFY2(done[0][1].toString().isEmpty(), qPrintable(done[0][1].toString()));
        QCOMPARE(probe(output).size, edit.crop.size());
    }

    void exportFromEditor() {
        Editor window(source);
        window.show();
        auto *destination = window.findChild<QLineEdit *>("destination");
        QVERIFY(destination);
        auto *button = window.findChild<QPushButton *>("export");
        QTRY_VERIFY_WITH_TIMEOUT(button && button->isEnabled(), 15000);
        const auto output = destination->text();
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(output), 10000);
        const auto copy = probe(output);
        QCOMPARE(copy.size, source.size);
        QCOMPARE(copy.durationMs, source.durationMs);
        QVERIFY(destination->text() != output);
        auto *limit = window.findChild<QDoubleSpinBox *>("megabytes");
        QVERIFY(limit);
        limit->setValue(0.25);
        const auto compressedPath = destination->text();
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(compressedPath), 15000);
        const auto compressed = probe(compressedPath);
        QVERIFY(compressed.bytes > 0 && compressed.bytes <= 250000);
        QVERIFY(compressed.size.width() <= source.size.width());
        QVERIFY(qAbs(compressed.durationMs - source.durationMs) < 100);
        QCOMPARE(compressed.audio, "aac");
        QCOMPARE(digest(source.path), original);
    }

    void sizeAndConversion() {
        Editor window(source);
        window.show();
        auto *mb = window.findChild<QDoubleSpinBox *>("megabytes");
        auto *format = window.findChild<QComboBox *>("Format");
        auto *resolution = window.findChild<QComboBox *>("Resolution");
        auto *destination = window.findChild<QLineEdit *>("destination");
        auto *preset = window.findChild<QPushButton *>("size16");
        auto *limit = window.findChild<QCheckBox *>("limit");
        QVERIFY(mb && format && resolution && destination && preset && limit);
        format->setCurrentIndex(int(Format::WebM));
        QVERIFY(destination->text().endsWith(".webm"));
        limit->setChecked(false);
        QTest::mouseClick(preset, Qt::LeftButton);
        QVERIFY(limit->isChecked() && preset->isChecked());
        QCOMPARE(mb->value(), 16.);
        QCOMPARE(resolution->currentData().toInt(), -1);
        QCOMPARE(format->currentIndex(), int(Format::WebM));
        format->setCurrentIndex(int(Format::Mkv));
        QVERIFY(destination->text().endsWith(".mkv"));
        mb->setValue(10);
        QVERIFY(!preset->isChecked());
    }

    void freeCorners_data() {
        QTest::addColumn<QPoint>("grip");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("top left") << QPoint(116, 83) << QRect(130, 90, 270, 170);
        QTest::newRow("top right") << QPoint(395, 85) << QRect(100, 90, 330, 170);
        QTest::newRow("bottom left") << QPoint(105, 255) << QRect(130, 80, 270, 190);
        QTest::newRow("bottom right") << QPoint(395, 255) << QRect(100, 80, 330, 190);
    }

    void freeCorners() {
        QFETCH(QPoint, grip);
        QFETCH(QRect, expected);
        Preview view;
        view.resize(source.size);
        view.setSourceSize(source.size);
        view.show();
        dragCrop(&view, {100, 80}, {400, 260});
        QCOMPARE(view.crop(), QRect(100, 80, 300, 180));
        dragCrop(&view, grip, grip + QPoint(30, 10));
        QCOMPARE(view.crop(), expected);
    }

    void cropStaysWithinVideo() {
        Preview view;
        view.resize(800, 360);
        view.setSourceSize(source.size);
        view.show();
        // There are 80 logical pixels of letterboxing on the left and right.
        dragCrop(&view, {180, 80}, {480, 260});
        QCOMPARE(view.crop(), QRect(100, 80, 300, 180));
        dragCrop(&view, {185, 85}, {10, 10});
        QCOMPARE(view.crop(), QRect(0, 5, 400, 255));
        dragCrop(&view, {200, 120}, {760, 350});
        QCOMPARE(view.crop(), QRect(240, 105, 400, 255));
        dragCrop(&view, {325, 110}, {750, 350});
        QCOMPARE(view.crop(), QRect(638, 345, 2, 15));
    }

    void classicAndFree() {
        Editor window(source);
        window.show();
        auto *view = window.findChild<Preview *>();
        auto *classic = window.findChild<QPushButton *>("classicCrop");
        auto *free = window.findChild<QPushButton *>("freeCrop");
        QVERIFY(view && classic && free);
        QVERIFY(free->isChecked());
        QTest::mouseClick(classic, Qt::LeftButton);
        QVERIFY(!free->isChecked() && classic->isChecked());
        const auto first = view->crop();
        QCOMPARE(first, QRect(64, 36, 512, 288));
        const auto center = view->rect().center();
        dragCrop(view, center, center + QPoint(300, 100));
        QCOMPARE(view->crop(), QRect(128, 72, 512, 288));
        view->preset(1, 1);
        const auto topLeft = center - QPoint(view->height() / 2, view->height() / 2) + QPoint(6, 6);
        dragCrop(view, topLeft, topLeft + QPoint(80, 12));
        const auto square = view->crop();
        QCOMPARE(square.width(), square.height());
        QVERIFY(square.width() < 360);
        QCOMPARE(square.bottomRight(), QPoint(499, 359));
        QTest::mouseClick(free, Qt::LeftButton);
        QCOMPARE(view->crop(), square);
        const auto bottomRight = center + QPoint(view->height() / 2, view->height() / 2) - QPoint(5, 5);
        dragCrop(view, bottomRight, bottomRight - QPoint(40, 12));
        const auto resized = view->crop();
        QCOMPARE(resized.topLeft(), square.topLeft());
        QVERIFY(resized.width() < resized.height());
        QTest::mouseClick(classic, Qt::LeftButton);
        QCOMPARE(view->crop(), resized);
        const auto output = window.findChild<QLineEdit *>("destination")->text();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton *>("export")->isEnabled(), 15000);
        QTest::mouseClick(window.findChild<QPushButton *>("export"), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(output), 10000);
        QCOMPARE(probe(output).size, QSize(resized.width() & ~1, resized.height() & ~1));
    }

    void trimOnTimeline() {
        Editor window(source);
        window.show();
        auto *strip = window.findChild<Timeline *>();
        auto *start = window.findChild<QDoubleSpinBox *>("Start");
        auto *end = window.findChild<QDoubleSpinBox *>("End");
        QVERIFY(strip && start && end);
        QSignalSpy thumbnails(strip, &Timeline::firstThumbnail);
        QTRY_VERIFY_WITH_TIMEOUT(strip->thumbnailsReady(), 10000);
        QCOMPARE(thumbnails.size(), 1);
        auto drag = [strip](int x, int to) {
            QTest::mousePress(strip, Qt::LeftButton, {}, QPoint(x, 60));
            QTest::mouseMove(strip, QPoint(to, 60));
            QTest::mouseRelease(strip, Qt::LeftButton, {}, QPoint(to, 60));
        };
        drag(Papo::stageInset, strip->width() / 4);
        drag(strip->width() - Papo::stageInset, strip->width() * 3 / 4);
        QVERIFY(start->value() > 0.9 && start->value() < 1.3);
        QVERIFY(end->value() > 3.7 && end->value() < 4.1);
        QTest::mouseClick(strip, Qt::LeftButton, {}, QPoint(strip->width() / 2, 60));
        QVERIFY(qAbs(strip->value() - 2500) < 10);
        const auto path = window.findChild<QLineEdit *>("destination")->text();
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton *>("export")->isEnabled(), 15000);
        QTest::mouseClick(window.findChild<QPushButton *>("export"), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path), 10000);
        const auto result = probe(path);
        QVERIFY(qAbs(result.durationMs - (end->value() - start->value()) * 1000) < 100);
    }

    void previewAndCrop() {
        Editor window(source);
        window.show();
        auto *preview = window.findChild<Preview *>();
        QVERIFY(preview);
        QTRY_VERIFY_WITH_TIMEOUT(preview->hasFrame(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<Timeline *>()->thumbnailsReady(), 10000);
        if (qEnvironmentVariableIsSet("SHRIMP_SCREENSHOT"))
            window.grab().save(qEnvironmentVariable("SHRIMP_SCREENSHOT"));
        QTest::mousePress(preview, Qt::LeftButton, {}, preview->rect().center() - QPoint(60, 50));
        QTest::mouseMove(preview, preview->rect().center() + QPoint(60, 50));
        QTest::mouseRelease(preview, Qt::LeftButton);
        QVERIFY(preview->crop().width() < source.size.width());
        QTest::mouseClick(preview, Qt::RightButton);
        QCOMPARE(preview->crop().size(), source.size);
        preview->preset(1, 1);
        QCOMPARE(preview->crop(), QRect(140, 0, 360, 360));
    }
};

QTEST_MAIN(VideoTests)
#include "video_tests.moc"
