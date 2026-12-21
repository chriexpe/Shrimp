// SPDX-License-Identifier: GPL-3.0-or-later

#include <KFileItemActions>
#include <KFileItemListProperties>
#include <QApplication>
#include <QMenu>
#include <QStandardPaths>

static bool containsAction(QMenu &menu) {
    for (const auto action : menu.actions()) {
        if (action->text() == "Shrimp" && action->menu()) {
            if (action->menu()->isEmpty())
                return false;
            for (const auto item : {action, action->menu()->actions().first()}) {
                const auto icon = item->icon();
                if (icon.name() != "shrimp" || icon.pixmap(16).isNull() || icon.pixmap(22).isNull() ||
                    icon.pixmap(64).isNull()) {
                    qCritical() << "Missing Shrimp icon for" << item->text() << icon.name();
                    return false;
                }
            }
            QStringList names;
            for (const auto item : action->menu()->actions())
                names << (item->isSeparator() ? "-" : item->text().remove('&'));
            fprintf(stderr, "%s\n", qPrintable(names.join(" | ")));
            return names == QStringList{"Compress or Edit Video…",
                                        "Export with Last Settings",
                                        "Convert…",
                                        "Anonymize Video",
                                        "-",
                                        "Compress (No Size Limit)",
                                        "Compress to 8 MB",
                                        "Compress to 16 MB",
                                        "Compress to 25 MB"};
        }
        if (action->menu() && containsAction(*action->menu()))
            return true;
    }
    return false;
}

static bool offered(KFileItemList items) {
    KFileItemActions actions;
    actions.setItemListProperties(KFileItemListProperties(items));
    QMenu menu;
    actions.addActionsTo(&menu, KFileItemActions::MenuActionSource::Services);
    return containsAction(menu);
}

int main(int argc, char **argv) {
    qputenv("LANGUAGE", "en");
    QLocale::setDefault(QLocale::English);
    QApplication app(argc, argv);
    // The offscreen platform has no system icon search path.
    QIcon::setThemeSearchPaths(QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, "icons",
                                                         QStandardPaths::LocateDirectory));
    QIcon::setThemeName("hicolor");
    KFileItem movie(QUrl::fromLocalFile("/tmp/test.mp4"), "video/mp4", S_IFREG);
    KFileItem web(QUrl::fromLocalFile("/tmp/test.webm"), "video/webm", S_IFREG);
    KFileItem text(QUrl::fromLocalFile("/tmp/test.txt"), "text/plain", S_IFREG);
    KFileItem remote(QUrl("https://example.invalid/movie.mp4"), "video/mp4", S_IFREG);
    if (!offered({movie}) || !offered({web})) {
        qCritical() << "Missing local video action";
        return 1;
    }
    if (offered({movie, web}) || offered({text}) || offered({remote})) {
        qCritical() << "Unexpected service menu action";
        return 1;
    }
}
