// SPDX-License-Identifier: GPL-3.0-or-later

#include "auto_plan.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <cmath>

QSize scaledDimensions(QSize crop, int targetShort) {
    const int small = qMin(crop.width(), crop.height());
    // Chroma subsampling requires even dimensions, including for odd-sized crops.
    if (targetShort <= 0 || targetShort >= small)
        return {crop.width() & ~1, crop.height() & ~1};
    const double scale = double(targetShort) / small;
    const auto even = [scale](int px) { return qBound(2, qRound(px * scale / 2.0) * 2, px & ~1); };
    return {even(crop.width()), even(crop.height())};
}

static QList<int> resolutionRungs(QSize crop) {
    const int small = qMin(crop.width(), crop.height());
    QList<int> rungs;
    for (int r : {small, 1080, 720, 540, 480, 360, 240}) {
        if (r <= small && !rungs.contains(r))
            rungs.append(r);
    }
    return rungs;
}

double comfortableBps(QSize dim, double fps, const QString &codec) {
    const double mult = (codec == "vvc")    ? 0.5
                        : (codec == "av1")  ? 0.55
                        : (codec == "hevc") ? 0.65
                        : (codec == "vp9")  ? 0.68
                                            : 1.0;
    const double areaRatio = (double(dim.width()) * dim.height()) / (1280.0 * 720.0);
    return 1350000.0 * mult * std::pow(areaRatio, 0.75) * std::pow(qMax(1.0, fps) / 30.0, 0.55);
}

int priorShortSide(QSize crop, double fps, int videoBps, const QString &codec, double demand) {
    const auto rungs = resolutionRungs(crop);
    for (int r : rungs) {
        if (videoBps >= comfortableBps(scaledDimensions(crop, r), fps, codec) * demand)
            return r;
    }
    return rungs.last();
}

