// omaport — a native file-transfer client for Omarchy. Qt Quick (QML) UI,
// rclone as the transfer engine.

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "backend.h"

int main(int argc, char *argv[]) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("omaport");
    app.setApplicationVersion(QStringLiteral("0.2.0"));

    // Associates the window with omaport.desktop so the compositor (Wayland
    // app_id = this name) and taskbars pick up our installed icon.
    app.setDesktopFileName("omaport");
    app.setWindowIcon(QIcon::fromTheme("omaport"));

    // Modern, themeable controls. Must be set before any QML type registers.
    QQuickStyle::setStyle("Material");

    // `xdg-open sftp://me@host/srv` reaches us here, because omaport.desktop
    // registers the scheme handlers. One positional argument, nothing else:
    // the app has no other command line to speak of.
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Native file-transfer client for Omarchy."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("url"),
                                 QStringLiteral("A remote to open, e.g. "
                                                "sftp://user@host/path."));
    parser.process(app);

    Backend backend(&app);

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("backend", &backend);

    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return -1;

    // After the window exists, so a URL that cannot be opened has an error bar
    // to complain in.
    const QStringList positional = parser.positionalArguments();
    if (!positional.isEmpty())
        backend.openUrl(positional.first());

    return app.exec();
}
