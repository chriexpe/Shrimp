// SPDX-License-Identifier: GPL-3.0-or-later

#include "privacy.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>

QString randomDestination(const QDir &dir, Format format) {
    constexpr char letters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (;;) {
        QString name;
        for (int i = 0; i < 15; ++i)
            name += letters[QRandomGenerator::system()->bounded(int(sizeof(letters) - 1))];
        const auto path = dir.absoluteFilePath(name + "." + extension(format));
        if (!QFileInfo::exists(path) && !QFileInfo(path).isSymLink())
            return path;
    }
}

Plan anonymizePlan(const Source &source) {
    // No encoder discovery or transcode fallback, including for HDR and unusual codecs.
    Plan plan;
    plan.source = source;
    plan.output = source.size;
    plan.remux = true;
    plan.metadataOnly = true;
    plan.edit.anonymize = true;
    plan.edit.endMs = source.durationMs;
    plan.edit.crop = QRect(QPoint(), source.size);
    if (source.container.split(',').contains("mp4"))
        plan.edit.format = Format::Mp4;
    else if (source.container.contains("webm") && QFileInfo(source.path).suffix().toLower() == "webm")
        plan.edit.format = Format::WebM;
    else
        plan.edit.format = Format::Mkv;
    return plan;
}

// Check the tags ffprobe exposes, not opaque payloads inside the compressed media.
static bool allowedTags(const QJsonObject &object, bool stream) {
    if (!object.contains("tags"))
        return true;
    if (!object["tags"].isObject())
        return false;
    const auto tags = object["tags"].toObject();
    static const QRegularExpression duration(R"(^\d+:\d{2}:\d{2}\.\d+$)");
    static const QRegularExpression brands(R"(^(?:[a-zA-Z0-9 ]{4}){1,16}$)");
    for (auto it = tags.begin(); it != tags.end(); ++it) {
        const auto key = it.key().toLower();
        const auto value = it.value().toString();
        if (!stream) {
            bool numeric = false;
            if (key == "minor_version")
                value.toUInt(&numeric);
            if (numeric ||
                (key == "major_brand" && value.size() == 4 && brands.match(value).hasMatch()) ||
                (key == "compatible_brands" && brands.match(value).hasMatch()) ||
                (key == "encoder" && value == "Lavf"))
                continue;
        } else {
            if ((key == "language" && value == "und") ||
                (key == "vendor_id" && value == "[0][0][0][0]") ||
                (key == "handler_name" && (value == "VideoHandler" || value == "SoundHandler")) ||
                (key == "duration" && duration.match(value).hasMatch()))
                continue;
        }
        return false;
    }
    return true;
}

bool cleanMetadata(const QByteArray &probe) {
    const auto root = QJsonDocument::fromJson(probe).object();
    if (!root["format"].isObject() || !allowedTags(root["format"].toObject(), false) ||
        !root["chapters"].isArray() || !root["chapters"].toArray().isEmpty())
        return false;
    bool video = false;
    for (const auto &item : root["streams"].toArray()) {
        const auto stream = item.toObject();
        const auto type = stream["codec_type"].toString();
        if ((type != "video" && type != "audio") || !allowedTags(stream, true) ||
            stream["disposition"].toObject()["attached_pic"].toInt())
            return false;
        video |= type == "video";
    }
    return video;
}
