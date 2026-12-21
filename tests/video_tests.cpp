// SPDX-License-Identifier: GPL-3.0-or-later

#include "appearance.h"
#include "auto_plan.h"
#include "editor.h"
#include "encoder_cache.h"
#include "preferences.h"
#include "privacy.h"
#include "quick.h"
#include <QAbstractItemView>
#include <QCryptographicHash>
#include <QFontDatabase>
#include <QJsonArray>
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
        QSettings(QSettings::IniFormat, QSettings::UserScope, "shrimp", "preferences").clear();
        edit = {};
        edit.crop = QRect(QPoint(), source.size);
        edit.endMs = source.durationMs;
    }

    void forwardedVideoDestination() {
        const auto previous = qgetenv("FLATPAK_ID");
        qputenv("FLATPAK_ID", "io.github.chriexpe.Shrimp");
        auto forwarded = source;
        forwarded.path = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) +
                         "/doc/abc123/camera.mp4";
        const auto originalDir = source.outputDirectory();
        const auto editedDir = forwarded.outputDirectory();
        const auto quick = quickDestination(planExport(forwarded, edit));
        const auto random = quickDestination(anonymizePlan(forwarded));
        if (previous.isNull())
            qunsetenv("FLATPAK_ID");
        else
            qputenv("FLATPAK_ID", previous);

        const QDir videos(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
        QCOMPARE(originalDir, QFileInfo(source.path).dir());
        QCOMPARE(editedDir, videos);
        QCOMPARE(QFileInfo(quick).dir(), videos);
        QCOMPARE(QFileInfo(random).dir(), videos);
    }

    void packetBudget() {
        QCOMPARE(source.audioChannels, 1);
        Source clip = source;
        clip.durationMs = edit.endMs = 20000;
        clip.audioBps = 128000;
        clip.bytes = 50000000;
        edit.limit = 2000000;
        auto plan = planExport(clip, edit);
        QVERIFY(plan.error.isEmpty());
        QCOMPARE(plan.audioChannels, 1);
        QCOMPARE(plan.audioBps, 96000);
        const auto reserve = 16384 + 16 * 20 * (30 + 47);
        QCOMPARE(plan.videoBps, int((edit.limit * .985 - reserve) * 8 / 20) - plan.audioBps);
        QVERIFY(!plan.fitAgain(edit.limit, 1800000));
        auto largerAudio = plan;
        QVERIFY(plan.fitAgain(2100000, 1900000));
        QVERIFY(largerAudio.fitAgain(2100000, 1700000));
        QVERIFY(largerAudio.videoBps < plan.videoBps);
        edit.limit = 100000;
        QVERIFY(!planExport(clip, edit).error.isEmpty());
        edit.startMs = edit.endMs - 1;
        QVERIFY(!planExport(clip, edit).error.isEmpty());
    }

    void autoControls() {
        auto clip = source;
        clip.bytes = 10000000;
        clip.size = QSize(854, 480);
        clip.fps = 60;
        edit.crop = QRect({}, clip.size);
        edit.limit = 250000;
        edit.shortSide = 0;
        edit.fps = 0;
        const auto fixed = planExport(clip, edit);
        QCOMPARE(fixed.output, clip.size);
        QVERIFY(!fixed.sample);
        QCOMPARE(fixed.outputFps, 0.);
        edit.fps = -1;
        QVERIFY(planExport(clip, edit).sample);
        edit.shortSide = -1;
        edit.limit = 5000000;
        const auto generous = planExport(clip, edit);
        QVERIFY(!generous.sample && generous.useQualityPass);
        edit.limit = 0;
        QVERIFY(planExport(clip, edit).remux);

        const Encoder av1{"av1", "libsvtav1", {}, {Format::Mp4}};
        const auto options = av1.videoOptions(900000, Pass::Bitrate, Format::Mp4);
        QVERIFY(options.contains("-crf") && options.join(' ').contains("mbr="));
        QVERIFY(!options.contains("-maxrate") && !options.contains("-b:v"));
        const Encoder hevc{"hevc", "libx265", {}, {Format::Mp4}};
        const auto first = hevc.videoOptions(520000, Pass::Analysis, Format::Mp4);
        const auto retry = hevc.videoOptions(480000, Pass::Final, Format::Mp4);
        QVERIFY(first.join(' ').contains("pass=1") && retry.join(' ').contains("pass=2"));
        QVERIFY(first.contains("yuv420p10le") && retry.contains("yuv420p10le"));
        QVERIFY(retry.contains("hvc1"));
    }

    void tightHighFpsBudget() {
        auto clip = source;
        clip.durationMs = edit.endMs = 53517;
        clip.bytes = 273000000;
        clip.size = QSize(2560, 1440);
        clip.audio = "opus";
        clip.audioChannels = 2;
        clip.audioBps = 120159;
        edit.crop = QRect({}, clip.size);
        edit.limit = 8000000;
        edit.encoder = {"av1", "av1_vaapi", "/dev/dri/renderD128", {Format::Mp4}};
        clip.fps = 60;
        auto plan = planExport(clip, edit);
        QCOMPARE(plan.outputFps, 30.);
        QCOMPARE(plan.edit.fps, -1);
        QCOMPARE(cadenceFilter(plan, plan.outputFps), "settb=1/60,fps=30");
        edit.fps = 0;
        QCOMPARE(planExport(clip, edit).outputFps, 0.);
        edit.fps = 24;
        QCOMPARE(planExport(clip, edit).outputFps, 24.);
        edit.fps = -1;
        clip.vfr = true;
        QCOMPARE(planExport(clip, edit).outputFps, 0.);
        clip.vfr = false;
        edit.encoder = {"h264", "libx264", {}, {Format::Mp4}};
        for (const double fps : {48., 50., 60000. / 1001., 60., 120.}) {
            clip.fps = fps;
            const auto reduced = planExport(clip, edit);
            QCOMPARE(reduced.outputFps, fps / (fps == 120 ? 4 : 2));
        }
        clip.fps = 30;
        QCOMPARE(planExport(clip, edit).outputFps, 0.);
        clip.fps = 60;
        edit.limit = 100000000;
        QCOMPARE(planExport(clip, edit).outputFps, 0.);
    }

    void unlimitedAuto() {
        const Encoder h264{"h264", "libx264", {}, {Format::Mp4}};
        const Encoder av1{"av1", "libsvtav1", {}, {Format::Mp4}};
        Preset preset;
        preset.limited = false;
        preset.codec = "auto";
        auto plan = quickPlan(source, {h264}, preset);
        QVERIFY(!plan.remux && !plan.sample && !plan.videoBps);
        QVERIFY(plan.edit.onlyIfSmaller && plan.copyAudio);
        QCOMPARE(plan.output, source.size);
        QCOMPARE(plan.outputFps, 0.);
        QVERIFY(quickDestination(plan).endsWith("-compressed.mp4"));
        auto clip = source;
        clip.audio = "opus";
        const auto efficient = quickPlan(clip, {h264, av1}, preset);
        QCOMPARE(efficient.edit.encoder.codec, "av1");
        QVERIFY(efficient.copyAudio);
        const auto args = encodeArguments(efficient, Pass::Quality, "output.mp4");
        QVERIFY(args.contains("passthrough") && args.contains("copy"));
        preset.codec = "h264";
        QVERIFY(quickPlan(source, {h264}, preset).remux);

        // Simulate an already smaller input. Never publish a larger quick copy.
        plan.source.bytes = 1;
        Export job;
        QSignalSpy done(&job, &Export::finished);
        const auto output = dir.filePath("oversized.mp4");
        job.start(plan, output);
        QVERIFY(done.wait(15000));
        QVERIFY(!done[0][1].toString().isEmpty());
        QVERIFY(!QFileInfo::exists(output));
    }

    void sampling() {
        const auto path = dir.filePath("slides.mp4");
        QCOMPARE(QProcess::execute("ffmpeg", {"-v", "error", "-f", "lavfi", "-i",
                                              "testsrc2=size=854x480:rate=1,fps=60000/1001", "-t", "4",
                                              "-c:v", "libx264", path}),
                 0);
        auto clip = probe(path);
        clip.bytes = 2000000;
        edit.limit = 160000;
        edit.endMs = clip.durationMs;
        edit.crop = QRect({}, clip.size);
        edit.shortSide = 0;
        auto plan = planExport(clip, edit);
        QVERIFY(plan.sample);
        const std::atomic_bool active{false};
        refineAutoPlan(plan, dir.path(), active);
        QCOMPARE(plan.output, QSize(854, 480));
        QVERIFY(qAbs(plan.outputFps - 30000. / 1001) < .001);
        edit.shortSide = -1;
        edit.fps = 24;
        plan = planExport(clip, edit);
        refineAutoPlan(plan, dir.path(), active);
        QCOMPARE(plan.outputFps, 24.);
        const auto packets = measureVideoPacketBytes(path, active);
        QVERIFY(packets > 0 && packets < QFileInfo(path).size());
    }

    void cancelSampling() {
        edit.limit = 150000;
        Export job;
        QSignalSpy done(&job, &Export::finished);
        QSignalSpy steps(&job, &Export::progress);
        const auto path = dir.filePath("stopped.mp4");
        job.start(planExport(source, edit), path);
        QCOMPARE(steps.first()[1].toString(), "Sampling");
        QTimer::singleShot(10, &job, &Export::cancel);
        QVERIFY(done.wait(3000));
        QCOMPARE(done.count(), 1);
        QVERIFY(done[0][0].toString().isEmpty() && done[0][1].toString().isEmpty());
        QVERIFY(!QFileInfo::exists(path) && !job.running());
        QVERIFY(QDir(dir.path()).entryList({".shrimp-*"}, QDir::Dirs | QDir::Hidden).isEmpty());
    }

    void measuredRetry() {
        edit.shortSide = 0;
        edit.fps = 0;
        edit.limit = 250000;
        auto plan = planExport(source, edit);
        // Force a first-pass estimate that cannot fit so the exported file drives the retry.
        plan.videoBps = 1200000;
        const auto path = dir.filePath("retry.mp4");
        Export job;
        QSignalSpy done(&job, &Export::finished);
        QSignalSpy steps(&job, &Export::progress);
        job.start(plan, path);
        QVERIFY(done.wait(15000));
        QVERIFY2(done[0][1].toString().isEmpty(), qPrintable(done[0][1].toString()));
        int analyses = 0;
        bool checked = false;
        for (const auto &step : steps) {
            const auto phase = step[1].toString();
            if (phase == "Checking size")
                checked = true;
            if (phase.startsWith("Analyzing") && checked)
                ++analyses;
        }
        QVERIFY(checked);
        QCOMPARE(analyses, 0);
        const auto result = probe(path);
        QVERIFY(result.bytes > 0 && result.bytes <= edit.limit);
        QCOMPARE(result.audioChannels, 1);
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

    void compressionPolicies() {
        const Encoder h264{"h264", "libx264", {}, {Format::Mp4, Format::Mkv}};
        const Encoder hevc{"hevc", "libx265", {}, {Format::Mp4, Format::Mkv}};
        const Encoder vp9{"vp9", "libvpx-vp9", {}, {Format::WebM, Format::Mkv}};
        const Encoder av1{"av1", "libsvtav1", {}, {Format::Mp4, Format::WebM, Format::Mkv}};
        const Encoder gpu{"av1", "av1_vaapi", "gpu", av1.formats};
        const Encoder vvc{"vvc", "libvvenc", {}, {Format::Mkv}};
        const QList<Encoder> all{h264, vp9, hevc, av1, gpu, vvc};
        QCOMPARE(bestQualityCodec(all, Format::Mkv), "vvc");
        QCOMPARE(bestQualityCodec(all, Format::Mp4), "av1");
        QCOMPARE(bestQualityCodec({vp9, h264, hevc}, Format::Mkv), "hevc");
        QCOMPARE(bestQualityCodec({h264, vp9}, Format::WebM), "vp9");
        QCOMPARE(bestQualityCodec({h264}, Format::Mp4), "h264");
        QVERIFY(bestQualityCodec({h264}, Format::WebM).isEmpty());

        QSettings prefs(QSettings::IniFormat, QSettings::UserScope, "shrimp", "preferences");
        auto clip = source;
        clip.bytes = 100000000;
        clip.durationMs = 120000;
        clip.size = {1920, 1080};
        clip.fps = 60;
        clip.audioBps = 160000;
        const auto standard = quickPlan(clip, all, compressionPreset("8"));
        QCOMPARE(standard.edit.encoder.name, "libx264");
        QCOMPARE(standard.edit.autoHevc.name, "libx265");
        prefs.setValue("codec", "best");
        prefs.setValue("audio", "preserve");
        for (const auto *target : {"8", "16", "25", "auto"}) {
            const auto plan = quickPlan(clip, all, compressionPreset(target));
            QVERIFY(plan.error.isEmpty());
            QCOMPARE(plan.edit.encoder.name, "av1_vaapi");
            QVERIFY(plan.edit.autoHevc.name.isEmpty());
            QVERIFY(plan.copyAudio);
            QCOMPARE(plan.edit.limit, QString(target).toInt() * 1000000);
            if (plan.edit.limit) {
                QCOMPARE(plan.audioBps, clip.audioBps);
                QCOMPARE(plan.edit.cpuFallback.name, "libsvtav1");
            } else {
                QVERIFY(plan.edit.onlyIfSmaller && plan.edit.qualityCompression);
                QCOMPARE(plan.outputFps, 0);
                QCOMPARE(plan.output, clip.size);
            }
        }
        prefs.setValue("priority", "quality");
        auto plan = quickPlan(clip, all, compressionPreset("8"));
        QCOMPARE(plan.edit.encoder.name, "libsvtav1");
        auto args = encodeArguments(plan, Pass::Bitrate, "test.mp4");
        QCOMPARE(args.at(args.indexOf("-preset") + 1), "6");
        prefs.setValue("encoder", "gpu");
        QCOMPARE(quickPlan(clip, all, compressionPreset("auto")).edit.encoder.name, "av1_vaapi");
        prefs.setValue("priority", "speed");
        prefs.setValue("format", "webm");
        prefs.setValue("codec", "legacy");
        clip.audio = "opus";
        plan = quickPlan(clip, all, compressionPreset("8"));
        QCOMPARE(plan.edit.format, Format::Mp4);
        QCOMPARE(plan.edit.encoder.name, "libx264");
        QVERIFY(!plan.copyAudio && !plan.sample && plan.edit.autoHevc.name.isEmpty());
        args = encodeArguments(plan, Pass::Final, "test.mp4");
        QVERIFY(args.contains("aac") && args.contains("veryfast"));
        prefs.setValue("codec", "av1");
        QVERIFY(!quickPlan(clip, {vp9}, compressionPreset("8")).error.isEmpty());
        QCOMPARE(quickPlan(clip, {vp9, av1}, compressionPreset("8")).edit.encoder.name, "libsvtav1");
    }

    void compressionPreferences() {
        QSettings last(QSettings::IniFormat, QSettings::UserScope, "shrimp", "presets");
        last.setValue("codec", "vp9");
        last.setValue("format", "webm");
        last.setValue("Frame rate", 15);
        Editor window(source);
        window.show();
        auto *gear = window.findChild<QPushButton *>("preferences");
        QVERIFY(gear);
        QTRY_VERIFY_WITH_TIMEOUT(gear->isEnabled(), 15000);
        QTimer::singleShot(50, this, [&] {
            auto *dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            QTimer::singleShot(3000, dialog, &QWidget::close);
            auto *format = dialog->findChild<QComboBox *>("format");
            auto *codec = dialog->findChild<QComboBox *>("codec");
            QVERIFY(format && codec);
            QCOMPARE(format->currentText(), "MP4");
            QCOMPARE(codec->currentText(), "Auto");
            format->setCurrentText("WebM");
            QCOMPARE(codec->findText("H.264"), -1);
            codec->setCurrentText("Legacy");
            QCOMPARE(format->currentText(), "MP4");
            QVERIFY(!format->isEnabled());
            codec->setCurrentText("Best Quality");
            QVERIFY(format->isEnabled());
            dialog->findChild<QComboBox *>("priority")->setCurrentText("Quality");
            dialog->findChild<QComboBox *>("fps")->setCurrentText("Up to 30 fps");
            dialog->findChild<QComboBox *>("audio")->setCurrentText("Remove");
            dialog->findChild<QCheckBox *>("anonymize")->setChecked(true);
            if (qEnvironmentVariableIsSet("SHRIMP_PREFERENCES_SCREENSHOT"))
                dialog->grab().save(qEnvironmentVariable("SHRIMP_PREFERENCES_SCREENSHOT"));
            dialog->findChild<QPushButton *>("export")->click();
        });
        gear->click();
        const auto prefs = compressionPreset("auto");
        QCOMPARE(prefs.codec, "best");
        QCOMPARE(prefs.priority, Priority::Quality);
        QCOMPARE(prefs.fps, 30);
        QVERIFY(!prefs.limited && !prefs.gpu && prefs.mute);
        QVERIFY(prefs.anonymize && compressionPreset("8").anonymize);
        QVERIFY(!readPreset().anonymize);
        QVERIFY(!window.findChild<QCheckBox *>("anonymize")->isChecked());
        QCOMPARE(window.findChild<QComboBox *>("Format")->currentText(), "WebM");
        QCOMPARE(readPreset().codec, "vp9");
        QCOMPARE(readPreset().fps, 15);
        QVERIFY(!readPreset().mute);
    }

    void randomNameAndAnonymize() {
        Editor window(source);
        window.show();
        auto *field = window.findChild<QLineEdit *>("destination");
        auto *shuffle = window.findChild<QPushButton *>("randomizeName");
        auto *privacy = window.findChild<QCheckBox *>("anonymize");
        auto *save = window.findChild<QPushButton *>("export");
        QVERIFY(field && shuffle && privacy && save && !shuffle->icon().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(save->isEnabled(), 15000);
        QTemporaryDir other;
        QVERIFY(other.isValid());
        field->setText(other.filePath("Custom name.mp4"));
        shuffle->click();
        const auto first = field->text();
        QCOMPARE(QFileInfo(first).absolutePath(), other.path());
        const QRegularExpression randomName("^[A-Za-z0-9]{15}\\.mp4$");
        QVERIFY(randomName.match(QFileInfo(first).fileName()).hasMatch());
        QVERIFY(!privacy->isChecked() && !field->isReadOnly());
        shuffle->click();
        const auto manual = field->text();
        QVERIFY(manual != first);
        privacy->click();
        QVERIFY(field->isReadOnly() && field->text() != manual);
        const auto generated = field->text();
        shuffle->click();
        QVERIFY(privacy->isChecked() && generated != field->text());
        privacy->click();
        QCOMPARE(field->text(), manual);
        QVERIFY(!field->isReadOnly());
        privacy->click();
        const auto path = field->text();
        save->click();
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path), 10000);
        QVERIFY(readPreset().anonymize && !compressionPreset("8").anonymize);
        QVERIFY(path != field->text() &&
                randomName.match(QFileInfo(field->text()).fileName()).hasMatch());
        const auto last = quickPlan(source, availableEncoders(), readPreset());
        QVERIFY(last.edit.anonymize);
        QVERIFY(randomName.match(QFileInfo(quickDestination(last)).fileName()).hasMatch());
        Editor next(source);
        QVERIFY(next.findChild<QCheckBox *>("anonymize")->isChecked());
        auto *restored = next.findChild<QLineEdit *>("destination");
        QVERIFY(randomName.match(QFileInfo(restored->text()).fileName()).hasMatch());
        const auto stem = QFileInfo(restored->text()).completeBaseName();
        next.findChild<QComboBox *>("Format")->setCurrentText("WebM");
        QCOMPARE(QFileInfo(restored->text()).fileName(), stem + ".webm");
    }

    void metadataOnly() {
        const auto input = dir.filePath("private.mkv");
        QCOMPARE(QProcess::execute("ffmpeg", {"-v",
                                              "error",
                                              "-i",
                                              source.path,
                                              "-map",
                                              "0:v",
                                              "-map",
                                              "0:a",
                                              "-map",
                                              "0:a",
                                              "-c",
                                              "copy",
                                              "-metadata",
                                              "title=Secret",
                                              "-metadata",
                                              "location=+32.234-100.112/",
                                              "-metadata:s:a:1",
                                              "title=SecretMic",
                                              "-metadata:s:v",
                                              "comment=SecretCamera",
                                              input}),
                 0);
        const auto plan = anonymizePlan(probe(input));
        QVERIFY(plan.remux && plan.edit.anonymize && !plan.sample);
        const auto path = quickDestination(plan);
        QVERIFY(path.endsWith(".mkv") && !path.contains("private.mkv"));
        Export job;
        QSignalSpy done(&job, &Export::finished);
        job.start(plan, path);
        QVERIFY(done.wait(10000));
        QVERIFY2(done[0][1].toString().isEmpty(), qPrintable(done[0][1].toString()));
        QProcess inspect;
        inspect.start("ffprobe", QStringList{"-show_chapters"} + probeArguments(path));
        QVERIFY(inspect.waitForFinished());
        auto json = inspect.readAllStandardOutput();
        QVERIFY(!json.contains("Secret") && !json.contains("+32.234") && cleanMetadata(json));
        QCOMPARE(QJsonDocument::fromJson(json).object()["streams"].toArray().size(), 3);
        auto hashes = [](const QString &file) {
            QProcess hash;
            hash.start("ffmpeg",
                       {"-v", "error", "-i", file, "-map", "0", "-c", "copy", "-f", "streamhash", "-"});
            if (!hash.waitForFinished() || hash.exitCode())
                return QByteArray();
            return hash.readAllStandardOutput();
        };
        const auto before = hashes(input);
        QVERIFY(!before.isEmpty());
        QCOMPARE(hashes(path), before);
        QVERIFY(!cleanMetadata("{}"));
        QVERIFY(!cleanMetadata(
            R"({"streams":[{"codec_type":"video","tags":{"title":"Secret"}}],"format":{},"chapters":[]})"));
        QVERIFY(!cleanMetadata(
            R"({"streams":[{"codec_type":"video"}],"format":{"tags":{"location":"Secret"}},"chapters":[]})"));
        QVERIFY(!cleanMetadata(R"({"streams":[{"codec_type":"video"}],"format":{},"chapters":[{}]})"));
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
        preset.codec = "auto";
        preset.gpu = true;
        preset.megabytes = 0.2;
        const auto automatic = quickPlan(source, encoders, preset);
        QCOMPARE(automatic.edit.encoder.name, "h264_vaapi");
        QCOMPARE(automatic.edit.autoHevc.name, "libx265");
        QCOMPARE(automatic.edit.cpuFallback.name, "libx264");
        preset.codec = "h264";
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
        QCOMPARE(readPreset().codec, "auto");
        QCOMPARE(readPreset().fps, -1);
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
