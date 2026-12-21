// SPDX-License-Identifier: GPL-3.0-or-later

#include "editor.h"
#include "preferences.h"
#include "quick.h"
#include <QApplication>
#include <QFileDialog>
#include <QMessageBox>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("shrimp");
    app.setDesktopFileName(SHRIMP_DESKTOP_ID);
    app.setApplicationDisplayName("Shrimp");
    app.setWindowIcon(QIcon::fromTheme(SHRIMP_DESKTOP_ID, QIcon(":/assets/shrimp.svg")));

    const auto args = app.arguments();
    const bool last = args.size() == 3 && args[1] == "--last";
    const bool convert = args.size() == 3 && args[1] == "--convert";
    const bool anonymize = args.size() == 3 && args[1] == "--anonymize";
    const bool compress = args.size() == 4 && args[1] == "--compress" &&
                          QStringList{"auto", "8", "10", "16", "25"}.contains(args[2]);
    const QString path =
        args.size() > 1 ? args.last() : QFileDialog::getOpenFileName(nullptr, "Choose a video");
    if (path.isEmpty())
        return 0;
    const QFileInfo file(path);
    if ((!last && !convert && !compress && !anonymize && args.size() > 2) || !file.isFile() ||
        !file.isReadable()) {
        QMessageBox::warning(nullptr, "Shrimp", "Select one readable local video file.");
        return 1;
    }
    QProcess probe;
    probe.start("ffprobe", probeArguments(file.absoluteFilePath()));
    if (!probe.waitForFinished(10000) || probe.exitCode() != 0) {
        probe.kill();
        probe.waitForFinished();
        QMessageBox::warning(nullptr, "Shrimp",
                             "Could not read this video. Check the file and your FFmpeg installation.");
        return 1;
    }
    auto source = parseProbe(file.absoluteFilePath(), probe.readAllStandardOutput());
    if (!source.durationMs) {
        QMessageBox::warning(nullptr, "Shrimp", "No supported video with a known duration was found.");
        return 1;
    }
    if (anonymize)
        return runAnonymize(source);
    if (compress)
        return runQuick(source, compressionPreset(args[2]), false);
    if (convert || last) {
        const auto preset = readPreset();
        if (convert || !preset.codec.isEmpty())
            return runQuick(source, preset, convert);
    }
    Editor window(source);
    window.show();
    return app.exec();
}
