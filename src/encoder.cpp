// SPDX-License-Identifier: GPL-3.0-or-later

#include "encoder.h"
#include "encoder_cache.h"
#include <QDir>
#include <QMap>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>

QString Encoder::codecLabel() const {
    static const QMap<QString, QString> labels{
        {"h264", "H.264"}, {"hevc", "H.265"}, {"vvc", "H.266"}, {"av1", "AV1"}, {"vp9", "VP9"}};
    return labels.value(codec, codec);
}

QString Encoder::label() const {
    return codecLabel() + (hardware() ? " · GPU" : " · CPU");
}

QStringList Encoder::deviceOptions() const {
    if (name.endsWith("_vaapi"))
        return {"-vaapi_device", device};
    return {};
}

void Encoder::prepareFrames(QStringList &filters) const {
    if (name.endsWith("_vaapi"))
        filters << "format=nv12" << "hwupload";
}

QStringList Encoder::videoOptions(int bps, Pass pass, Format format, Priority priority) const {
    const bool fast = priority == Priority::Speed;
    const bool quality = priority == Priority::Quality;
    QStringList args{"-threads", "6", "-c:v", name};
    if (!hardware()) {
        // Keep the pixel format identical for both passes and any bitrate retries.
        const bool tenBit = name == "libvvenc" || name == "libx265" || name == "libsvtav1";
        args << "-pix_fmt" << (tenBit ? "yuv420p10le" : "yuv420p");
    }
    if (codec == "hevc" && format == Format::Mp4)
        args << "-tag:v" << "hvc1";

    if (name == "libx264") {
        args << "-preset" << (fast ? "veryfast" : quality ? "slow" : "medium");
    } else if (name == "libx265") {
        args << "-preset" << (fast ? "veryfast" : quality ? "slow" : "medium");
        QString params = "pools=4:log-level=error";
        if (pass == Pass::Analysis)
            params += ":pass=1:no-slow-firstpass=1:stats=analysis.log";
        else if (pass == Pass::Final)
            params += ":pass=2:stats=analysis.log";
        args << "-x265-params" << params;
    } else if (name == "libvpx-vp9" || name == "libaom-av1") {
        args << "-row-mt" << "1" << "-cpu-used"
             << (codec == "vp9" ? (fast      ? "5"
                                   : quality ? "2"
                                             : "4")
                                : (fast      ? "8"
                                   : quality ? "4"
                                             : "6"));
    } else if (name == "libsvtav1") {
        args << "-preset" << (fast ? "10" : quality ? "6" : "8");
        if (bps > 0) {
            // SVT-AV1 4.x rejects -b:v with -maxrate; CRF + mbr caps bitrate across versions.
            const int mbrKbps = qMax(60, int(bps * 0.86 / 1000.0));
            return args << "-crf" << "26" << "-svtav1-params" << QString("lp=2:mbr=%1").arg(mbrKbps);
        }
        args << "-svtav1-params" << "lp=2";
    } else if (name == "librav1e") {
        args << "-speed" << (fast ? "10" : quality ? "6" : "8");
    } else if (name == "libvvenc") {
        args << "-preset" << (quality ? "medium" : "faster");
    } else if (name.endsWith("_nvenc")) {
        args << "-preset" << (fast ? "p3" : quality ? "p7" : "p6") << "-spatial-aq" << "1";
    }

    if (twoPass() && name != "libx265" && (pass == Pass::Analysis || pass == Pass::Final))
        args << "-pass" << (pass == Pass::Analysis ? "1" : "2") << "-passlogfile" << "analysis";
    if (bps > 0) {
        args << "-b:v" << QString::number(bps);
        if (pass == Pass::Bitrate || hardware()) {
            if (name.endsWith("_nvenc"))
                args << "-rc" << "vbr";
            args << "-maxrate" << QString::number(int(bps * 1.25)) << "-bufsize"
                 << QString::number(int(bps * 2.0));
        }
        return args;
    }
    const QString qp = quality ? "20" : "23";
    if (name.endsWith("_vaapi"))
        return args << "-rc_mode" << "CQP" << "-global_quality"
                    << (codec == "av1" ? (quality ? "84" : "100") : qp);
    if (name.endsWith("_nvenc"))
        return args << "-rc" << "vbr" << "-cq" << qp << "-b:v" << "0";
    if (name.endsWith("_qsv"))
        return args << "-global_quality" << qp;
    if (name == "libvvenc" || name == "librav1e")
        return args << "-qp" << (codec == "vvc" ? (quality ? "25" : "28") : (quality ? "68" : "80"));
    if (name == "libvpx-vp9" || name == "libaom-av1")
        args << "-b:v" << "0";
    const int crf = codec == "h264" ? 21 : codec == "hevc" ? 24 : 30;
    return args << "-crf" << QString::number(crf - (quality ? 3 : 0));
}

