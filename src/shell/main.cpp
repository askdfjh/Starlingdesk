#include "MainWindow.h"
#include "ThemeManager.h"

#include "LogRotate.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileOpenEvent>
#include <QIcon>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QMutex>
#include <QPointer>
#include <QStandardPaths>
#include <QSysInfo>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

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

#ifdef Q_OS_WIN
// 诊断用：UIAccess 是否生效（UAC 管理员确认框需要它才能被远程捕获/点击）
QString winTokenState(HANDLE process)
{
    if (!process)
        return QStringLiteral("未知");
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return QStringLiteral("未知");
    DWORD uiAccess = 0;
    DWORD elevation = 0;
    DWORD size = 0;
    const bool uiOk = GetTokenInformation(token, static_cast<TOKEN_INFORMATION_CLASS>(26),
                                          &uiAccess, sizeof(uiAccess), &size);
    const bool elOk = GetTokenInformation(token, static_cast<TOKEN_INFORMATION_CLASS>(20),
                                          &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    if (!uiOk)
        return QStringLiteral("查询失败");
    return QStringLiteral("UIAccess=%1 提权=%2")
        .arg(uiAccess ? QStringLiteral("已启用") : QStringLiteral("未启用"),
             elOk && elevation ? QStringLiteral("是") : QStringLiteral("否"));
}
#endif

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

// 捕获 macOS 双击 .starling 文件或点击 starlingdesk:// 链接触发的 QFileOpenEvent
class StarlingApp final : public QApplication {
public:
    using QApplication::QApplication;

    void bindMainWindow(MainWindow *w)
    {
        m_window = w;
        if (!m_pendingTarget.isEmpty() && m_window) {
            const QString target = m_pendingTarget;
            m_pendingTarget.clear();
            QTimer::singleShot(150, m_window, [w = m_window, target] {
                if (w)
                    w->handleOpenTarget(target);
            });
        }
    }

protected:
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::FileOpen) {
            auto *fe = static_cast<QFileOpenEvent *>(e);
            const QString target = !fe->file().isEmpty() ? fe->file() : fe->url().toString();
            if (!target.isEmpty()) {
                if (m_window)
                    m_window->handleOpenTarget(target);
                else
                    m_pendingTarget = target;
                return true;
            }
        }
        return QApplication::event(e);
    }

private:
    QPointer<MainWindow> m_window;
    QString m_pendingTarget;
};

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication::setOrganizationName(QStringLiteral("Starlingdesk"));
    QCoreApplication::setApplicationName(QStringLiteral("Starlingdesk"));
    qInstallMessageHandler(logToFile);
    qInfo().noquote() << "启动 Starlingdesk" << QSysInfo::prettyProductName();
#ifdef Q_OS_WIN
    qInfo().noquote() << "进程权限状态:" << winTokenState(GetCurrentProcess());
#endif

    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    StarlingApp app(argc, argv);

    QString initialTarget;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        const QString a = args.at(i).trimmed();
        if (!a.isEmpty() && !a.startsWith(QLatin1Char('-'))) {
            initialTarget = a;
            break;
        }
    }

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
            const QByteArray payload = initialTarget.isEmpty()
                ? QByteArray("SHOW\n")
                : QByteArray("OPEN ") + initialTarget.toUtf8() + "\n";
            sock.write(payload);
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
    app.bindMainWindow(&window);

    QLocalServer ipcServer;
    ipcServer.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(ipcName);
    if (ipcServer.listen(ipcName)) {
        QObject::connect(&ipcServer, &QLocalServer::newConnection, &window,
                         [&ipcServer, &window] {
            while (QLocalSocket *c = ipcServer.nextPendingConnection()) {
                QObject::connect(c, &QLocalSocket::readyRead, &window, [c, &window] {
                    const QByteArray data = c->readAll();
                    const QList<QByteArray> lines = data.split('\n');
                    for (const QByteArray &rawLine : lines) {
                        const QByteArray line = rawLine.trimmed();
                        if (line.startsWith("OPEN ")) {
                            window.handleOpenTarget(QString::fromUtf8(line.mid(5)));
                        } else if (line == "SHOW") {
                            window.showNormal();
                            window.raise();
                            window.activateWindow();
                        }
                    }
                });
                QObject::connect(c, &QLocalSocket::disconnected, c, &QObject::deleteLater);
            }
        });
    } else {
        qWarning() << "单实例 IPC 监听失败:" << ipcServer.errorString();
    }

    window.show();
    ThemeManager::instance().applyToWindow(&window);
    if (!initialTarget.isEmpty()) {
        QTimer::singleShot(150, &window, [&window, initialTarget] {
            window.handleOpenTarget(initialTarget);
        });
    }
    qInfo() << "主窗口已显示";
    return app.exec();
}
