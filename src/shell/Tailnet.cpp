#include "Tailnet.h"

#include "ServerConfig.h"
#include "TailnetLocalClient.h"

#include <algorithm>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryFile>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>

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

// 控制面与账号服务地址：环境变量（调试）→ 本机 server.conf（导入或 AI 部署写入）
// → 编译期注入（私有包）。占位域名在 ServerConfig 里视为未配置。
QString loginServer()
{
    const QString v = qEnvironmentVariable("RD_LOGIN_SERVER").trimmed();
    if (!v.isEmpty())
        return v;
    return ServerConfig::loadConfiguredServerUrl();
}

} // namespace

// 账号服务入口；RD_AUTHD/RD_LOGIN_SERVER 仅用于调试，不进安装包
QString authdUrl()
{
    const QString v = qEnvironmentVariable("RD_AUTHD").trimmed();
    if (!v.isEmpty())
        return v;
    return ServerConfig::loadConfiguredServerUrl();
}

// 私网（100.64.x.x）请求统一走这里：系统代理会把私网地址劫持出去，必须显式禁用
QNetworkAccessManager *privateNetworkManager(QObject *parent)
{
    auto *nam = new QNetworkAccessManager(parent);
    nam->setProxy(QNetworkProxy::NoProxy);
    return nam;
}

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
        {QStringLiteral("C:/Program Files/Starlingdesk/bin")};
#else
        {QStringLiteral("/usr/local/bin"), QStringLiteral("/usr/bin"), QStringLiteral("/opt/starlingdesk/bin")};
#endif
    for (const QString &root : systemRoots) {
        const QString path = QDir(root).absoluteFilePath(file);
        if (QFileInfo(path).isExecutable())
            return path;
    }
    return QString();
}

QString pairKey()
{
    // 口令与账号绑定：换了账号（同一台机器测隔离）就视为没有，避免沿用上个账号的
    QSettings settings;
    const QString user = settings.value(QStringLiteral("account/username")).toString();
    const QString owner = settings.value(QStringLiteral("account/pairkey_user")).toString();
    if (user.isEmpty() || owner != user)
        return QString();
    return settings.value(QStringLiteral("account/pairkey")).toString();
}

Tailnet::Tailnet(QObject *parent)
    : QObject(parent)
    , m_cli(findTool(QStringLiteral("tailscale")))
    , m_daemon(findTool(QStringLiteral("tailscaled")))
    , m_auth(new QNetworkAccessManager(this))
{
    // 换机器/AI 部署时可能把 server.conf 放在程序旁边，首次启动自动接管到配置目录
    ServerConfig::importBundledServerConfig();

    m_localApi = new TailnetLocalClient(this);
    connect(m_localApi, &TailnetLocalClient::ipnChanged, this, [this] {
        requestRefresh();
    });

    m_statusTimer = new QTimer(this);
    m_statusTimer->setSingleShot(true);
    connect(m_statusTimer, &QTimer::timeout, this, [this] {
        if (m_statusProc) {
            m_statusTimedOut = true;
            m_statusProc->kill();
        }
    });
}

QString Tailnet::socketPath() const
{
#ifdef Q_OS_WIN
    return QStringLiteral("\\\\.\\pipe\\starling");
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
    const QString s = QStringLiteral("/run/starlingdesk/tailscaled.sock");
    return QFileInfo::exists(s) ? s : QString();
#endif
}

QString Tailnet::activeSocketPath() const
{
    return m_bundled ? socketPath() : dedicatedSocket();
}

QString Tailnet::localApiSocketPath() const
{
    if (m_bundled)
        return socketPath();
#ifdef Q_OS_WIN
    // Windows 安装版网络层以系统服务 Starling 运行，默认命名管道与 third_party/tailscale/paths/paths.go 一致
    return QStringLiteral("\\\\.\\pipe\\ProtectedPrefix\\Administrators\\Starling\\tailscaled");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("/var/run/tailscaled.socket");
#else
    const QString s = dedicatedSocket();
    return s.isEmpty() ? QStringLiteral("/var/run/tailscale/tailscaled.sock") : s;
#endif
}

