#include "Tailnet.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>

#ifndef Q_OS_WIN
#include <unistd.h>
#endif

namespace {

QString exeSuffix()
{
#ifdef Q_OS_WIN
    return QStringLiteral(".exe");
#else
    return QString();
#endif
}

// 自建控制面与预授权密钥：随包固定，用户端不需要登录
const char *kLoginServer = "https://your-server.example.com:8443";
const char *kAuthKey = "REDACTED_AUTHKEY";

QString loginServer()
{
    const QString v = qEnvironmentVariable("RD_LOGIN_SERVER");
    return v.isEmpty() ? QString::fromLatin1(kLoginServer) : v;
}

QString authKey()
{
    const QString v = qEnvironmentVariable("RD_AUTHKEY");
    return v.isEmpty() ? QString::fromLatin1(kAuthKey) : v;
}

} // namespace

QString findTool(const QString &name)
{
    const QString file = name + exeSuffix();
    const QString appDir = QCoreApplication::applicationDirPath();

    const QStringList localRoots = {
        appDir + QStringLiteral("/bin"),
        appDir + QStringLiteral("/bin/") + name,
        appDir + QStringLiteral("/../bin"),
        appDir + QStringLiteral("/../../bin"),
    };
    for (const QString &root : localRoots) {
        const QString path = QDir(root).absoluteFilePath(file);
        if (QFileInfo(path).isExecutable())
            return path;
    }

    const QStringList systemRoots =
#ifdef Q_OS_WIN
        {QStringLiteral("C:/Program Files/RemoteDesk/bin"), QStringLiteral("C:/Program Files/Tailscale"),
         QStringLiteral("C:/Program Files/Moonlight Game Streaming")};
#else
        {QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin"), QStringLiteral("/opt/remotedesk/bin")};
#endif
    for (const QString &root : systemRoots) {
        const QString path = QDir(root).absoluteFilePath(file);
        if (QFileInfo(path).isExecutable())
            return path;
    }
    return QString();
}

Tailnet::Tailnet(QObject *parent)
    : QObject(parent)
    , m_cli(findTool(QStringLiteral("tailscale")))
    , m_daemon(findTool(QStringLiteral("tailscaled")))
{
}

QString Tailnet::socketPath() const
{
#ifdef Q_OS_WIN
    return QStringLiteral("\\\\.\\pipe\\remotedesk");
#else
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
        + QStringLiteral("/tailscaled.sock");
#endif
}

QString Tailnet::statePath() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
        + QStringLiteral("/tailscaled.state");
}

QString Tailnet::dedicatedSocket()
{
#ifdef Q_OS_WIN
    return {};
#else
    // deb 装的专用守护进程优先，避免和系统里官方 Tailscale 共用默认套接字
    const QString s = QStringLiteral("/run/remotedesk/tailscaled.sock");
    return QFileInfo::exists(s) ? s : QString();
#endif
}

QStringList Tailnet::cliArgs(const QStringList &args) const
{
    QStringList all;
    const QString sock = m_bundled ? socketPath() : dedicatedSocket();
    if (!sock.isEmpty())
        all << QStringLiteral("--socket=") + sock;
    all << args;
    return all;
}

QByteArray Tailnet::statusJson()
{
    if (m_cli.isEmpty())
        return {};

    QProcess p;
    p.start(m_cli, cliArgs({QStringLiteral("status"), QStringLiteral("--json")}));
    if (!p.waitForFinished(4000))
        return {};
    return p.readAllStandardOutput();
}

bool Tailnet::startDaemon()
{
    if (m_daemonProc)
        return true;
    if (m_daemon.isEmpty()) {
        m_error = QStringLiteral("缺少 tailscaled");
        return false;
    }

    QDir().mkpath(QFileInfo(socketPath()).absolutePath());

    QStringList args;
    args << QStringLiteral("--tun=remotedesk0")
         << QStringLiteral("--state=") + statePath()
         << QStringLiteral("--socket=") + socketPath()
         // 固定端口是直连的前提，随机端口会让打洞永远失败
         << QStringLiteral("--port=41641");

    QString program = m_daemon;
#ifndef Q_OS_WIN
    if (::getuid() != 0 && QFileInfo(QStringLiteral("/usr/bin/sudo")).isExecutable()) {
        args.prepend(m_daemon);
        program = QStringLiteral("/usr/bin/sudo");
        args.prepend(QStringLiteral("-n"));
    }
#endif

    m_daemonProc = new QProcess(this);
    m_daemonProc->setProgram(program);
    m_daemonProc->setArguments(args);
    m_daemonProc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_daemonProc, &QProcess::finished, this, [this](int code) {
        qWarning() << "网络层退出:" << code << m_daemonProc->readAll();
        m_daemonProc->deleteLater();
        m_daemonProc = nullptr;
    });
    m_daemonProc->start();
    qWarning().noquote() << "启动网络层:" << program << args.join(' ');

    // 等套接字出现
    const QString sock = socketPath();
    for (int i = 0; i < 40; ++i) {
        if (QFileInfo::exists(sock))
            break;
        QThread::msleep(150);
    }
    if (!QFileInfo::exists(sock)) {
        m_error = QStringLiteral("网络层未能启动");
        return false;
    }
    return true;
}

