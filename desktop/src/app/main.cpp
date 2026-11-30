#include "app/window_group.hpp"

#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>

using namespace bacuri::vms::client;

int main(int argc, char* argv[])
{
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QGuiApplication app(argc, argv);
    app.setOrganizationName("bacuri.vms");
    app.setApplicationName("bacuri-vms-client");
    app.setApplicationDisplayName("Bacuri VMS");
    app.setWindowIcon(QIcon(":/design/brand/mark.svg"));
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({
        {"site", "HTTPS origin of the site.", "url"},
        {"ca", "Certificates trusted for the site.", "file"},
        {"browser", "Command that opens site links in the system browser.", "command"},
        {"export", "Open a local export package without connecting to a server.", "file"},
        {"export-key", "Trusted site key for the local export package.", "file"},
    });
    parser.process(app);
#ifdef BACURI_COMPONENT_CATALOG
    constexpr bool catalog = true;
#else
    constexpr bool catalog = false;
#endif
    WindowGroup windows({QUrl(parser.value("site")), parser.value("ca"), parser.value("browser")}, catalog);
    app.setQuitOnLastWindowClosed(false);
    QObject::connect(&app, &QGuiApplication::lastWindowClosed, &windows, &WindowGroup::finish);
    auto local = [&](const QString& option) {
        return parser.isSet(option) ? QUrl::fromLocalFile(QFileInfo(parser.value(option)).absoluteFilePath())
                                    : QUrl{};
    };
    const bool offline = parser.isSet("export") || parser.isSet("export-key");
    if (!(offline ? windows.openExport(local("export"), local("export-key")) : windows.open()))
        return 1;
    return app.exec();
}