QStringList Tailnet::cliArgs(const QStringList &args) const
{
    QStringList all;
    const QString sock = activeSocketPath();
    if (!sock.isEmpty())
        all << QStringLiteral("--socket=") + sock;
    all << args;
    return all;
}

bool Tailnet::launchDaemon()
{
    if (m_daemonProc)
        return true;
    if (m_daemon.isEmpty()) {
        emitError(QStringLiteral("缺少 tailscaled"));
        return false;
    }

    QDir().mkpath(QFileInfo(socketPath()).absolutePath());

    QStringList args;
#ifndef Q_OS_WIN
    // Linux/macOS 用独立网卡名；Windows 的 --tun 只接受 wintun/tap，默认即 wintun
    args << QStringLiteral("--tun=starlingdesk0");
#endif
    args << QStringLiteral("--state=") + statePath()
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
    return true;
}

void Tailnet::pollDaemon(int attempt)
{
    m_daemonPolling = true;
    if (m_statusProc) {
        m_daemonPolling = false;
        return;
    }
    if (QFileInfo::exists(socketPath())) {
        m_daemonPolling = false;
        startStatusProbe(false);
        return;
    }
    if (!m_daemonProc || attempt >= 60) {
        m_daemonPolling = false;
        emitError(QStringLiteral("网络层未能启动"));
        return;
    }
    // 渐进退避轮询管道就绪（25ms -> 50ms -> 120ms），降低冷启动等待延迟
    const int delayMs = (attempt < 2) ? 25 : (attempt < 6) ? 50 : 120;
    QTimer::singleShot(delayMs, this, [this, attempt] {
        if (m_statusProc || m_localFetching) {
            m_daemonPolling = false;
            return;
        }
        pollDaemon(attempt + 1);
    });
}

void Tailnet::shutdown()
{
    m_statusTimer->stop();
    if (m_localApi)
        m_localApi->stopWatch();
    m_localFetching = false;
    if (m_statusProc) {
        m_statusProc->kill();
        m_statusProc->deleteLater();
        m_statusProc = nullptr;
    }
    if (m_loginProc) {
        m_loginProc->kill();
        m_loginProc->deleteLater();
        m_loginProc = nullptr;
    }
    if (m_daemonProc) {
        QProcess *proc = m_daemonProc;
        m_daemonProc = nullptr;
        proc->disconnect(this);
        proc->terminate();
        if (!proc->waitForFinished(3000)) {
            proc->kill();
            proc->waitForFinished(1000);
        }
        proc->deleteLater();
    }
}

void Tailnet::logout(const std::function<void()> &onDone)
{
    // 切服前清掉本机 tailscale 登录态，避免旧账号的节点身份被带到新服务器。
    // 用挂在 this 下的进程异步跑，结束（或 3 秒超时）后再回调，调用方据此再刷新状态。
    if (m_cli.isEmpty()) {
        if (onDone)
            onDone();
        return;
    }

    auto *proc = new QProcess(this);
    proc->setProgram(m_cli);
    proc->setArguments(cliArgs({QStringLiteral("logout")}));
    proc->setProcessChannelMode(QProcess::MergedChannels);

    auto finished = std::make_shared<bool>(false);
    auto finish = [proc, onDone, finished] {
        if (*finished)
            return;
        *finished = true;
        if (onDone)
            onDone();
        proc->deleteLater();
    };
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [finish](int, QProcess::ExitStatus) { finish(); });
    connect(proc, &QProcess::errorOccurred, this,
            [finish](QProcess::ProcessError) { finish(); });

    auto *timer = new QTimer(proc);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, proc, [proc] {
        if (proc->state() != QProcess::NotRunning)
            proc->kill();
    });
    timer->start(3000);
    proc->start();
}