TailnetState Tailnet::refresh()
{
    TailnetState st;

    if (!m_probed) {
        // 专用守护进程在就直接用它；否则系统里的 tailscaled 可用就复用，再不行起随包的
        if (dedicatedSocket().isEmpty()) {
            const QByteArray json = statusJson();
            m_bundled = !QJsonDocument::fromJson(json).isObject();
        } else {
            m_bundled = false;
        }
        m_probed = true;
    }

    if (m_bundled && !startDaemon()) {
        st.error = m_error;
        return st;
    }

    const QByteArray json = statusJson();
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        st.error = QStringLiteral("网络层无响应");
        return st;
    }

    const QJsonObject root = doc.object();
    st.ok = true;
    st.backend = root.value(QStringLiteral("BackendState")).toString();
    st.authUrl = root.value(QStringLiteral("AuthURL")).toString();

    // 未登录就自动用内置密钥注册，用户不用做任何事
    if (st.backend == QStringLiteral("NeedsLogin") || st.backend == QStringLiteral("Stopped"))
        login();

    const QJsonObject self = root.value(QStringLiteral("Self")).toObject();
    st.selfHost = self.value(QStringLiteral("HostName")).toString();
    const QJsonArray selfIps = self.value(QStringLiteral("TailscaleIPs")).toArray();
    if (!selfIps.isEmpty())
        st.selfIp = selfIps.first().toString();

    const QJsonObject users = root.value(QStringLiteral("User")).toObject();
    if (!users.isEmpty())
        st.login = users.begin().value().toObject().value(QStringLiteral("LoginName")).toString();

    const QJsonObject peers = root.value(QStringLiteral("Peer")).toObject();
    for (auto it = peers.begin(); it != peers.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        const QJsonArray ips = p.value(QStringLiteral("TailscaleIPs")).toArray();
        Device d;
        d.host = p.value(QStringLiteral("HostName")).toString();
        d.os = p.value(QStringLiteral("OS")).toString();
        d.ip = ips.isEmpty() ? QString() : ips.first().toString();
        d.online = p.value(QStringLiteral("Online")).toBool();
        const QString direct = p.value(QStringLiteral("CurAddr")).toString();
        d.direct = !direct.isEmpty();
        d.endpoint = d.direct ? direct : p.value(QStringLiteral("Relay")).toString();
        if (d.online && !d.direct)
            pokeDirect(d.ip);
        st.devices.append(d);
    }
    return st;
}

void Tailnet::pokeDirect(const QString &ip)
{
    // 走中继时主动发一次 ping，触发双方重新打洞；同一对端 45 秒最多一次
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (ip.isEmpty() || now - m_poked.value(ip, 0) < 45000)
        return;
    m_poked.insert(ip, now);

    QProcess::startDetached(m_cli, cliArgs({QStringLiteral("ping"), QStringLiteral("-c"),
                                           QStringLiteral("1"), ip}));
}

void Tailnet::login()
{
    if (m_loginProc || m_cli.isEmpty())
        return;

    // 失败后 60 秒内不再重试，避免每轮刷新都拉起进程
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_lastLogin < 60000)
        return;
    m_lastLogin = now;

    const QStringList args = cliArgs({
        QStringLiteral("up"),
        QStringLiteral("--login-server=") + loginServer(),
        QStringLiteral("--authkey=") + authKey(),
        QStringLiteral("--hostname=") + QSysInfo::machineHostName(),
        QStringLiteral("--accept-dns=false"),
        QStringLiteral("--accept-routes=false"),
        QStringLiteral("--timeout=20s"),
    });

    m_loginProc = new QProcess(this);
    m_loginProc->setProgram(m_cli);
    m_loginProc->setArguments(args);
    m_loginProc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_loginProc, &QProcess::readyRead, this,
            [this] { m_loginOutput += QString::fromUtf8(m_loginProc->readAll()); });
    connect(m_loginProc, &QProcess::finished, this, [this](int code) {
        if (code != 0)
            qWarning().noquote() << "接入失败:" << m_loginOutput.trimmed();
        m_loginProc->deleteLater();
        m_loginProc = nullptr;
    });
    m_loginProc->start();
    qWarning().noquote() << "静默接入:" << loginServer();
}
