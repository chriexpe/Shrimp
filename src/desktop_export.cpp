// SPDX-License-Identifier: GPL-3.0-or-later

#include "desktop_export.h"
#ifdef SHRIMP_PLASMA
#include <KJob>
#include <KUiServerV2JobTracker>
#include <QApplication>
#include <QDBusConnectionInterface>
#include <QFileInfo>
#include <QUrl>

// One Plasma job spans every FFmpeg pass, including retries to meet a size limit.
class ExportNotification final : public KJob {
public:
    ExportNotification(Export &task, const Plan &plan, const QString &destination)
        : KJob(&task), task(task), file(QFileInfo(destination).fileName()) {
        setCapabilities(Killable);
        setProperty("immediateProgressReporting", true);
        setProperty("destUrl", QUrl::fromLocalFile(destination).toString(QUrl::FullyEncoded));
        title = plan.metadataOnly ? QString("Anonymizing video metadata")
                : plan.edit.limit ? QString("Compressing video to %1 MB")
                                        .arg(QLocale().toString(plan.edit.limit / 1000000., 'g', 7))
                : plan.edit.qualityCompression
                    ? QString("Compressing video without a size limit")
                    : QString("Converting video to %1").arg(extension(plan.edit.format).toUpper());
        connect(&task, &Export::progress, this, [this](int percent, const QString &phase) {
            if (phase != previous) {
                previous = phase;
                Q_EMIT description(this, title, {"Output", file}, {"Stage", phase});
            }
            setPercent(percent);
        });
        connect(&task, &Export::finished, this, [this](const QString &path, const QString &error) {
            if (path.isEmpty()) {
                setError(error.isEmpty() ? KilledJobError : UserDefinedError);
                setErrorText(error.left(500));
                setProperty("destUrl", QString());
            } else {
                setPercent(100);
            }
            emitResult();
        });
    }

    void start() override {
        static auto *tracker = new KUiServerV2JobTracker(qApp);
        tracker->registerJob(this);
    }

private:
    bool doKill() override {
        // KJob completes immediately on kill. Export still waits for FFmpeg to exit and cleans up.
        task.disconnect(this);
        task.cancel();
        return true;
    }
    Export &task;
    QString title, file, previous;
};

bool trackExport(Export &task, const Plan &plan, const QString &destination) {
    auto *bus = QDBusConnection::sessionBus().interface();
    if (QApplication::desktopFileName().isEmpty() || !bus ||
        !bus->isServiceRegistered("org.kde.JobViewServer").value())
        return false;
    auto *notification = new ExportNotification(task, plan, destination);
    notification->start();
    return true;
}
#else
bool trackExport(Export &, const Plan &, const QString &) {
    return false;
}
#endif
