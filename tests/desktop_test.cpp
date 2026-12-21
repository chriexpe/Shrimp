// SPDX-License-Identifier: GPL-3.0-or-later

#include "quick.h"
#include <QApplication>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QProcess>
#include <QProgressDialog>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

// Stand in for Plasma on a private session bus so tests never touch the user's jobs.
class View : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.JobViewV3")
public:
    QVariantMap state;
    int result = -1;
    bool cancel = false;
    bool progress = false;
public slots:
    void update(const QVariantMap &fields) {
        state.insert(fields);
        const int value = state.value("percent").toInt();
        if (value > 0 && value < 100)
            progress = true;
        if (cancel && state.contains("title")) {
            cancel = false;
            emit cancelRequested();
        }
    }
    void terminate(uint code, const QString &, const QVariantMap &) { result = int(code); }
signals:
    void cancelRequested();
};

class Server : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.JobViewServerV2")
public:
    QString app;
    int capabilities = 0;
    int requests = 0;
public slots:
    QDBusObjectPath requestView(const QString &name, int flags, const QVariantMap &) {
        ++requests;
        app = name;
        capabilities = flags;
        return QDBusObjectPath("/View");
    }
};

class DesktopTest : public QObject {
    Q_OBJECT
private slots:
    void exportAndCancel() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto bus = QDBusConnection::sessionBus();
        Server server;
        View view;
        QVERIFY(bus.registerService("org.kde.JobViewServer"));
        QVERIFY(bus.registerObject("/JobViewServer", &server, QDBusConnection::ExportAllSlots));
        QVERIFY(bus.registerObject("/View", &view,
                                   QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        const auto clip = dir.filePath("test & sample.mp4");
        QCOMPARE(QProcess::execute("ffmpeg",
                                   {"-v", "error", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30",
                                    "-t", "5", "-c:v", "libx264", "-crf", "10", clip}),
                 0);
        QProcess proc;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("XDG_CONFIG_HOME", dir.path());
        env.insert("XDG_CACHE_HOME", dir.path());
        proc.setProcessEnvironment(env);
        proc.setProcessChannelMode(QProcess::ForwardedChannels);
        const auto original = QFileInfo(clip).size();
        const auto binary = QCoreApplication::applicationDirPath() + "/shrimp";
        QSettings preset(dir.filePath("shrimp/presets.ini"), QSettings::IniFormat);
        preset.setValue("format", "webm");
        preset.setValue("codec", "vp9");
        preset.setValue("limited", false);
        preset.sync();
        for (const auto &mode : QStringList{"anonymize", "compress-cancel", "compress", "quality",
                                            "compress-best", "last-cancel", "last"}) {
            const bool best = mode == "compress-best";
            const bool anonymize = mode == "anonymize";
            if (best) {
                QSettings prefs(dir.filePath("shrimp/preferences.ini"), QSettings::IniFormat);
                prefs.setValue("format", "webm");
                prefs.setValue("codec", "best");
                prefs.setValue("encoder", "cpu");
                prefs.setValue("anonymize", true);
            }
            const bool quality = mode == "quality";
            const bool compress = quality || mode.startsWith("compress");
            const bool cancel = mode.endsWith("cancel");
            view.cancel = cancel;
            view.result = -1;
            view.state.clear();
            view.progress = false;
            const int before = server.requests;
            proc.start(binary, anonymize  ? QStringList{"--anonymize", clip}
                               : compress ? QStringList{"--compress", quality ? "auto" : "8", clip}
                                          : QStringList{"--last", clip});
            QVERIFY(proc.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(proc.state() == QProcess::NotRunning, 30000);
            QCOMPARE(proc.exitCode(), 0);
            QCOMPARE(server.requests, before + 1);
            QCOMPARE(server.app, "shrimp");
            QVERIFY(server.capabilities & 1);
            QTRY_VERIFY(view.result >= 0);
            QCOMPARE(view.result, cancel ? 1 : 0);
            auto target = dir.filePath(quality    ? "test & sample-compressed.mp4"
                                       : compress ? "test & sample-8MB.mp4"
                                                  : "test & sample-vp9.webm");
            if (anonymize || best) {
                target = QUrl(view.state["destUrl"].toString()).toLocalFile();
                QCOMPARE(QFileInfo(target).absolutePath(), dir.path());
                QCOMPARE(QFileInfo(target).completeBaseName().size(), 15);
                QCOMPARE(QFileInfo(target).suffix(), best ? "webm" : "mp4");
                QVERIFY(!target.contains("sample"));
            }
            if (anonymize)
                QVERIFY(!QFileInfo::exists(dir.filePath("shrimp/encoders.json")));
            if (quality || best) {
                QVERIFY(QFileInfo(target).size() < original);
                QProcess probe;
                probe.start("ffprobe", probeArguments(target));
                QVERIFY(probe.waitForFinished());
                const auto result = parseProbe(target, probe.readAllStandardOutput());
                QCOMPARE(result.size, QSize(640, 360));
                QCOMPARE(result.fps, 30.);
                if (best)
                    QVERIFY(result.video == "av1" || result.video == "vp9");
            }
            QCOMPARE(QFileInfo::exists(target), !cancel);
            if (!cancel) {
                QCOMPARE(view.state["percent"].toInt(), 100);
                QCOMPARE(QUrl(view.state["destUrl"].toString()).toLocalFile(), target);
                QVERIFY(!view.state["title"].toString().isEmpty());
            }
            if (!cancel && !compress && !anonymize)
                QVERIFY(view.progress);
            QVERIFY(QDir(dir.path()).entryList({".shrimp-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
            QCOMPARE(QFileInfo(clip).size(), original);
        }
        QVERIFY(bus.unregisterService("org.kde.JobViewServer"));
    }

    void quickWindows() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("XDG_CACHE_HOME", dir.path().toUtf8());
        QApplication::setDesktopFileName("shrimp");
        auto bus = QDBusConnection::sessionBus();
        Server server;
        View view;
        QVERIFY(bus.registerObject("/JobViewServer", &server, QDBusConnection::ExportAllSlots));
        QVERIFY(bus.registerObject("/View", &view,
                                   QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        const auto clip = dir.filePath("window-test.mp4");
        QCOMPARE(QProcess::execute("ffmpeg",
                                   {"-v", "error", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30",
                                    "-t", "5", "-c:v", "libx264", clip}),
                 0);
        QProcess probe;
        probe.start("ffprobe", probeArguments(clip));
        QVERIFY(probe.waitForFinished());
        const auto source = parseProbe(clip, probe.readAllStandardOutput());
        QCOMPARE(source.durationMs, 5000);
        Preset preset;
        preset.codec = "auto";
        preset.megabytes = 0.15;
        for (const bool plasma : {false, true}) {
            if (plasma)
                QVERIFY(bus.registerService("org.kde.JobViewServer"));
            bool created = false, minimized = false, foreground = false;
            QTimer observe;
            connect(&observe, &QTimer::timeout, this, [&] {
                for (auto *widget : QApplication::topLevelWidgets()) {
                    if (!qobject_cast<QProgressDialog *>(widget))
                        continue;
                    created = true;
                    if (widget->isVisible()) {
                        minimized |= widget->isMinimized();
                        foreground |= !widget->isMinimized();
                    }
                }
            });
            observe.start(10);
            QCOMPARE(runQuick(source, preset, false), 0);
            observe.stop();
            QCOMPARE(created, !plasma);
            QCOMPARE(minimized, !plasma);
            QVERIFY(!foreground);
            if (plasma) {
                QCOMPARE(server.requests, 1);
                QVERIFY(bus.unregisterService("org.kde.JobViewServer"));
            }
        }
    }
};

QTEST_MAIN(DesktopTest)
#include "desktop_test.moc"
