// SPDX-License-Identifier: GPL-3.0-or-later

#include "export.h"

#include "auto_plan.h"
#include "privacy.h"
#include <QDir>
#include <QtConcurrentRun>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <stdio.h>

Export::~Export() {
    cancelled = true;
    worker.waitForFinished();
    process.disconnect(this);
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished();
    }
}

void Export::prepareAndStart(std::function<Plan()> preparePlan, const QString &path) {
    if (running())
        return;
    preparing = true;
    cancelled = false;
    connect(&worker, &QFutureWatcherBase::finished, this, [this, path] {
        worker.disconnect(this);
        preparing = false;
        if (cancelled)
            return complete({}, {});
        start(worker.result(), path);
    });
    emit progress(0, "Checking available encoders…");
    worker.setFuture(QtConcurrent::run(std::move(preparePlan)));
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

    connect(&worker, &QFutureWatcherBase::finished, this, [this] {
        if (cancelled)
            return complete({}, {});
        plan = worker.result();
        if (!plan.error.isEmpty())
            return complete({}, plan.error);
        if (corrections) {
            // No filters or pixel format changed. The two-pass encoder can reuse its analysis.
            return runPass(pass == Pass::Final ? Pass::Final : targetPass());
        }
        runPass(plan.useQualityPass ? Pass::Quality : targetPass());
    });
    prepare();
}

void Export::prepare() {
    if (!plan.sample)
        return runPass(plan.remux || !plan.videoBps || plan.useQualityPass ? Pass::Quality
                                                                           : targetPass());
    emit progress(0, "Sampling");
    worker.setFuture(QtConcurrent::run([this, request = plan, dir = scratch->path()]() mutable {
        refineAutoPlan(request, dir, cancelled);
        return request;
    }));
}

void Export::inspectOvershoot(qint64 bytes) {
    ++corrections;
    emit progress(0, "Checking size");
    worker.setFuture(QtConcurrent::run([this, request = plan, file = output, bytes]() mutable {
        const auto videoBytes = measureVideoPacketBytes(file, cancelled);
        if (!request.fitAgain(bytes, videoBytes))
            request.error = "Could not fit this clip. Increase the limit or shorten the video.";
        else if (!request.edit.cpuFallback.name.isEmpty()) {
            request.edit.encoder = request.edit.cpuFallback;
            request.edit.cpuFallback = {};
        }
        return request;
    }));
}

void Export::cancel() {
    if (running()) {
        cancelled = true;
        if (process.state() != QProcess::NotRunning)
            process.kill();
    }
}

Pass Export::targetPass() const {
    return plan.edit.encoder.twoPass() ? Pass::Analysis : Pass::Bitrate;
}

void Export::runPass(Pass next) {
    pass = next;
    phase = plan.remux ? "Copying streams" : pass == Pass::Analysis ? "Analyzing" : "Encoding";
    if (plan.sample || plan.edit.qualityCompression) {
        const auto fps = plan.outputFps ? plan.outputFps : plan.source.fps;
        phase += QString(" · %1 · %2 × %3")
                     .arg(plan.edit.encoder.label())
                     .arg(plan.output.width())
                     .arg(plan.output.height());
        if (fps > 0)
            phase += QString(" · %1 fps").arg(fps, 0, 'g', 4);
    }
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
    if (plan.edit.onlyIfSmaller && bytes >= plan.source.bytes)
        return complete({}, "The original is already smaller or the same size. No copy was saved.");
    if (plan.edit.limit && bytes > plan.edit.limit) {
        if (plan.remux) {
            // Container changes can push a stream copy over the limit.
            auto source = plan.source;
            source.bytes = bytes;
            plan = planExport(source, plan.edit);
            if (!plan.error.isEmpty())
                return complete({}, plan.error);
            return prepare();
        }
        if (pass == Pass::Quality)
            return runPass(targetPass());
        if (corrections < 2)
            return inspectOvershoot(bytes);
        return complete({}, "Could not fit this clip. Increase the limit or shorten the video.");
    }

    if (plan.edit.anonymize)
        return verifyMetadata();
    publish();
}

void Export::verifyMetadata() {
    // Reuse the cancellable process while the result is still private.
    process.disconnect(this);
    process.readAllStandardOutput();
    process.readAllStandardError();
    connect(&process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            complete({}, "Could not start ffprobe to verify metadata. No copy was saved.");
    });
    connect(&process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (cancelled)
            return complete({}, {});
        if (status != QProcess::NormalExit || code || !process.readAllStandardError().isEmpty() ||
            !cleanMetadata(process.readAllStandardOutput()))
            return complete({}, "Could not verify metadata removal. No copy was saved.");
        publish();
    });
    verifyTimeout.setSingleShot(true);
    connect(&verifyTimeout, &QTimer::timeout, &process, &QProcess::kill, Qt::UniqueConnection);
    verifyTimeout.start(15000);
    auto args = probeArguments(output);
    args.prepend("-show_chapters");
    process.start("ffprobe", args);
    emit progress(99, "Verifying metadata");
}

void Export::publish() {
    // Atomic and no-clobber, including a file or symlink created while encoding.
    if (renameat2(AT_FDCWD, QFile::encodeName(output).constData(), AT_FDCWD,
                  QFile::encodeName(destination).constData(), RENAME_NOREPLACE) != 0)
        return complete({}, "Could not save the file. " + QString::fromLocal8Bit(strerror(errno)));
    complete(destination, {});
}

void Export::complete(const QString &path, const QString &error) {
    verifyTimeout.stop();
    process.disconnect(this);
    worker.disconnect(this);
    scratch.reset();
    emit finished(path, error);
}
