#include "MainWindow.h"

#include "LogRotate.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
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

namespace {

const char *kQss = R"QSS(
QWidget {
    background: #14161a;
    color: #e6e8eb;
    font-family: "Noto Sans CJK SC", "Microsoft YaHei UI", sans-serif;
    font-size: 13px;
}
QFrame#card {
    background: #1c1f25;
    border: 1px solid #272b33;
    border-radius: 10px;
}
QFrame#card:hover {
    border: 1px solid #3a4150;
}
QLabel#title {
    font-size: 22px;
    font-weight: 600;
}
QLabel#dim {
    color: #8b93a1;
}
QLabel#tag {
    color: #8b93a1;
    font-size: 11px;
}
QPushButton {
    background: #2a2f38;
    border: none;
    border-radius: 7px;
    padding: 7px 16px;
}
QPushButton:hover {
    background: #353b46;
}
QPushButton:disabled {
    background: #23262c;
    color: #5b626e;
}
QPushButton#primary {
    background: #2f6bff;
    color: #ffffff;
    font-weight: 600;
}
QPushButton#primary:hover {
    background: #3f78ff;
}
QPushButton#primary:disabled {
    background: #262b36;
    color: #555c68;
}
QScrollArea {
    border: none;
}
)QSS";

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication::setOrganizationName(QStringLiteral("Starlingdesk"));
    QCoreApplication::setApplicationName(QStringLiteral("Starlingdesk"));
    qInstallMessageHandler(logToFile);
    qInfo().noquote() << "启动 Starlingdesk" << QSysInfo::prettyProductName();

    QApplication app(argc, argv);
    // 有托盘时关窗口只收进托盘，被控端继续跑
    if (QSystemTrayIcon::isSystemTrayAvailable())
        app.setQuitOnLastWindowClosed(false);
    app.setApplicationName(QStringLiteral("Starlingdesk"));
    app.setStyleSheet(QString::fromUtf8(kQss));
    qInfo().noquote() << "程序目录" << QCoreApplication::applicationDirPath() << "平台插件"
                      << app.platformName() << "Qt" << qVersion();

    MainWindow window;
    window.show();
    qInfo() << "主窗口已显示";
    return app.exec();
}
