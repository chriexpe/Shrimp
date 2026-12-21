// SPDX-License-Identifier: GPL-3.0-or-later

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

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
public slots:
    QDBusObjectPath requestView(const QString &name, int flags, const QVariantMap &) {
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
                                    "-t", "5", "-c:v", "libx264", clip}),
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
        for (const auto &mode : {"compress", "cancel", "last"}) {
            const bool compress = QString(mode) == "compress";
            const bool cancel = QString(mode) == "cancel";
            view.cancel = cancel;
            view.result = -1;
            view.state.clear();
            view.progress = false;
            proc.start(binary,
                       compress ? QStringList{"--compress", "8", clip} : QStringList{"--last", clip});
            QVERIFY(proc.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(proc.state() == QProcess::NotRunning, 30000);
            QCOMPARE(proc.exitCode(), 0);
            QCOMPARE(server.app, "shrimp");
            QVERIFY(server.capabilities & 1);
            QTRY_VERIFY(view.result >= 0);
            QCOMPARE(view.result, cancel ? 1 : 0);
            auto target = dir.filePath(compress ? "test & sample-8MB.mp4" : "test & sample-vp9.webm");
            QCOMPARE(QFileInfo::exists(target), !cancel);
            if (!cancel) {
                QCOMPARE(view.state["percent"].toInt(), 100);
                QCOMPARE(QUrl(view.state["destUrl"].toString()).toLocalFile(), target);
                QVERIFY(!view.state["title"].toString().isEmpty());
            }
            if (!cancel && !compress)
                QVERIFY(view.progress);
            QVERIFY(QDir(dir.path()).entryList({".shrimp-*"}, QDir::Hidden | QDir::Dirs).isEmpty());
            QCOMPARE(QFileInfo(clip).size(), original);
        }
    }
};

QTEST_GUILESS_MAIN(DesktopTest)
#include "desktop_test.moc"
