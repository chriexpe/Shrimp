// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "plan.h"
#include <QFutureWatcher>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

// Each attempt writes only to its private directory on the destination filesystem.
class Export : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~Export() override;
    void prepareAndStart(std::function<Plan()> preparePlan, const QString &destination);
    void start(Plan plan, const QString &destination);
    void cancel();
    bool running() const { return preparing || bool(scratch); }

signals:
    void progress(int percent, const QString &phase);
    void finished(const QString &path, const QString &error);

private:
    void prepare();
    void inspectOvershoot(qint64 bytes);
    void runPass(Pass next);
    Pass targetPass() const;
    void passFinished(int code, QProcess::ExitStatus status);
    void verifyMetadata();
    void publish();
    void complete(const QString &path, const QString &error);

    Plan plan;
    QString destination, output, phase;
    std::unique_ptr<QTemporaryDir> scratch;
    QProcess process;
    QTimer verifyTimeout;
    Pass pass = Pass::Quality;
    int corrections = 0;
    bool preparing = false;
    std::atomic_bool cancelled{false};
    QFutureWatcher<Plan> worker;
    QByteArray errors;
};
