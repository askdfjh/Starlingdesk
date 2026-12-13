#include "MainWindow.h"
#include "ThemeManager.h"

#include "LogRotate.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QMutex>
#include <QStandardPaths>
#include <QSysInfo>
#include <QSystemTrayIcon>
#include <QTextStream>

#include <cstdio>

#ifdef Q_OS_WIN
// GUI 子系统入口（-mwindows）。自己提供 WinMain 而不是链 Qt6EntryPoint，
// 后者在新版 mingw 下会带出 __imp___argc 未解引用问题。
#include <windows.h>
extern "C" {
extern int __argc;
extern char **__argv;
}
// Qt 会把用户入口 main 重命名为 qMain，由平台入口层转发
extern int qMain(int argc, char **argv);
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    return qMain(__argc, __argv);
}
#endif

namespace {

// 崩在窗口出现之前也能留下证据：日志写文件，同时打到 stderr
void logToFile(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    static QMutex lock;
    static QFile file;
    static constexpr qint64 kMaxLog = 5 * 1024 * 1024;
    QMutexLocker guard(&lock);

    if (!file.isOpen()) {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        QDir().mkpath(dir);
        const QString path = dir + QStringLiteral("/starlingdesk.log");
        rotateIfLarge(path, kMaxLog);
        file.setFileName(path);
        file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    }

    const char *level = "info";
    switch (type) {
    case QtDebugMsg: level = "debug"; break;
    case QtWarningMsg: level = "warn"; break;
    case QtCriticalMsg: level = "error"; break;
    case QtFatalMsg: level = "FATAL"; break;
    default: break;
    }

    if (file.isOpen()) {
        QTextStream out(&file);
        out << QDateTime::currentDateTime().toString(Qt::ISODate) << ' ' << level << ' '
            << msg << '\n';
        out.flush();
        if (file.size() >= kMaxLog) {
            const QString path = file.fileName();
            file.close();
            rotateIfLarge(path, kMaxLog);
            file.setFileName(path);
            file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
        }
    }
    std::fprintf(stderr, "[%s] %s\n", level, qPrintable(msg));
    std::fflush(stderr);
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication::setOrganizationName(QStringLiteral("Starlingdesk"));
    QCoreApplication::setApplicationName(QStringLiteral("Starlingdesk"));
    qInstallMessageHandler(logToFile);
    qInfo().noquote() << "启动 Starlingdesk" << QSysInfo::prettyProductName();

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    // 有托盘时关窗口只收进托盘，被控端继续跑
    if (QSystemTrayIcon::isSystemTrayAvailable())
        app.setQuitOnLastWindowClosed(false);
    app.setApplicationName(QStringLiteral("Starlingdesk"));
#ifndef Q_OS_MACOS
    QIcon appIcon = QIcon::fromTheme(QStringLiteral("starlingdesk"));
    if (appIcon.isNull())
        appIcon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.png"));
    if (appIcon.isNull())
        appIcon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.ico"));
    if (!appIcon.isNull())
        app.setWindowIcon(appIcon);
#endif
    ThemeManager::instance().init();
    qInfo().noquote() << "程序目录" << QCoreApplication::applicationDirPath() << "平台插件"
                      << app.platformName() << "Qt" << qVersion();

    MainWindow window;
    window.show();
    ThemeManager::instance().applyToWindow(&window);
    qInfo() << "主窗口已显示";
    return app.exec();
}
