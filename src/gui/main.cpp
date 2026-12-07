#include "icons.hpp"
#include "mainwindow.hpp"
#include "theme.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QSurfaceFormat>
#include <QTimer>

#include <clocale>

int main(int argc, char* argv[]) {
#if defined(Q_OS_LINUX)
    // mpv's VA-API zero-copy interop needs EGL; Qt's xcb backend defaults to GLX.
    if (qEnvironmentVariableIsEmpty("QT_XCB_GL_INTEGRATION")) {
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
    }
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("MKV Chapter Editor"));
    QApplication::setOrganizationName(QStringLiteral("chapter-editor"));
    QApplication::setApplicationVersion(QString::fromLatin1(kAppVersion));
    QGuiApplication::setDesktopFileName(QStringLiteral("chapter-editor"));
    QApplication::setWindowIcon(appIcon());
    // Qt sets the locale from the environment; libmpv requires C number formatting.
    std::setlocale(LC_NUMERIC, "C");

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Visual Matroska chapter editor"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Video file to open."), QStringLiteral("[file]"));
    parser.process(app);

    applyDarkTheme(app);

    MainWindow window;
    window.show();
    const QStringList files = parser.positionalArguments();
    if (!files.isEmpty()) {
        const QString file = files.first();
        QTimer::singleShot(0, &window, [&window, file] { window.openFile(file); });
    }
    return app.exec();
}
