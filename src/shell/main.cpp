#include "MainWindow.h"
#include "ThemeManager.h"

#include "LogRotate.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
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

    // 单实例：托盘常驻时再次双击图标只唤醒已运行窗口，避免双开抢 Sunshine 和配置目录
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dataDir);
    // 不能用 qHash：Qt 字符串哈希带进程随机种子，两次启动算出的 IPC 名会不同
    const QString ipcName = QStringLiteral("starlingdesk-ipc-")
        + QString::fromLatin1(QCryptographicHash::hash(dataDir.toUtf8(),
                                                       QCryptographicHash::Sha1)
                                  .toHex()
                                  .left(12));
    QLockFile singleLock(dataDir + QStringLiteral("/starlingdesk.lock"));
    // 保留 QLockFile 默认的 30 秒失效检测：进程崩溃后锁能自动回收，
    // 设成 0 会让残留锁把程序永久挡在门外。
    if (!singleLock.tryLock(100)) {
        QLocalSocket sock;
        sock.connectToServer(ipcName);
        if (sock.waitForConnected(500)) {
            sock.write("SHOW\n");
            sock.waitForBytesWritten(500);
            sock.disconnectFromServer();
        }
        return 0;
    }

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

    QLocalServer ipcServer;
    ipcServer.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(ipcName);
    if (ipcServer.listen(ipcName)) {
        QObject::connect(&ipcServer, &QLocalServer::newConnection, &window,
                         [&ipcServer, &window] {
            while (QLocalSocket *c = ipcServer.nextPendingConnection()) {
                c->readAll();
                c->deleteLater();
            }
            window.showNormal();
            window.raise();
            window.activateWindow();
        });
    } else {
        qWarning() << "单实例 IPC 监听失败:" << ipcServer.errorString();
    }

    window.show();
    ThemeManager::instance().applyToWindow(&window);
    qInfo() << "主窗口已显示";
    return app.exec();
}
