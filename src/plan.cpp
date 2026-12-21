// SPDX-License-Identifier: GPL-3.0-or-later

#include "plan.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>
#include <limits>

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

static const QStringList localInput{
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
    double seconds = root["format"].toObject()["duration"].toString().toDouble();
    for (const auto &item : root["streams"].toArray()) {
        const auto stream = item.toObject();
        const auto kind = stream["codec_type"].toString();
        if (kind == "audio" && source.audio.isEmpty())
            source.audio = stream["codec_name"].toString();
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
        source.fps = ratio(stream["avg_frame_rate"].toString(), '/');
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

// Papo's size budget, resolution ladder and audio-aware correction, adapted
// from DeepShrink (Alexander Pervushen, see LICENSE-deepshrink-MIT.txt).
static int automaticSide(QSize size, double fps, int bps) {
    constexpr std::pair<int, int> ladder[] = {{1080, 2500000}, {720, 1200000}, {480, 600000},
                                              {360, 350000},   {240, 200000},  {144, 100000}};
    const int small = qMin(size.width(), size.height());
    const double aspect = double(qMax(size.width(), size.height())) / small;
    const double factor = aspect * 9 / 16 * (1 + qMax(0., fps - 30) / 60);
    for (auto [side, minimum] : ladder) {
        if (side > small && side != 144)
            continue;
        if (minimum * factor * std::pow(double(small) / side, 2) <= bps)
            return small;
        if (minimum * factor <= bps)
            return qMin(small, side);
    }
    return qMin(144, small);
}

bool Plan::fitAgain(qint64 measuredBytes) {
    const double audioBytes = double(audioBps) * durationMs() / 8000;
    if (measuredBytes <= edit.limit || audioBytes >= edit.limit)
        return false;
    const int corrected =
        int(videoBps * 0.97 * (edit.limit - audioBytes) / (measuredBytes - audioBytes));
    if (corrected < 60000 || corrected >= videoBps)
        return false;
    videoBps = corrected;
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
    const bool compatible =
        source.video == encoder.codec && (!sound || source.audio == (web ? "opus" : "aac"));
    const int small = qMin(size.width(), size.height());
    if (edit.fps >= source.fps && source.fps > 0)
        plan.edit.fps = 0;
    plan.remux =
        compatible && !plan.edit.fps && edit.crop == full && plan.durationMs() == source.durationMs &&
        (edit.shortSide <= 0 || edit.shortSide >= small) && (!edit.limit || source.bytes <= edit.limit);
    if (plan.remux) {
        plan.output = size;
        return plan;
    }
    if (source.hdr) {
        plan.error = "HDR encoding needs tone mapping. Choose an unedited, compatible copy.";
        return plan;
    }
    int side = edit.shortSide;
    plan.audioBps = sound ? 128000 : 0;
    if (edit.limit) {
        const double available = edit.limit * 8000.0 * 0.98 / plan.durationMs();
        if (sound && available < 600000)
            plan.audioBps = available < 300000 ? 48000 : 80000;
        if (available - plan.audioBps < 60000) {
            plan.error = "Increase the size limit, shorten the clip or remove audio.";
            return plan;
        }
        plan.videoBps = int(qMin(available - plan.audioBps, 100000000.));
        if (side == -1)
            side = automaticSide(size, plan.edit.fps ? plan.edit.fps : source.fps, plan.videoBps);
    }
    const double scale = side > 0 ? qMin(1., double(side) / small) : 1.;
    const auto even = [scale](int pixels) {
        return qBound(2, qRound(pixels * scale / 2) * 2, pixels & ~1);
    };
    plan.output = {even(size.width()), even(size.height())};
    return plan;
}

static QString dimensions(QSize size) {
    return QString("%1:%2").arg(size.width()).arg(size.height());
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
    args << "-map" << "0:V:0" << "-map_metadata" << "-1" << "-map_chapters" << "-1";
    if (pass != Pass::Analysis && !e.mute && !p.source.audio.isEmpty())
        args << "-map" << "0:a:0";
    if (p.remux) {
        args << "-c" << "copy";
    } else {
        QStringList filters;
        if (e.fps)
            filters << QString("fps=%1").arg(e.fps);
        if (p.source.anamorphic)
            filters << "scale=" + dimensions(p.source.size);
        if (e.crop.size() != p.source.size)
            filters << QString("crop=%1:%2:%3:exact=1")
                           .arg(dimensions(e.crop.size()))
                           .arg(e.crop.x())
                           .arg(e.crop.y());
        if (p.output != e.crop.size())
            filters << "scale=" + dimensions(p.output);
        filters << "setsar=1";
        e.encoder.prepareFrames(filters);
        args << "-vf" << filters.join(',');
        args += e.encoder.videoOptions(pass == Pass::Quality ? 0 : p.videoBps);
        if (pass == Pass::Analysis || pass == Pass::Final)
            args << "-pass" << (pass == Pass::Analysis ? "1" : "2") << "-passlogfile" << "analysis";
        if (pass == Pass::Analysis)
            return args << "-an" << "-f" << "null" << "-";
        if (p.audioBps)
            args << "-c:a" << (web ? "libopus" : "aac") << "-ac" << "2"
                 << "-b:a" << QString::number(p.audioBps);
    }
    if (e.format == Format::Mp4)
        args << "-movflags" << "+faststart";
    return args << output;
}