void Tailnet::requestRefresh()
{
    if (m_statusProc)
        return; // 上一轮还没结束，别让 4 秒定时器堆积
    if (m_cli.isEmpty()) {
        emitError(QStringLiteral("缺少 tailscale 组件"));
        return;
    }

    if (!m_probed) {
        // 专用守护进程在就直接用它；否则先问系统里的 tailscaled，不可用再起随包的
        if (!dedicatedSocket().isEmpty()) {
            m_bundled = false;
            m_probed = true;
        } else {
            startStatusProbe(true);
            return;
        }
    }

    if (m_bundled) {
        if (!m_daemonProc && !launchDaemon())
            return;
        if (!QFileInfo::exists(socketPath())) {
            if (!m_daemonPolling)
                pollDaemon(0);
            return;
        }
    }
    startStatusProbe(false);
}

void Tailnet::startStatusProbe(bool firstProbe)
{
    if (m_statusProc || m_localFetching)
        return;

    // 优先走 LocalAPI 管道直连（含首次冷启动探测），零子进程开销并自动挂载 watch-ipn-bus 事件推送
    const QString sock = localApiSocketPath();
    if (!sock.isEmpty() && m_localApi) {
        m_localFetching = true;
        m_localApi->setSocketPath(sock);
        if (!firstProbe)
            m_localApi->startWatch();
        const qint64 t0 = QDateTime::currentMSecsSinceEpoch();
        m_localApi->fetchStatus([this, firstProbe, t0](bool ok, const QByteArray &out) {
            m_localFetching = false;
            if (ok && QJsonDocument::fromJson(out).isObject()) {
                if (firstProbe) {
                    m_probed = true;
                    m_bundled = false;
                    m_localApi->startWatch();
                }
                const qint64 ms = QDateTime::currentMSecsSinceEpoch() - t0;
                if (ms > 50)
                    qInfo().noquote() << QStringLiteral("[perf] LocalAPI status elapsed=%1ms").arg(ms);
                handleStatus(out);
                return;
            }
            // LocalAPI 临时不可用时无缝回退 CLI 探测
            startStatusProbeCli(firstProbe);
        });
        return;
    }
    startStatusProbeCli(firstProbe);
}

void Tailnet::startStatusProbeCli(bool firstProbe)
{
    if (m_statusProc)
        return;

    m_statusTimedOut = false;
    m_statusProc = new QProcess(this);
    m_statusProc->setProgram(m_cli);
    m_statusProc->setArguments(cliArgs({QStringLiteral("status"), QStringLiteral("--json")}));
    m_statusProc->setProcessChannelMode(QProcess::SeparateChannels);
    connect(m_statusProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || !m_statusProc)
            return;
        m_statusTimer->stop();
        QProcess *proc = m_statusProc;
        m_statusProc = nullptr;
        proc->deleteLater();
        emitError(QStringLiteral("网络层无响应"));
    });
    connect(m_statusProc, &QProcess::finished, this, [this, firstProbe](int code) {
        if (!m_statusProc)
            return; // FailedToStart 已经处理过
        m_statusTimer->stop();
        QProcess *proc = m_statusProc;
        m_statusProc = nullptr;
        const QByteArray out = proc->readAllStandardOutput();
        proc->deleteLater();

        if (m_statusTimedOut) {
            emitError(QStringLiteral("网络层无响应"));
            return;
        }
        if (firstProbe) {
            m_probed = true;
            if (QJsonDocument::fromJson(out).isObject()) {
                m_bundled = false;
                handleStatus(out);
                return;
            }
            m_bundled = true;
            if (!launchDaemon())
                return;
            if (QFileInfo::exists(socketPath()))
                startStatusProbe(false);
            else
                pollDaemon(0);
            return;
        }
        if (code != 0 && out.isEmpty()) {
            emitError(QStringLiteral("网络层无响应"));
            return;
        }
        handleStatus(out);
    });
    m_statusTimer->start(4000);
    m_statusProc->start();
}