namespace {
// A cancelled export must not leave FFmpeg writing into a removed temporary directory.
bool runTool(const QString &program, const QStringList &args, const std::atomic_bool &cancelled,
             QByteArray *log = nullptr, qint64 *packets = nullptr) {
    if (cancelled)
        return false;
    QProcess process;
    if (log)
        process.setProcessChannelMode(QProcess::MergedChannels);
    if (packets) {
        QObject::connect(&process, &QProcess::readyReadStandardOutput, &process, [&] {
            while (process.canReadLine())
                *packets += process.readLine().trimmed().toLongLong();
        });
    }
    QElapsedTimer timeout;
    timeout.start();
    process.start(program, args);
    while (process.state() != QProcess::NotRunning) {
        if (cancelled || timeout.elapsed() > 15000) {
            process.kill();
            process.waitForFinished();
            return false;
        }
        process.waitForFinished(50);
    }
    if (log)
        *log = process.readAllStandardOutput();
    return process.error() != QProcess::FailedToStart && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}

QStringList sampleArguments(const Plan &plan, const QString &samplePath) {
    const auto cropFilter = frameFilters(plan, scaledDimensions(plan.edit.crop.size(), 0)).join(',');
    QStringList sampleArgs{"-y", "-v", "error", "-nostdin", "-threads", "4"};
    if (plan.durationMs() <= 3500) {
        sampleArgs += localInput;
        if (plan.edit.startMs)
            sampleArgs << "-ss" << QString::number(plan.edit.startMs) + "ms";
        sampleArgs << "-i" << plan.source.path;
        if (plan.edit.endMs < plan.source.durationMs)
            sampleArgs << "-t" << QString::number(plan.durationMs()) + "ms";
        sampleArgs << "-map" << "0:V:0" << "-an" << "-vf" << cropFilter;
    } else {
        const int t0 = plan.edit.startMs + int(plan.durationMs() * 0.25);
        const int t1 = plan.edit.startMs + int(plan.durationMs() * 0.70);
        sampleArgs += localInput;
        sampleArgs << "-ss" << QString::number(t0) + "ms" << "-t" << "1" << "-i" << plan.source.path;
        sampleArgs += localInput;
        sampleArgs << "-ss" << QString::number(t1) + "ms" << "-t" << "1" << "-i" << plan.source.path;
        sampleArgs
            << "-filter_complex"
            << QString("[0:V:0]%1[v0];[1:V:0]%1[v1];[v0][v1]concat=n=2:v=1:a=0[v]").arg(cropFilter)
            << "-map" << "[v]" << "-an";
    }
    sampleArgs << "-c:v" << "libx264" << "-preset" << "ultrafast" << "-crf" << "14"
               << "-threads" << "6" << "-pix_fmt" << "yuv420p" << samplePath;
    return sampleArgs;
}

double motionRatio(const QString &path, double frames, const std::atomic_bool &cancelled) {
    QByteArray progress;
    if (!runTool("ffmpeg",
                 {"-v", "error", "-nostdin", "-progress", "pipe:1", "-i", path, "-vf",
                  "mpdecimate=hi=768:lo=320:frac=0.33", "-fps_mode", "vfr", "-f", "null", "-"},
                 cancelled, &progress))
        return 1.;
    int kept = 0;
    for (const auto &line : progress.split('\n'))
        if (line.startsWith("frame="))
            kept = line.mid(6).toInt();
    return kept > 0 ? qMin(1., kept / qMax(1., frames)) : 1.;
}

struct Trial {
    QSize size;
    double fps = 0;
    double score = -1;
    double ssimDb = 0;
    double bps = 0;
};

Trial evaluate(const Plan &plan, const Encoder &encoder, const QString &reference, double motion,
               double seconds, const std::atomic_bool &cancelled, const Trial *baseline = nullptr) {
    const QSize crop = plan.edit.crop.size();
    const auto native = scaledDimensions(crop, 0);
    const auto srcFps = plan.source.fps > 0 ? plan.source.fps : 30.;
    const bool halve = plan.edit.fps == -1 && !plan.outputFps && !plan.source.vfr && srcFps >= 47.9;
    const bool slides = motion < 0.25;
    const double center = plan.outputFps ? plan.outputFps : halve && slides ? srcFps / 2 : srcFps;
    const auto sides = resolutionRungs(crop);
    // Fast-moving sources need the full per-resolution budget. The x264 proxy
    // otherwise overestimates how far the selected encoder can stretch its bits.
    const bool busy = motion >= 0.75;
    const auto anchor = priorShortSide(crop, center, plan.videoBps, encoder.codec, busy ? 1. : 0.5);
    const auto index = sides.indexOf(anchor);
    const int up = sides[qMax(0, index - 1)];
    const int down = sides[qMin(sides.size() - 1, index + 1)];

    QList<QPair<QSize, double>> candidates;
    auto add = [&](int side, double rate) {
        const auto dim = plan.edit.shortSide < 0 ? scaledDimensions(crop, side) : plan.output;
        if (!candidates.contains({dim, rate}))
            candidates.append({dim, rate});
    };
    if (baseline) {
        // Compare codecs at the same cadence. On motion, avoid spending a speculative
        // efficiency gain twice by also raising resolution without adequate bitrate.
        candidates.append({baseline->size, baseline->fps});
        const auto rate = baseline->fps ? baseline->fps : srcFps;
        const int side = qMin(baseline->size.width(), baseline->size.height());
        for (auto it = sides.crbegin(); it != sides.crend(); ++it) {
            if (*it <= side)
                continue;
            if (slides ||
                plan.videoBps >= comfortableBps(scaledDimensions(crop, *it), rate, encoder.codec))
                add(*it, baseline->fps);
            break;
        }
    } else if (slides) {
        const double rate = halve ? srcFps / 2 : plan.outputFps;
        add(sides.first(), rate);
        add(up, rate);
        add(anchor, rate);
    } else {
        if (!busy)
            add(up, plan.outputFps);
        add(anchor, plan.outputFps);
        add(down, plan.outputFps);
        if (halve) {
            if (!busy ||
                plan.videoBps >= comfortableBps(scaledDimensions(crop, up), srcFps / 2, encoder.codec))
                add(up, srcFps / 2);
            add(anchor, srcFps / 2);
            add(down, srcFps / 2);
        }
    }

    // Short x264 trials approximate relative encoder efficiency. Only the muxed output proves fit.
    const double gain = encoder.codec == "av1" || encoder.codec == "vvc"    ? 1.85
                        : encoder.codec == "hevc" || encoder.codec == "vp9" ? 1.58
                                                                            : 1.15;
    const int bps = int(plan.videoBps * gain);
    const QString path = QFileInfo(reference).dir().filePath("trial.mp4");
    static const QRegularExpression scorePattern(R"(All:[0-9.]+\s*\(([0-9.]+|inf)\))");
    Trial best;
    for (const auto &[dim, fps] : candidates) {
        if (cancelled)
            break;
        QStringList filters;
        const auto cadence = cadenceFilter(plan, fps);
        if (!cadence.isEmpty())
            filters << cadence;
        if (dim != native)
            filters << QString("scale=%1:%2:flags=lanczos").arg(dim.width()).arg(dim.height());
        filters << "setsar=1";
        if (!runTool("ffmpeg",
                     {"-y",
                      "-v",
                      "error",
                      "-nostdin",
                      "-threads",
                      "4",
                      "-i",
                      reference,
                      "-vf",
                      filters.join(','),
                      "-an",
                      "-c:v",
                      "libx264",
                      "-threads",
                      "6",
                      "-preset",
                      "veryfast",
                      "-b:v",
                      QString::number(bps),
                      "-maxrate",
                      QString::number(int(bps * 1.25)),
                      "-bufsize",
                      QString::number(int(bps * 1.5)),
                      path},
                     cancelled))
            continue;
        // A 30 fps trial contains a subset of the original frames. Apply the same
        // selection to the reference before subsampling, or motion looks like distortion.
        const auto graph = QString("[0:v]fps=10,scale=%1:%2:flags=lanczos,setpts=PTS-STARTPTS[d];"
                                   "[1:v]%3fps=10,setpts=PTS-STARTPTS[r];[d][r]ssim")
                               .arg(native.width())
                               .arg(native.height())
                               .arg(cadence.isEmpty() ? QString{} : cadence + ",");
        QByteArray log;
        if (!runTool("ffmpeg",
                     {"-v", "info", "-nostdin", "-nostats", "-i", path, "-i", reference,
                      "-filter_complex", graph, "-f", "null", "-"},
                     cancelled, &log))
            continue;
        const auto match = scorePattern.match(QString::fromUtf8(log));
        if (!match.hasMatch())
            continue;
        const double db = match.captured(1) == "inf" ? 40. : match.captured(1).toDouble();
        const double score = db + 0.65 * motion * (fps ? fps / srcFps : 1.);
        // Treat a tenth of a dB as a tie and retain the larger image at equal cadence.
        const bool sameRate = best.size.isValid() && best.fps == fps;
        const bool close = sameRate && std::abs(score - best.score) <= 0.1;
        if (close ? dim.width() > best.size.width() : score > best.score)
            best = {dim, fps, score, db, QFileInfo(path).size() * 8. / seconds / gain};
    }
    return best;
}
} // namespace