static bool runProbe(const QStringList &args, QByteArray *output = nullptr,
                     const QString &directory = {}) {
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start("ffmpeg", args);
    if (!process.waitForFinished(4000)) {
        process.kill();
        process.waitForFinished();
        return false;
    }
    if (output)
        *output = process.readAllStandardOutput();
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

static QList<Format> checkFormats(const Encoder &encoder, const QTemporaryDir &dir) {
    // A listed GPU encoder can fail at initialization, or have no access to its device.
    QStringList args{"-v", "error", "-nostdin", "-y"};
    args += encoder.deviceOptions();
    args << "-f" << "lavfi" << "-i" << "testsrc2=size=320x240:rate=24" << "-frames:v" << "4" << "-an";
    QStringList filters{"setsar=1"};
    encoder.prepareFrames(filters);
    args << "-vf" << filters.join(',');
    // Exercise the export rate control, including actual stats generation and consumption.
    if (encoder.twoPass()) {
        if (!runProbe(args + encoder.videoOptions(500000, Pass::Analysis, Format::Mkv) +
                          QStringList{"-f", "null", "-"},
                      nullptr, dir.path()))
            return {};
    }
    args << "-abort_on" << "empty_output_stream";
    const Pass pass = encoder.twoPass() ? Pass::Final : Pass::Bitrate;
    if (!runProbe(args + encoder.videoOptions(500000, pass, Format::Mkv) +
                      QStringList{"-f", "null", "-"},
                  nullptr, dir.path()))
        return {};
    QList<Format> formats;
    for (Format f : {Format::Mp4, Format::WebM, Format::Mkv}) {
        if (f == Format::WebM && encoder.codec != "vp9" && encoder.codec != "av1")
            continue;
        if (f == Format::Mp4 && encoder.codec == "vp9")
            continue;
        const auto path = dir.filePath("sample." + extension(f));
        if (runProbe(args + encoder.videoOptions(0, Pass::Quality, f) + QStringList{path}) &&
            QFileInfo(path).size() > 0)
            formats.append(f);
    }
    return formats;
}

static QList<Encoder> candidates() {
    const QDir dri("/dev/dri");
    const auto devices = dri.entryList({"renderD*"}, QDir::System | QDir::Readable | QDir::Writable);
    const QList<QPair<QString, QStringList>> codecs{{"h264", {"libx264"}},
                                                    {"hevc", {"libx265"}},
                                                    {"av1", {"libsvtav1", "libaom-av1", "librav1e"}},
                                                    {"vp9", {"libvpx-vp9"}},
                                                    {"vvc", {"libvvenc"}}};
    QList<Encoder> list;
    for (const auto &[codec, software] : codecs) {
        for (const auto &name : software)
            list.append({codec, name, {}, {}});
        if (codec == "vvc")
            continue;
        if (QFileInfo::exists("/dev/nvidiactl"))
            list.append({codec, codec + "_nvenc", {}, {}});
        for (const auto &device : devices)
            list.append({codec, codec + "_vaapi", dri.filePath(device), {}});
        if (!devices.isEmpty())
            list.append({codec, codec + "_qsv", {}, {}});
    }
    return list;
}

QList<Encoder> availableEncoders(bool force) {
    const auto options = candidates();
    const auto signature = EncoderCache::signature(options);
    if (!force) {
        const auto cached = EncoderCache::read(signature, options);
        if (!cached.isEmpty())
            return cached;
    }
    QByteArray listing;
    QTemporaryDir dir;
    if (!dir.isValid() || !runProbe({"-hide_banner", "-encoders"}, &listing))
        return {};
    QSet<QString> names;
    for (const auto &line : listing.split('\n')) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() > 1 && fields[0].startsWith('V'))
            names.insert(QString::fromLatin1(fields[1]));
    }

    // Offer one working CPU and one working GPU implementation per codec.
    QList<Encoder> result;
    for (auto candidate : options) {
        if (!names.contains(candidate.name))
            continue;
        if (!result.isEmpty() && result.last().codec == candidate.codec &&
            result.last().hardware() == candidate.hardware())
            continue;
        candidate.formats = checkFormats(candidate, dir);
        if (!candidate.formats.isEmpty())
            result.append(candidate);
    }
    EncoderCache::write(signature, result);
    return result;
}