void Tailnet::handleStatus(const QByteArray &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json);
    if (!doc.isObject()) {
        emitError(QStringLiteral("网络层无响应"));
        return;
    }

    TailnetState st;
    const QJsonObject root = doc.object();
    st.ok = true;
    st.backend = root.value(QStringLiteral("BackendState")).toString();
    st.authUrl = root.value(QStringLiteral("AuthURL")).toString();

    const QJsonObject self = root.value(QStringLiteral("Self")).toObject();
    st.selfHost = self.value(QStringLiteral("HostName")).toString();
    const QJsonArray selfIps = self.value(QStringLiteral("TailscaleIPs")).toArray();
    if (!selfIps.isEmpty())
        st.selfIp = selfIps.first().toString();
    // 配对轮询要按来源地址认出自己的请求；跨线程只读，落一份最新值
    if (QSettings().value(QStringLiteral("net/selfIp")).toString() != st.selfIp)
        QSettings().setValue(QStringLiteral("net/selfIp"), st.selfIp);

    // 多用户/共享节点时不能盲取第一个用户，必须按 Self.UserID 精确匹配
    const QJsonObject users = root.value(QStringLiteral("User")).toObject();
    const QString uid = QString::number(self.value(QStringLiteral("UserID")).toInteger());
    if (users.contains(uid))
        st.login = users.value(uid).toObject().value(QStringLiteral("LoginName")).toString();
    else if (!users.isEmpty())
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
        d.latency = m_latency.value(d.ip, -1);
        if (d.online) {
            if (!d.direct)
                pokeDirect(d.ip);
            measureLatency(d.ip);
        }
        st.devices.append(d);
    }
    // 同主机名去重：卸载重装/重复注册会在控制面留下多个同名离线节点（或其他账号同名共享节点），
    // 每台机器只保留最优的一张卡（在线优先 -> 直连优先 -> 延迟低优先 -> IP 字典序）。
    QMap<QString, QVector<Device>> byHost;
    for (const Device &d : st.devices)
        byHost[d.host.trimmed().toLower()].append(d);
    st.devices.clear();
    for (auto it = byHost.begin(); it != byHost.end(); ++it) {
        QVector<Device> group = it.value();
        std::sort(group.begin(), group.end(), [](const Device &a, const Device &b) {
            if (a.online != b.online) return a.online;
            if (a.direct != b.direct) return a.direct;
            return a.ip < b.ip; // 不带延迟抖动键，同名多节点选卡稳定不跳动
        });
        st.devices.append(group.first());
    }
    emit refreshed(st);
}

void Tailnet::emitError(const QString &message)
{
    TailnetState st;
    st.error = message;
    emit refreshed(st);
}

void Tailnet::pokeDirect(const QString &ip)
{
    // 走中继时主动发一次 disco ping 触发双方打洞；同一对端 45 秒最多一次
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (ip.isEmpty() || now - m_poked.value(ip, 0) < 45000)
        return;
    m_poked.insert(ip, now);

    const QString sock = localApiSocketPath();
    if (!sock.isEmpty() && m_localApi) {
        m_localApi->setSocketPath(sock);
        m_localApi->pingDisco(ip, [this, ip](bool ok, int ms, bool) {
            if (ok && ms >= 0) {
                m_latency.insert(ip, ms);
                m_latencyAt.insert(ip, QDateTime::currentMSecsSinceEpoch());
            }
        });
        return;
    }
    if (m_cli.isEmpty())
        return;
    auto *proc = new QProcess(this);
    proc->setProgram(m_cli);
    proc->setArguments(cliArgs({QStringLiteral("ping"), QStringLiteral("-c"),
                                QStringLiteral("1"), ip}));
    auto *timer = new QTimer(proc);
    timer->setSingleShot(true);
    timer->setInterval(6000);
    connect(timer, &QTimer::timeout, proc, &QProcess::kill);
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [proc](int, QProcess::ExitStatus) { proc->deleteLater(); });
    connect(proc, &QProcess::errorOccurred, this, [proc](QProcess::ProcessError) {
        proc->deleteLater();
    });
    proc->start();
    timer->start();
}