qint64 measureVideoPacketBytes(const QString &path, const std::atomic_bool &cancelled) {
    qint64 total = 0;
    if (!runTool("ffprobe",
                 {"-v", "error", "-select_streams", "v:0", "-show_entries", "packet=size", "-of",
                  "csv=p=0", "-i", path},
                 cancelled, nullptr, &total))
        return -1;
    return total;
}

void refineAutoPlan(Plan &plan, const QString &scratchDir, const std::atomic_bool &cancelled) {
    if (!plan.sample || plan.remux || !plan.error.isEmpty())
        return;
    const auto reference = QDir(scratchDir).filePath("reference.mkv");
    if (!runTool("ffmpeg", sampleArguments(plan, reference), cancelled))
        return;
    const double seconds = plan.durationMs() <= 3500 ? plan.durationMs() / 1000. : 2.;
    const double motion = motionRatio(reference, seconds * plan.source.fps, cancelled);
    auto best = evaluate(plan, plan.edit.encoder, reference, motion, seconds, cancelled);
    if (!best.size.isValid() || cancelled)
        return;

    // Avoid promoting small originals or explicit size caps just because they're below 720p.
    const auto crop = plan.edit.crop.size();
    const bool dropped = plan.edit.shortSide < 0 && qMin(crop.width(), crop.height()) >= 720 &&
                         qMin(best.size.width(), best.size.height()) < 720;
    if (!plan.edit.autoHevc.name.isEmpty() && (dropped || best.ssimDb < 15.)) {
        const auto hevc =
            evaluate(plan, plan.edit.autoHevc, reference, motion, seconds, cancelled, &best);
        if (hevc.score > best.score) {
            plan.edit.encoder = plan.edit.autoHevc;
            plan.edit.cpuFallback = {};
            best = hevc;
        }
    }
    plan.output = best.size;
    plan.outputFps = best.fps;
    plan.useQualityPass =
        best.size == scaledDimensions(crop, 0) && best.fps == 0 && best.bps < plan.videoBps * 0.80;
}
