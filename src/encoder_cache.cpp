// SPDX-License-Identifier: GPL-3.0-or-later

#include "encoder_cache.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace EncoderCache {

static QString cachePath() {
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return dir.isEmpty() ? QString{} : QDir(dir).filePath("encoders.json");
}

static QString id(const Encoder &encoder) {
    return encoder.name + (encoder.device.isEmpty() ? QString{} : "@" + encoder.device);
}

QString signature(const QList<Encoder> &candidates) {
    // Metadata only. Launching ffmpeg even to print its version adds to every open.
    // Bump when the probe arguments or the stored format changes.
    constexpr int revision = 2;
    QJsonArray key{revision, QSysInfo::kernelVersion(), QSysInfo::currentCpuArchitecture()};
    auto identify = [&](const QFileInfo &file) {
        key.append(file.canonicalFilePath());
        key.append(file.size());
        key.append(file.lastModified().toMSecsSinceEpoch());
    };
    identify(QFileInfo(QStandardPaths::findExecutable("ffmpeg")));
    for (const char *name : {"LIBVA_DRIVER_NAME", "LIBVA_DRIVERS_PATH", "LD_LIBRARY_PATH",
                             "CUDA_VISIBLE_DEVICES", "DRI_PRIME"})
        key.append(qEnvironmentVariable(name));

    for (const auto &candidate : candidates)
        key.append(id(candidate));
    const QDir drm("/sys/class/drm");
    for (const auto &node : drm.entryList({"renderD*"}, QDir::Dirs)) {
        QFile info(drm.filePath(node + "/device/uevent"));
        if (info.open(QIODevice::ReadOnly))
            key.append(QString::fromLatin1(info.readAll()));
    }
    QFile nvidia("/sys/module/nvidia/version");
    if (nvidia.open(QIODevice::ReadOnly))
        key.append(QString::fromLatin1(nvidia.readAll()));

    // Track linked codec libraries and VA-API drivers on common Linux layouts.
    QStringList roots{"/usr/lib", "/usr/lib64", "/usr/local/lib"};
    for (const auto &dir : QDir("/usr/lib").entryInfoList({"*-linux-gnu"}, QDir::Dirs)) {
        roots.append(dir.absoluteFilePath());
        roots.append(dir.absoluteFilePath() + "/codecs-extra/lib");
    }
    for (auto &root : roots)
        root = QFileInfo(root).canonicalFilePath();
    roots.removeAll(QString{});
    roots.removeDuplicates();
    const QStringList libraries{"libavcodec.so.*", "libavformat.so.*", "libnvidia-encode.so.*",
                                "libx264.so.*",    "libx265.so.*",     "libSvtAv1Enc.so.*",
                                "libaom.so.*",     "libvpx.so.*",      "libvvenc.so.*",
                                "libva.so.*",      "librav1e.so.*",    "libvpl.so.*"};
    for (const auto &root : roots) {
        for (const auto &file : QDir(root).entryInfoList(libraries, QDir::Files))
            identify(file);
        for (const auto &file : QDir(root + "/dri").entryInfoList({"*_drv_video.so"}, QDir::Files))
            identify(file);
    }
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(key).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}

QList<Encoder> read(const QString &signature, const QList<Encoder> &candidates) {
    QFile file(cachePath());
    if (!file.open(QIODevice::ReadOnly) || file.size() > 65536)
        return {};
    const auto document = QJsonDocument::fromJson(file.readAll()).object();
    // Retry transient driver failures eventually, even if the system metadata stays the same.
    const auto created = document["created"].toInteger();
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (document["signature"].toString() != signature || created > now || created < now - 7 * 86400)
        return {};
    const auto supported = document["supported"].toObject();
    QList<Encoder> result;
    for (auto candidate : candidates) {
        if (!supported.contains(id(candidate)))
            continue;
        const auto formats = supported.value(id(candidate)).toArray();
        for (const auto format : {Format::Mp4, Format::WebM, Format::Mkv})
            if (formats.contains(extension(format)))
                candidate.formats.append(format);
        if (candidate.formats.isEmpty() || candidate.formats.size() != formats.size())
            return {};
        result.append(candidate);
    }
    return result.size() == supported.size() ? result : QList<Encoder>{};
}

void write(const QString &signature, const QList<Encoder> &encoders) {
    const auto path = cachePath();
    if (path.isEmpty() || encoders.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath()))
        return;
    QJsonObject supported;
    for (const auto &encoder : encoders) {
        QJsonArray formats;
        for (const auto format : encoder.formats)
            formats.append(extension(format));
        supported.insert(id(encoder), formats);
    }
    const QJsonDocument document(QJsonObject{{"signature", signature},
                                             {"created", QDateTime::currentSecsSinceEpoch()},
                                             {"supported", supported}});
    QSaveFile file(path);
    const auto bytes = document.toJson(QJsonDocument::Compact);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size())
        file.commit();
}
} // namespace EncoderCache