void Tailnet::measureLatency(const QString &ip)
{
    // 每个在线设备 60 秒测一次延迟，优先走 LocalAPI disco ping（同时保活直连打洞且零子进程开销）
    if (ip.isEmpty() || m_pinging.contains(ip))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_latencyAt.value(ip, 0) < 60000)
        return;
    m_latencyAt.insert(ip, now);
    m_pinging.append(ip);

    const QString sock = localApiSocketPath();
    if (!sock.isEmpty() && m_localApi) {
        m_localApi->setSocketPath(sock);
        m_localApi->pingDisco(ip, [this, ip](bool ok, int ms, bool) {
            m_pinging.removeAll(ip);
            if (ok && ms >= 0)
                m_latency.insert(ip, ms);
        });
        return;
    }
    if (m_cli.isEmpty()) {
        m_pinging.removeAll(ip);
        return;
    }
    auto *proc = new QProcess(this);
    proc->setProgram(m_cli);
    proc->setArguments(cliArgs({QStringLiteral("ping"), QStringLiteral("-c"),
                                QStringLiteral("1"), ip}));
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, ip](int, QProcess::ExitStatus) {
        m_pinging.removeAll(ip);
        const QString out = QString::fromUtf8(proc->readAll());
        proc->deleteLater();
        static const QRegularExpression re(
            QStringLiteral("in ([0-9]+(?:\\.[0-9]+)?)ms"));
        const QRegularExpressionMatch match = re.match(out);
        if (match.hasMatch())
            m_latency.insert(ip, qRound(match.captured(1).toDouble()));
    });
    proc->start();
}

void Tailnet::login(const QString &user, const QString &password)
{
    if (m_loggingIn)
        return;
    if (qEnvironmentVariableIsEmpty("RD_AUTHKEY") && authdUrl().isEmpty()) {
        emit loginFinished(false, QStringLiteral("尚未配置服务器"));
        return;
    }

    // 调试通道：设置了 RD_AUTHKEY 就跳过账号服务，直接用该密钥接入
    const QString debugKey = qEnvironmentVariable("RD_AUTHKEY");
    if (!debugKey.isEmpty()) {
        m_loggingIn = true;
        m_operatorRetried = false;
        runUp(loginServer(), debugKey);
        return;
    }

    m_loggingIn = true;
    m_operatorRetried = false;
    m_pendingUser = user.toLower().trimmed();
    m_pendingPassword = password;
    tryLogin(m_pendingUser, m_pendingPassword);
}

void Tailnet::registerAndLogin(const QString &user, const QString &password)
{
    if (m_loggingIn)
        return;
    if (qEnvironmentVariableIsEmpty("RD_AUTHKEY") && authdUrl().isEmpty()) {
        emit loginFinished(false, QStringLiteral("尚未配置服务器"));
        return;
    }

    // 调试通道同样跳过账号服务
    const QString debugKey = qEnvironmentVariable("RD_AUTHKEY");
    if (!debugKey.isEmpty()) {
        m_loggingIn = true;
        m_operatorRetried = false;
        runUp(loginServer(), debugKey);
        return;
    }

    m_loggingIn = true;
    m_operatorRetried = false;
    m_pendingUser = user.toLower().trimmed();
    m_pendingPassword = password;
    registerAccount(m_pendingUser, m_pendingPassword);
}

void Tailnet::authRequest(const QString &path, const QByteArray &body,
                          const std::function<void(int, const QByteArray &)> &onDone)
{
    QNetworkRequest req(QUrl(authdUrl() + QStringLiteral("/authd/v1") + path));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_auth->post(req, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, onDone] {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        onDone(code, reply->readAll());
    });
}

