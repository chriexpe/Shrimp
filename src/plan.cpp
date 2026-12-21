// SPDX-License-Identifier: GPL-3.0-or-later

#include "plan.h"

#include "auto_plan.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <cmath>
#include <limits>

QDir Source::outputDirectory() const {
    // A file forwarded through the document portal does not grant its parent directory.
    const auto parent = QFileInfo(path).absoluteDir();
    if (qEnvironmentVariableIsSet("FLATPAK_ID")) {
        const auto docs = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/doc/";
        if (parent.path().startsWith(docs) || !QFileInfo(parent.path()).isWritable())
            return QDir(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
    }
    return parent;
}

QString extension(Format format) {
    switch (format) {
    case Format::Mp4:
        return "mp4";
    case Format::WebM:
        return "webm";
    case Format::Mkv:
        return "mkv";
    }
    return {};
}

const QStringList localInput{
    "-protocol_whitelist", "file", "-format_whitelist",
    "mov,matroska,avi,mpeg,mpegts,flv,asf,ogg,webm,m4v,h264,hevc,3gp,rm,dv,mxf"};

QStringList thumbnailArguments(const QString &path, int ms) {
    return QStringList{"-nostdin", "-v", "error", "-threads", "2", "-filter_threads", "1"} + localInput +
           QStringList{"-ss",       QString::number(ms) + "ms",
                       "-i",        path,
                       "-map",      "0:V:0",
                       "-frames:v", "1",
                       "-vf",       "scale=240:240:force_original_aspect_ratio=decrease",
                       "-threads",  "1",
                       "-c:v",      "png",
                       "-f",        "image2pipe",
                       "pipe:1"};
}

QStringList probeArguments(const QString &path) {
    return QStringList{"-v", "error"} + localInput +
           QStringList{"-show_streams", "-show_format", "-of", "json", "-i", path};
}

static double ratio(const QString &value, QChar separator) {
    const auto parts = value.split(separator);
    if (parts.size() != 2 || parts[1].toDouble() <= 0)
        return 0;
    const double result = parts[0].toDouble() / parts[1].toDouble();
    return std::isfinite(result) && result > 0 ? result : 0;
}

Source parseProbe(const QString &path, const QByteArray &json) {
    const auto root = QJsonDocument::fromJson(json).object();
    Source source;
    source.path = path;
    source.bytes = QFileInfo(path).size();
    source.container = root["format"].toObject()["format_name"].toString();
    double seconds = root["format"].toObject()["duration"].toString().toDouble();
    for (const auto &item : root["streams"].toArray()) {
        const auto stream = item.toObject();
        const auto kind = stream["codec_type"].toString();
        if (kind == "audio" && source.audio.isEmpty()) {
            source.audio = stream["codec_name"].toString();
            source.audioChannels = stream["channels"].toInt();
            source.audioBps = stream["bit_rate"].toString().toInt();
        }
        if (kind != "video" || !source.video.isEmpty() ||
            stream["disposition"].toObject()["attached_pic"].toInt())
            continue;
        source.video = stream["codec_name"].toString();
        const auto transfer = stream["color_transfer"].toString();
        source.hdr = transfer == "smpte2084" || transfer == "arib-std-b67";
        int width = stream["width"].toInt(), height = stream["height"].toInt();
        double sar = ratio(stream["sample_aspect_ratio"].toString(), ':');
        if (sar > 0 && sar != 1) {
            source.anamorphic = true;
            if (width * sar > 32768)
                return {};
            width = qRound(width * sar);
        }
        source.size = {width, height};
        for (const auto &side : stream["side_data_list"].toArray()) {
            int rotation = side.toObject()["rotation"].toInt();
            if (rotation % 90)
                return {};
            if (rotation % 180)
                source.size.transpose();
        }
        const double avgFps = ratio(stream["avg_frame_rate"].toString(), '/');
        const double rFps = ratio(stream["r_frame_rate"].toString(), '/');
        // A rounded container duration can report 59.9999985 for a 60 fps recording.
        source.fps = avgFps > 0 && (!rFps || std::abs(avgFps - rFps) > 0.0001) ? avgFps : rFps;
        source.vfr = (avgFps > 0 && rFps > 0 && std::abs(rFps - avgFps) / avgFps > 0.05);
        if (seconds <= 0)
            seconds = stream["duration"].toString().toDouble();
    }
    if (seconds > 0 && seconds * 1000 <= std::numeric_limits<int>::max())
        source.durationMs = qRound(seconds * 1000);
    if (source.video.isEmpty() || source.size.width() < 2 || source.size.height() < 2 ||
        source.size.width() > 32768 || source.size.height() > 32768)
        return {};
    return source;
}

namespace {

bool supportsAudio(const QString &codec, const Edit &edit) {
    if (edit.legacy)
        return codec == "aac";
    if (codec == "opus" || (codec == "vorbis" && edit.format != Format::Mp4))
        return true;
    if (edit.format == Format::WebM)
        return false;
    if (codec == "aac")
        return true;
    return edit.preserveAudio &&
           (edit.format == Format::Mkv || QStringList{"mp3", "ac3", "eac3", "alac"}.contains(codec));
}

struct AudioAllocation {
    int bps = 0;
    int channels = 0;
};

AudioAllocation allocateAudio(double totalBps, bool opus, int srcChannels, int srcBps) {
    const int baseCh = srcChannels > 0 ? qMin(srcChannels, 2) : 2;
    int tier = opus ? 96000 : 128000;
    const int floorBps = opus ? 24000 : 32000;
    const int monoCut = opus ? 32000 : 48000;
    if (opus) {
        if (totalBps < 160000)
            tier = 24000;
        else if (totalBps < 350000)
            tier = 48000;
        else if (totalBps < 800000)
            tier = 64000;
    } else {
        if (totalBps < 250000)
            tier = 48000;
        else if (totalBps < 500000)
            tier = 64000;
        else if (totalBps < 1200000)
            tier = 96000;
    }
    int bps = int(qMin(double(tier), totalBps * 0.18));
    if (srcBps > 0)
        bps = qMin(bps, srcBps);
    bps = qMax(floorBps, (bps / 8000) * 8000);
    return {bps, bps <= monoCut ? 1 : baseCh};
}

double overheadBytes(double seconds, double fps, bool audio) {
    // Packet tables and a fixed allowance for headers.
    return 16384 + 16 * seconds * (qMax(fps, 24.) + (audio ? 47 : 0));
}

} // namespace

bool Plan::fitAgain(qint64 measuredBytes, qint64 videoPacketBytes) {
    if (measuredBytes <= edit.limit || durationMs() <= 0)
        return false;
    const double durS = durationMs() / 1000.0;
    const qint64 safety = qMax<qint64>(16384, qint64(edit.limit * 0.015));

    qint64 observedOther = 0;
    qint64 observedVideo = videoPacketBytes;
    if (observedVideo > 0 && observedVideo < measuredBytes) {
        observedOther = measuredBytes - observedVideo;
    } else {
        // Fallback when packet inspection wasn't supplied: packet-aware overhead + audio.
        const double fps = outputFps > 0 ? double(outputFps) : qMax(source.fps, 24.0);
        const qint64 estOverhead = qint64(overheadBytes(durS, fps, audioBps > 0));
        observedOther = qint64(double(audioBps) * durS / 8.0) + estOverhead;
        observedVideo = qMax<qint64>(1, measuredBytes - observedOther);
    }

    const qint64 allowedVideo = edit.limit - observedOther - safety;
    if (allowedVideo <= 0)
        return false;

    const double realizedBps = (double(observedVideo) * 8.0) / durS;
    const double drift = qMax(1.0, realizedBps / qMax(1, videoBps));
    const double nextBps = ((double(allowedVideo) * 8.0) / durS) / drift;
    if (nextBps < 60000 || nextBps >= videoBps)
        return false;
    videoBps = int(nextBps);
    return true;
}

Plan planExport(const Source &source, Edit edit) {
    Plan plan;
    plan.source = source;
    plan.edit = edit;
    if (edit.startMs < 0 || edit.endMs > source.durationMs || plan.durationMs() < 100) {
        plan.error = "Keep at least 0.1 seconds of video.";
        return plan;
    }
    const QRect full(QPoint(), source.size);
    const auto size = edit.crop.size();
    if (!full.contains(edit.crop) || size.width() < 2 || size.height() < 2) {
        plan.error = "Select a larger crop.";
        return plan;
    }
    const bool web = edit.format == Format::WebM;
    auto &encoder = plan.edit.encoder;
    if (encoder.name.isEmpty())
        encoder = web ? Encoder{"vp9", "libvpx-vp9", {}, {Format::WebM, Format::Mkv}}
                      : Encoder{"h264", "libx264", {}, {Format::Mp4, Format::Mkv}};
    if (!encoder.formats.contains(edit.format)) {
        plan.error = "Select a compatible video codec for this format.";
        return plan;
    }
    const bool sound = !edit.mute && !source.audio.isEmpty();
    const bool compatibleAudio = source.audio == (web ? "opus" : "aac");
    const bool canCopyAudio = supportsAudio(source.audio, edit);
    const bool compatible = source.video == encoder.codec &&
                            (!sound || compatibleAudio || (edit.preserveAudio && canCopyAudio));
    const int small = qMin(size.width(), size.height());
    if (edit.fps > 0 && (source.fps <= 0 || edit.fps < source.fps))
        plan.outputFps = edit.fps;
    plan.remux = !edit.qualityCompression && compatible && !plan.outputFps && edit.crop == full &&
                 plan.durationMs() == source.durationMs &&
                 (edit.shortSide <= 0 || edit.shortSide >= small) &&
                 (!edit.limit || source.bytes <= edit.limit);
    if (plan.remux) {
        plan.output = size;
        return plan;
    }
    if (source.hdr) {
        plan.error = "HDR encoding needs tone mapping. Choose an unedited, compatible copy.";
        return plan;
    }

    int side = edit.shortSide;
    plan.audioChannels = sound ? (source.audioChannels > 0 ? qMin(source.audioChannels, 2) : 2) : 0;
    plan.copyAudio = (edit.preserveAudio || (edit.qualityCompression && !edit.limit)) && sound &&
                     canCopyAudio && plan.durationMs() == source.durationMs;
    plan.audioBps = sound && !plan.copyAudio ? (web ? 96000 : 128000) : 0;
    if (edit.limit) {
        const double durS = plan.durationMs() / 1000.0;
        const double srcFps = source.fps > 0 ? source.fps : 30.0;
        double fps = plan.outputFps ? plan.outputFps : srcFps;
        const double rcMargin = durS < 5.0 ? 0.955 : 0.985;
        const auto videoBudget = [&](double rate) {
            const double usable = edit.limit * rcMargin - overheadBytes(durS, rate, sound);
            const double total = qMax(0., usable * 8. / durS);
            if (plan.copyAudio) {
                // Reserve the source stream rate. Retries use the actual muxed remainder.
                plan.audioBps = source.audioBps > 0 ? source.audioBps : 128000;
                plan.audioChannels = source.audioChannels;
            } else if (sound) {
                const auto audio = allocateAudio(total, web, source.audioChannels, source.audioBps);
                plan.audioBps = audio.bps;
                plan.audioChannels = audio.channels;
            }
            return total - plan.audioBps;
        };
        double available = videoBudget(fps);
        // On a tight budget protect 720p detail (or the requested dimensions) before
        // spending bits on high frame rates. Apply even if sampling is unavailable.
        const auto detail = scaledDimensions(size, side < 0 ? 720 : side);
        if (edit.fps < 0 && !source.vfr && srcFps >= 47.9 &&
            available < comfortableBps(detail, fps, encoder.codec)) {
            fps = plan.outputFps = srcFps / std::ceil(srcFps / 30.1);
            available = videoBudget(fps);
        }
        if (available < 60000) {
            plan.error = "Increase the size limit, shorten the clip or remove audio.";
            return plan;
        }
        plan.videoBps = int(qMin(available, 100000000.0));
        if (side == -1)
            side = priorShortSide(size, fps, plan.videoBps, encoder.codec);
        // Avoid trial encodes for clearly generous budgets or fully manual jobs.
        plan.useQualityPass = (side == 0 || side >= small) && !plan.outputFps &&
                              plan.videoBps >= 1.5 * comfortableBps(size, fps, encoder.codec);
        plan.sample =
            edit.priority != Priority::Speed && !plan.useQualityPass &&
            (edit.shortSide == -1 || (edit.fps == -1 && srcFps > 35) || !edit.autoHevc.name.isEmpty());
    }
    plan.output = scaledDimensions(size, side);
    return plan;
}

static QString dimensions(QSize size) {
    return QString("%1:%2").arg(size.width()).arg(size.height());
}

QString cadenceFilter(const Plan &plan, double fps) {
    if (!fps)
        return {};
    // Round timestamp jitter to source frame boundaries before taking every nth
    // frame. Otherwise rounding around a half-frame can pick two adjacent frames.
    const auto rate = QString("fps=%1").arg(fps, 0, 'g', 12);
    if (plan.edit.fps < 0 && !plan.source.vfr && plan.source.fps > 0)
        return QString("settb=1/%1,").arg(plan.source.fps, 0, 'g', 12) + rate;
    return rate;
}

QStringList frameFilters(const Plan &p, QSize output) {
    const auto &e = p.edit;
    QStringList filters;
    if (p.source.anamorphic)
        filters << "scale=" + dimensions(p.source.size);
    if (e.crop.size() != p.source.size)
        filters << QString("crop=%1:%2:%3:exact=1")
                       .arg(dimensions(e.crop.size()))
                       .arg(e.crop.x())
                       .arg(e.crop.y());
    if (output != e.crop.size())
        filters << "scale=" + dimensions(output) + ":flags=lanczos";
    filters << "setsar=1";
    return filters;
}

QStringList encodeArguments(const Plan &p, Pass pass, const QString &output) {
    const auto &e = p.edit;
    const bool web = e.format == Format::WebM;
    QStringList args{"-hide_banner", "-nostdin", "-v", "error",    "-xerror", "-nostats",
                     "-progress",    "pipe:1",   "-y", "-threads", "4"};
    // VP9 may emit only statistics on the analysis pass.
    if (pass != Pass::Analysis)
        args << "-abort_on" << "empty_output_stream";
    if (!p.remux)
        args += e.encoder.deviceOptions();
    args += localInput;
    if (e.startMs)
        args << "-ss" << QString::number(e.startMs) + "ms";
    args << "-i" << p.source.path;
    if (e.endMs < p.source.durationMs)
        args << "-t" << QString::number(p.durationMs()) + "ms";
    args << "-map_metadata" << "-1" << "-map_chapters" << "-1";
    args << "-map" << (p.metadataOnly ? "0:V" : "0:V:0");
    if (p.metadataOnly)
        args << "-map" << "0:a?";
    else if (pass != Pass::Analysis && !e.mute && !p.source.audio.isEmpty())
        args << "-map" << "0:a:0";
    if (p.remux) {
        args << "-c" << "copy";
    } else {
        QStringList filters;
        if (p.outputFps)
            filters << cadenceFilter(p, p.outputFps);
        filters += frameFilters(p, p.output);
        e.encoder.prepareFrames(filters);
        args << "-vf" << filters.join(',');
        if (e.qualityCompression && !p.outputFps)
            args << "-fps_mode" << "passthrough";
        else if (p.source.vfr && !p.outputFps)
            args << "-fps_mode" << "vfr";
        args +=
            e.encoder.videoOptions(pass == Pass::Quality ? 0 : p.videoBps, pass, e.format, e.priority);
        if (pass == Pass::Analysis)
            return args << "-an" << "-f" << "null" << "-";
        if (p.copyAudio)
            args << "-c:a" << "copy";
        else if (p.audioBps)
            args << "-c:a" << (web ? "libopus" : "aac") << "-ac"
                 << QString::number(qMax(1, p.audioChannels)) << "-ar"
                 << (p.audioBps <= 32000 && !web ? "24000" : "48000") << "-b:a"
                 << QString::number(p.audioBps);
    }
    if (e.anonymize) {
        // Suppress inherited track tags and FFmpeg's versioned muxer/encoder labels.
        args << "-map_metadata:s" << "-1" << "-fflags" << "+bitexact" << "-metadata"
             << "encoder=" << "-metadata:s" << "encoder=";
    }
    if (e.format == Format::Mp4)
        args << "-movflags" << "+faststart";
    return args << output;
}
