// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "plan.h"
#include <QProcess>
#include <QTemporaryDir>
#include <memory>

// Each attempt writes only to its private directory on the destination filesystem.
class Export : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    ~Export() override;
    void start(Plan plan, const QString &destination);
    void cancel();
    bool running() const { return bool(scratch); }

signals:
    void progress(int percent, const QString &phase);
    void finished(const QString &path, const QString &error);

private:
    void runPass(Pass next);
    Pass targetPass() const;
    void passFinished(int code, QProcess::ExitStatus status);
    void complete(const QString &path, const QString &error);

    Plan plan;
    QString destination, output, phase;
    std::unique_ptr<QTemporaryDir> scratch;
    QProcess process;
    Pass pass = Pass::Quality;
    int corrections = 0;
    bool cancelled = false;
    QByteArray errors;
};