bool Tailnet::applyLoginCredentials(const QString &user, const QJsonObject &obj)
{
    const QString server = obj.value(QStringLiteral("server")).toString();
    const QString key = obj.value(QStringLiteral("authkey")).toString();
    if (server.isEmpty() || key.isEmpty())
        return false;
    QSettings settings;
    settings.setValue(QStringLiteral("account/username"), user);
    // 配对口令随登录下发（同账号共享），本机落盘供被控端与自动配对使用
    const QString pair = obj.value(QStringLiteral("pairkey")).toString();
    if (!pair.isEmpty()) {
        settings.setValue(QStringLiteral("account/pairkey"), pair);
        settings.setValue(QStringLiteral("account/pairkey_user"), user);
    } else {
        settings.remove(QStringLiteral("account/pairkey"));
        settings.remove(QStringLiteral("account/pairkey_user"));
    }
    // 设备公钥同步的会话凭证；重启后用同一账号仍可继续同步
    const QString token = obj.value(QStringLiteral("token")).toString();
    if (!token.isEmpty()) {
        settings.setValue(QStringLiteral("account/token"), token);
        settings.setValue(QStringLiteral("account/token_user"), user);
    } else {
        settings.remove(QStringLiteral("account/token"));
        settings.remove(QStringLiteral("account/token_user"));
    }
    settings.sync();
    QFile::setPermissions(settings.fileName(),
                          QFile::ReadOwner | QFile::WriteOwner);
    runUp(server, key);
    return true;
}

void Tailnet::tryLogin(const QString &user, const QString &password)
{
    QJsonObject body;
    body.insert(QStringLiteral("username"), user);
    body.insert(QStringLiteral("password"), password);
    authRequest(QStringLiteral("/login"),
                QJsonDocument(body).toJson(QJsonDocument::Compact),
                [this, user](int code, const QByteArray &data) {
        if (code == 200) {
            const QJsonObject obj = QJsonDocument::fromJson(data).object();
            if (!applyLoginCredentials(user, obj)) {
                m_loggingIn = false;
                emit loginFinished(false, QStringLiteral("账号服务返回数据不完整"));
            }
            return;
        }
        if (code == 401) {
            m_loggingIn = false;
            emit loginFinished(false, QStringLiteral("账号或密码错误"));
            return;
        }
        m_loggingIn = false;
        const QJsonObject obj = QJsonDocument::fromJson(data).object();
        QString msg = obj.value(QStringLiteral("error")).toString();
        emit loginFinished(false,
                           msg.isEmpty() ? QStringLiteral("登录失败（HTTP %1）").arg(code) : msg);
    });
}

void Tailnet::registerAccount(const QString &user, const QString &password)
{
    QJsonObject body;
    body.insert(QStringLiteral("username"), user);
    body.insert(QStringLiteral("password"), password);
    authRequest(QStringLiteral("/register"),
                QJsonDocument(body).toJson(QJsonDocument::Compact),
                [this, user, password](int code, const QByteArray &data) {
        if (code == 409) {
            m_loggingIn = false;
            emit loginFinished(false, QStringLiteral("该账号已存在，请直接登录"));
            return;
        }
        if (code != 200) {
            m_loggingIn = false;
            const QJsonObject obj = QJsonDocument::fromJson(data).object();
            QString msg = obj.value(QStringLiteral("error")).toString();
            emit loginFinished(false,
                               msg.isEmpty() ? QStringLiteral("注册失败（HTTP %1）").arg(code) : msg);
            return;
        }
        // 新版 authd 注册直接下发凭据，省去二次 /login 与二次 bcrypt；旧版自动回退 tryLogin
        const QJsonObject obj = QJsonDocument::fromJson(data).object();
        if (applyLoginCredentials(user, obj))
            return;
        tryLogin(user, password);
    });
}

