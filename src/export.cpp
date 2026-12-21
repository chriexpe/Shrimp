// SPDX-License-Identifier: GPL-3.0-or-later

#include "export.h"

#include <QDir>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdio.h>

Export::~Export() {
    process.disconnect(this);
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
}

void Export::start(Plan request, const QString &path) {
    if (running())
        return;
    plan = std::move(request);
    destination = QFileInfo(path).absoluteFilePath();
    if (!plan.error.isEmpty())
        return complete({}, plan.error);
    if (QFileInfo::exists(destination))
        return complete({}, "This file already exists. Choose a different name.");
    const auto dir = QFileInfo(destination).absoluteDir();
    scratch = std::make_unique<QTemporaryDir>(dir.filePath(".shrimp-XXXXXX"));
    if (!scratch->isValid())
        return complete({}, "Cannot write to this folder. Choose a different destination.");
    output = scratch->filePath("result." + extension(plan.edit.format));
    cancelled = false;
    corrections = 0;
    process.setWorkingDirectory(scratch->path());
    connect(&process, &QProcess::finished, this, &Export::passFinished);
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete({}, "Could not start FFmpeg. Check that it is installed.");
    });
    connect(&process, &QProcess::readyReadStandardError, this,
            [this] { errors = (errors + process.readAllStandardError()).right(2048); });
    connect(&process, &QProcess::readyReadStandardOutput, this, [this] {
        while (process.canReadLine()) {
            const auto line = process.readLine();
            if (!line.startsWith("out_time_us="))
                continue;
            double fraction = line.mid(12).trimmed().toLongLong() / (plan.durationMs() * 1000.);
            fraction = qBound(0., fraction, 1.);
            if (pass == Pass::Analysis)
                fraction /= 2;
            else if (pass == Pass::Final)
                fraction = (1 + fraction) / 2;
            emit progress(qMin(99, int(fraction * 100)), phase);
        }
    });

    // With ample room, try one quality pass instead of inflating a short clip.
    const double pixelsPerSecond = double(plan.output.width()) * plan.output.height() *
                                   (plan.edit.fps ? plan.edit.fps : qMax(plan.source.fps, 24.));
    runPass(plan.videoBps && plan.videoBps < pixelsPerSecond * 0.24 ? targetPass() : Pass::Quality);
}

void Export::cancel() {
    if (running()) {
        cancelled = true;
        process.kill();
    }
}

Pass Export::targetPass() const {
    return plan.edit.encoder.twoPass() ? Pass::Analysis : Pass::Bitrate;
}

void Export::runPass(Pass next) {
    pass = next;
    phase = plan.remux ? "Copying streams" : pass == Pass::Analysis ? "Analyzing" : "Encoding";
    if (corrections)
        phase += " · adjusting size";
    errors.clear();
    process.start("ffmpeg", encodeArguments(plan, pass, output));
    emit progress(pass == Pass::Final ? 50 : 0, phase);
}

void Export::passFinished(int code, QProcess::ExitStatus status) {
    if (cancelled)
        return complete({}, {});
    if (status != QProcess::NormalExit || code != 0)
        return complete({}, "FFmpeg failed. " + QString::fromUtf8(errors).trimmed());
    if (pass == Pass::Analysis)
        return runPass(Pass::Final);

    const qint64 bytes = QFileInfo(output).size();
    if (bytes <= 0)
        return complete({}, "FFmpeg produced no output.");
    if (plan.edit.limit && bytes > plan.edit.limit) {
        if (plan.remux) {
            // Container changes can push a stream copy over the limit.
            auto source = plan.source;
            source.bytes = bytes;
            plan = planExport(source, plan.edit);
            if (!plan.error.isEmpty())
                return complete({}, plan.error);
        }
        if (pass == Pass::Quality)
            return runPass(targetPass());
        if (corrections < 2 && plan.fitAgain(bytes)) {
            ++corrections;
            return runPass(targetPass());
        }
        return complete({}, "Could not fit this clip. Increase the limit or shorten the video.");
    }

    // Atomic and no-clobber, including a file or symlink created while encoding.
    if (renameat2(AT_FDCWD, QFile::encodeName(output).constData(), AT_FDCWD,
                  QFile::encodeName(destination).constData(), RENAME_NOREPLACE) != 0)
        return complete({}, "Could not save the file. " + QString::fromLocal8Bit(strerror(errno)));
    complete(destination, {});
}

void Export::complete(const QString &path, const QString &error) {
    process.disconnect(this);
    scratch.reset();
    emit finished(path, error);
}