void Tailnet::runUp(const QString &server, const QString &authkey)
{
    m_pendingServer = server;
    m_pendingKey = authkey;
    if (m_cli.isEmpty()) {
        m_loggingIn = false;
        emit loginFinished(false, QStringLiteral("缺少 tailscale 组件"));
        return;
    }
    if (m_loginProc) {
        // 已有一次接入在进行；不能默默吞掉，否则登录按钮会一直停在“接入中”
        m_loggingIn = false;
        emit loginFinished(false, QStringLiteral("正在接入，请稍候"));
        return;
    }

    m_loginProc = new QProcess(this);
    // 密钥写临时文件（Qt 默认 0600），命令行只传路径，避免 ps/WMI 看到明文 authkey
    auto *keyFile = new QTemporaryFile(QDir::tempPath() + QStringLiteral("/starling-ak-XXXXXX"),
                                       m_loginProc);
    if (!keyFile->open()) {
        m_loginProc->deleteLater();
        m_loginProc = nullptr;
        m_loggingIn = false;
        emit loginFinished(false, QStringLiteral("无法创建临时凭据文件"));
        return;
    }
    keyFile->write(authkey.toUtf8());
    keyFile->flush();
    keyFile->close();

    m_loginOutput.clear();
    QStringList upArgs = {
        QStringLiteral("up"),
        QStringLiteral("--login-server=") + server,
        QStringLiteral("--auth-key=file:") + keyFile->fileName(),
        QStringLiteral("--hostname=") + QSysInfo::machineHostName(),
        QStringLiteral("--accept-dns=false"),
        QStringLiteral("--accept-routes=false"),
        QStringLiteral("--timeout=20s"),
    };
#ifdef Q_OS_WIN
    // Windows 系统服务没有官方托盘 GUI 常驻；不加 unattended，CLI 退出后状态会回退到 NoState
    upArgs << QStringLiteral("--unattended");
#endif
    const QStringList args = cliArgs(upArgs);

    m_loginProc->setProgram(m_cli);
    m_loginProc->setArguments(args);
    m_loginProc->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_loginProc, &QProcess::readyRead, this,
            [this] { m_loginOutput += QString::fromUtf8(m_loginProc->readAll()); });
    connect(m_loginProc, &QProcess::finished, this, [this](int code) {
        const bool ok = code == 0;
        if (!ok)
            qWarning().noquote() << "接入失败:" << m_loginOutput.trimmed();
        m_loginProc->deleteLater();
        m_loginProc = nullptr;
#ifndef Q_OS_WIN
        if (!ok && !m_operatorRetried
            && m_loginOutput.contains(QStringLiteral("Access denied"))) {
            // root 守护进程只放行 operator 改 pref；授权一次后重试
            m_operatorRetried = true;
            grantOperatorThen([this] { runUp(m_pendingServer, m_pendingKey); });
            return;
        }
#endif
        m_loggingIn = false;
        emit loginFinished(ok, ok ? QString()
                                  : QStringLiteral("接入失败:%1").arg(m_loginOutput.trimmed()));
    });
    m_loginProc->start();
    qWarning().noquote() << "接入控制面:" << server << "账号" << m_pendingUser;
}

#ifndef Q_OS_WIN
void Tailnet::grantOperatorThen(std::function<void()> then)
{
    if (m_cli.isEmpty()) {
        m_loggingIn = false;
        emit loginFinished(false, QStringLiteral("缺少 tailscale 组件"));
        return;
    }
    const QString user = QString::fromLocal8Bit(qgetenv("USER"));
    if (user.isEmpty()) {
        m_loggingIn = false;
        emit loginFinished(false, QStringLiteral("无法获取当前用户名，请手动设置 tailscale operator"));
        return;
    }
    QStringList args = cliArgs({QStringLiteral("set"), QStringLiteral("--operator=") + user});
    args.prepend(m_cli);
    QProcess *proc = new QProcess(this);
    proc->setProgram(QStringLiteral("pkexec"));
    proc->setArguments(args);
    proc->setProcessChannelMode(QProcess::MergedChannels);
    connect(proc, &QProcess::finished, this, [this, proc, then](int code) {
        proc->deleteLater();
        if (code == 0) {
            then();
        } else {
            m_loggingIn = false;
            emit loginFinished(false,
                               QStringLiteral("需要授权：请在弹出的窗口确认，或将本机账号设为"
                                              " tailscale operator 后重试"));
        }
    });
    proc->start();
}
#endif