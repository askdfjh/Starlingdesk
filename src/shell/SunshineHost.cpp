#include "SunshineHost.h"

#include "DeviceIdentity.h"
#include "LogRotate.h"
#include "Tailnet.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QSet>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <algorithm>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  include <string>
#endif

namespace {

#ifdef Q_OS_WIN
// 诊断用：被控端自身是否拿到 UIAccess（TokenUIAccess 不会随子进程继承）
QString childTokenState(qint64 pid)
{
    if (pid <= 0)
        return QStringLiteral("未知");
    HANDLE proc = OpenProcess(static_cast<DWORD>(0x1000) /* PROCESS_QUERY_LIMITED_INFORMATION */,
                              FALSE, static_cast<DWORD>(pid));
    if (!proc)
        return QStringLiteral("无法打开进程");
    HANDLE token = nullptr;
    if (!OpenProcessToken(proc, TOKEN_QUERY, &token)) {
        CloseHandle(proc);
        return QStringLiteral("未知");
    }
    DWORD uiAccess = 0;
    DWORD size = 0;
    const bool ok = GetTokenInformation(token, static_cast<TOKEN_INFORMATION_CLASS>(26),
                                        &uiAccess, sizeof(uiAccess), &size);
    CloseHandle(token);
    CloseHandle(proc);
    if (!ok)
        return QStringLiteral("未知");
    return uiAccess ? QStringLiteral("UIAccess=已启用") : QStringLiteral("UIAccess=未启用");
}

// 对应 QProcess::terminate 的语义：给该进程的顶层窗口发 WM_CLOSE
struct CloseWindowCtx {
    DWORD pid;
};
BOOL CALLBACK closeWindowProc(HWND hwnd, LPARAM lp)
{
    auto *ctx = reinterpret_cast<CloseWindowCtx *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid)
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}
void requestGracefulClose(DWORD pid)
{
    CloseWindowCtx ctx{pid};
    EnumWindows(closeWindowProc, reinterpret_cast<LPARAM>(&ctx));
}
#endif

// Sunshine Web 用户名；口令不用固定值，而是登录时下发的同账号共享配对口令
const char *kUser = "starlingdesk";

QJsonObject readStateObject(const QString &path)
{
    QJsonObject obj;
    QFile in(path);
    if (in.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(in.readAll());
        if (doc.isObject())
            obj = doc.object();
    }
    return obj;
}

QString certFingerprint(const QString &pem)
{
    QString body;
    const QStringList lines = pem.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (t.isEmpty() || t.startsWith(QStringLiteral("-----")))
            continue;
        body.append(t);
    }
    QByteArray der = QByteArray::fromBase64(body.toLatin1());
    if (der.isEmpty())
        der = pem.trimmed().toUtf8();
    return QString::fromLatin1(
        QCryptographicHash::hash(der, QCryptographicHash::Sha256).toHex());
}

// 把同账号设备公钥合进 Sunshine 状态的 root.named_devices，返回新的 root。
// 硬约束：Sunshine is_client_enabled 要求同一证书在 named_devices 中「恰好一条」启用记录。
// 统一账号证书后多台设备共享同一证书指纹，这里按证书指纹去重 + 固定排序，绝不因主机名/重装变动。
QJsonObject trustedRoot(QJsonObject root, const QVector<PeerDevice> &peers,
                        const QString &uniqueId)
{
    if (!uniqueId.isEmpty() || !root.contains(QStringLiteral("uniqueid")))
        root.insert(QStringLiteral("uniqueid"), uniqueId);

    QVector<QPair<QString, QPair<QString, QString>>> deduped; // (fp, (certPem, fpName))
    QSet<QString> seen;
    for (const PeerDevice &peer : peers) {
        const QString pem = peer.clientCert.trimmed();
        if (pem.isEmpty())
            continue;
        const QString fp = certFingerprint(pem);
        if (seen.contains(fp))
            continue;
        seen.insert(fp);
        deduped.append({fp, {pem, QStringLiteral("Account-") + fp.left(12)}});
    }
    std::sort(deduped.begin(), deduped.end(), [](const auto &a, const auto &b) {
        return a.first < b.first;
    });

    QJsonArray nodes;
    for (const auto &entry : deduped) {
        QJsonObject node;
        node.insert(QStringLiteral("name"), entry.second.second);
        node.insert(QStringLiteral("cert"), entry.second.first);
        node.insert(QStringLiteral("uuid"), entry.first.left(32));
        node.insert(QStringLiteral("enabled"), true);
        nodes.append(node);
    }
    // 空数组在 boost property_tree 里会被读成一个空字符串节点，干脆不写这个键
    if (nodes.isEmpty())
        root.remove(QStringLiteral("named_devices"));
    else
        root.insert(QStringLiteral("named_devices"), nodes);
    return root;
}

bool writeStateObject(const QString &path, const QJsonObject &obj)
{
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    out.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const QByteArray data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    const bool ok = out.write(data) == data.size();
    out.close();
    return ok;
}

// Sunshine 自己的 save_state() 走 Boost property_tree，会把 enabled 落成字符串 "true"/"false"；
// Qt 这边写的是布尔值。统一归一化后再比较，免得同一份名单被当成“变了”而多重启一次。
QJsonObject canonicalRoot(QJsonObject root)
{
    QJsonArray devices = root.value(QStringLiteral("named_devices")).toArray();
    if (devices.isEmpty())
        return root;
    for (int i = 0; i < devices.size(); ++i) {
        QJsonObject node = devices.at(i).toObject();
        const QJsonValue enabled = node.value(QStringLiteral("enabled"));
        if (enabled.isString()) {
            node.insert(QStringLiteral("enabled"),
                        enabled.toString().compare(QStringLiteral("false"),
                                                   Qt::CaseInsensitive) != 0);
        } else if (!enabled.isBool()) {
            node.insert(QStringLiteral("enabled"), true);
        }
        devices.replace(i, node);
    }
    // 旧数组顺序或 Sunshine 重排后的顺序差异不应当作名单变化而重启 Sunshine
    QList<QJsonObject> sorted;
    sorted.reserve(devices.size());
    for (const QJsonValue &v : devices)
        sorted.append(v.toObject());
    std::sort(sorted.begin(), sorted.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a.value(QStringLiteral("uuid")).toString()
            < b.value(QStringLiteral("uuid")).toString();
    });
    QJsonArray ordered;
    for (const QJsonObject &obj : sorted)
        ordered.append(obj);
    root.insert(QStringLiteral("named_devices"), ordered);
    return root;
}

void upsertConfLine(QStringList &lines, const QString &key, const QString &value)
{
    for (QString &line : lines) {
        const QString t = line.trimmed();
        if (t.startsWith(key + QLatin1Char('=')) || t.startsWith(key + QStringLiteral(" ="))) {
            line = key + QStringLiteral(" = ") + value;
            return;
        }
    }
    lines.append(key + QStringLiteral(" = ") + value);
}

void applyDisplaySettingsToConf(QStringList &lines)
{
    const QSettings settings;
    const bool autoMatch = settings.value(QStringLiteral("host/autoMatchDisplay"), true).toBool();
    const QString outputName = settings.value(QStringLiteral("host/outputName")).toString().trimmed();

    upsertConfLine(lines, QStringLiteral("output_name"), outputName);
    upsertConfLine(lines, QStringLiteral("dd_configuration_option"),
                   autoMatch ? QStringLiteral("verify_only") : QStringLiteral("disabled"));
    upsertConfLine(lines, QStringLiteral("dd_resolution_option"),
                   autoMatch ? QStringLiteral("auto") : QStringLiteral("disabled"));
    upsertConfLine(lines, QStringLiteral("dd_refresh_rate_option"),
                   autoMatch ? QStringLiteral("auto") : QStringLiteral("disabled"));
    upsertConfLine(lines, QStringLiteral("dd_config_revert_on_disconnect"), QStringLiteral("true"));
}

} // namespace

SunshineHost::SunshineHost(QObject *parent)
    : QObject(parent)
{
    // 有会话在跑时不能重启被控端，否则正在看画面的人直接被踢；每 10 秒复检一次空闲
    m_deferTimer = new QTimer(this);
    m_deferTimer->setInterval(10000);
    connect(m_deferTimer, &QTimer::timeout, this, [this] {
        if (!m_pendingRestart) {
            m_deferTimer->stop();
            return;
        }
        checkServerBusy();
    });

    // 轮询本机是否正被远端观看/控制，用于在被控端屏幕顶部显示「正在被控」快捷条
    m_sessionTimer = new QTimer(this);
    m_sessionTimer->setInterval(2000);
    connect(m_sessionTimer, &QTimer::timeout, this, &SunshineHost::pollSession);
    m_sessionTimer->start();
}

void SunshineHost::pollSession()
{
    if (!running()) {
        setSessionActive(false);
        return;
    }
    if (m_sessionProbe)
        return;
    if (!m_localProbe)
        m_localProbe = privateNetworkManager(this);
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:47989/serverinfo")));
    req.setTransferTimeout(1200);
    QNetworkReply *reply = m_localProbe->get(req);
    m_sessionProbe = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (m_sessionProbe == reply)
            m_sessionProbe = nullptr;
        reply->deleteLater();
        const bool busy = reply->error() == QNetworkReply::NoError
            && reply->readAll().contains("SUNSHINE_SERVER_BUSY");
        setSessionActive(running() && !m_busy && busy);
    });
}

void SunshineHost::setSessionActive(bool active)
{
    if (m_sessionActive == active)
        return;
    m_sessionActive = active;
    emit activeSessionChanged(active);
}

SunshineHost::~SunshineHost()
{
#ifdef Q_OS_WIN
    if (m_winProc) {
        shutdown();
        return;
    }
#endif
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        m_proc->waitForFinished(3000);
    }
}

QString SunshineHost::binary() const
{
    const QString bundled = findTool(QStringLiteral("sunshine"));
    return bundled;
}

QString SunshineHost::configDir() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("sunshine"));
}

QString SunshineHost::configPath() const
{
    return QDir(configDir()).filePath(QStringLiteral("sunshine.conf"));
}

QString SunshineHost::statePath() const
{
    return QDir(configDir()).filePath(QStringLiteral("sunshine_state.json"));
}

QString SunshineHost::logPath() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("sunshine-host.log"));
}

bool SunshineHost::running() const
{
    if (hostAlive())
        return true;
    // 端口状态由异步探测维护，4 秒刷新不再同步阻塞
    return m_portUp;
}

bool SunshineHost::hostAlive() const
{
#ifdef Q_OS_WIN
    if (m_winProc)
        return true;
#endif
    return m_proc && m_proc->state() != QProcess::NotRunning;
}

#ifdef Q_OS_WIN
void SunshineHost::reapHostWindows()
{
    if (!m_winProc)
        return;
    HANDLE proc = static_cast<HANDLE>(m_winProc);
    if (WaitForSingleObject(proc, 0) != WAIT_OBJECT_0)
        return;
    DWORD code = 0;
    GetExitCodeProcess(proc, &code);
    CloseHandle(proc);
    m_winProc = nullptr;
    m_winPid = 0;
    if (m_procWatch)
        m_procWatch->stop();
    qInfo().noquote() << "被控端进程已退出" << static_cast<int>(code);
    emit changed();
}

bool SunshineHost::launchHostWindows(const QString &exe, QString *detail)
{
    const std::wstring wfile = QDir::toNativeSeparators(exe).toStdWString();
    // 配置路径可能含空格，参数里显式加引号
    const std::wstring wparams =
        QStringLiteral("\"%1\" system_tray=false")
            .arg(QDir::toNativeSeparators(configPath()))
            .toStdWString();
    const std::wstring wdir =
        QDir::toNativeSeparators(QFileInfo(exe).absolutePath()).toStdWString();

    // 子进程不继承 UIAccess，被控端必须自己走 ShellExecute → AppInfo 校验
    // （清单 uiAccess="true" + 受信任证书签名 + Program Files 安全目录）才会被授予
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_NO_CONSOLE;
    sei.lpVerb = L"open";
    sei.lpFile = wfile.c_str();
    sei.lpParameters = wparams.c_str();
    sei.lpDirectory = wdir.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        const DWORD err = GetLastError();
        qWarning().noquote() << "ShellExecuteEx 启动被控端失败，错误码" << static_cast<int>(err);
        return false;
    }

    m_winProc = sei.hProcess;
    m_winPid = static_cast<qint64>(GetProcessId(sei.hProcess));
    if (!m_procWatch) {
        m_procWatch = new QTimer(this);
        m_procWatch->setInterval(300);
        connect(m_procWatch, &QTimer::timeout, this, &SunshineHost::reapHostWindows);
    }
    m_procWatch->start();
    qInfo().noquote() << "被控端进程权限状态:" << childTokenState(m_winPid);
    return true;
}
#endif

QString SunshineHost::configuredHostCert() const
{
    // 证书放在 identity/ 下由 Sunshine 首次启动生成，路径稳定，便于上报公钥
    if (m_identity)
        return m_identity->hostCertPath();
    return QDir(configDir()).filePath(QStringLiteral("cert.pem"));
}

QString SunshineHost::configuredHostKey() const
{
    if (m_identity)
        return m_identity->hostKeyPath();
    return QDir(configDir()).filePath(QStringLiteral("pkey.pem"));
}

bool SunshineHost::ensureCredentials(QString *detail)
{
    if (binary().isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    // 口令来自账号登录，安装包/代码里都没有固定凭据
    const QString pass = pairKey();
    if (pass.isEmpty()) {
        *detail = QStringLiteral("尚未登录账号，缺少配对口令");
        return false;
    }

    // 配置、证书、状态、日志全部放在用户可写目录，避免 Windows 普通用户往 Program Files/ProgramData 写
    QDir().mkpath(configDir());
    const QString conf = configPath();
    const QDir dir(configDir());

    // 保留用户在 Web 设置里改过的其它配置，只覆盖本程序托管的路径
    QStringList lines;
    QFile existingConf(conf);
    if (existingConf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString text = QString::fromUtf8(existingConf.readAll());
        for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            lines.append(line);
    }
    upsertConfLine(lines, QStringLiteral("file_state"), statePath());
    upsertConfLine(lines, QStringLiteral("credentials_file"), statePath());
    upsertConfLine(lines, QStringLiteral("pkey"), configuredHostKey());
    upsertConfLine(lines, QStringLiteral("cert"), configuredHostCert());
    upsertConfLine(lines, QStringLiteral("file_apps"), dir.filePath(QStringLiteral("apps.json")));
    upsertConfLine(lines, QStringLiteral("log_path"), dir.filePath(QStringLiteral("sunshine.log")));
    applyDisplaySettingsToConf(lines);

    QFile confOut(conf);
    if (!confOut.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        *detail = QStringLiteral("写入被控端配置失败");
        return false;
    }
    confOut.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
    confOut.close();

    QDir().mkpath(QFileInfo(configuredHostKey()).absolutePath());
    if (QFile::exists(configuredHostKey()))
        QFile::setPermissions(configuredHostKey(), QFile::ReadOwner | QFile::WriteOwner);

    // 保留原始凭据一次，便于回退
    const QString path = statePath();
    const QString backup = path + QStringLiteral(".orig");
    if (QFile::exists(path) && !QFile::exists(backup))
        QFile::copy(path, backup);

    // 直接按 Sunshine 格式写入（SHA256(password + salt) 大写十六进制），
    // 避免命令行 --creds 在进程列表中明文暴露全账号共享的 pairkey
    QJsonObject obj;
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(existing.readAll());
        if (doc.isObject())
            obj = doc.object();
    }

    // 口令没变就沿用旧 salt：每次重启都换盐会让状态文件无谓抖动，也会踢掉 Web 会话
    const QString oldSalt = obj.value(QStringLiteral("salt")).toString();
    const QString oldPass = obj.value(QStringLiteral("password")).toString();
    QByteArray salt;
    if (oldSalt.size() == 16 && !oldPass.isEmpty()) {
        QByteArray old = QCryptographicHash::hash(pass.toUtf8() + oldSalt.toLatin1(),
                                                  QCryptographicHash::Sha256);
        std::reverse(old.begin(), old.end());
        if (old.toHex().toUpper() == oldPass.toLatin1())
            salt = oldSalt.toLatin1();
    }
    if (salt.isEmpty()) {
        static const char kAlphabet[] =
            "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
        salt = QByteArray(16, '\0');
        auto *rng = QRandomGenerator::system();
        for (int i = 0; i < salt.size(); ++i)
            salt[i] = kAlphabet[rng->bounded(int(sizeof(kAlphabet) - 1))];
    }

    // Sunshine 的 hex 输出按字节逆序（util::hex 默认 rev=false），这里必须同样反转
    QByteArray digest = QCryptographicHash::hash(
        pass.toUtf8() + salt, QCryptographicHash::Sha256);
    std::reverse(digest.begin(), digest.end());
    const QByteArray hash = digest.toHex().toUpper();
    obj.insert(QStringLiteral("username"), QString::fromLatin1(kUser));
    obj.insert(QStringLiteral("salt"), QString::fromLatin1(salt));
    obj.insert(QStringLiteral("password"), QString::fromLatin1(hash));

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *detail = QStringLiteral("写入被控端凭据失败");
        return false;
    }
    out.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    out.close();

    // 主机身份与同账号信任名单一起写进状态文件
    writeTrustState(m_identity ? m_identity->peers() : QVector<PeerDevice>{});
    return true;
}

bool SunshineHost::writeTrustState(const QVector<PeerDevice> &peers)
{
    const QString path = statePath();
    QJsonObject obj = readStateObject(path);
    obj.insert(QStringLiteral("root"),
               trustedRoot(obj.value(QStringLiteral("root")).toObject(), peers,
                           m_identity ? m_identity->hostUniqueId() : QString()));
    if (!writeStateObject(path, obj)) {
        qWarning().noquote() << "写入被控端状态失败:" << path;
        return false;
    }
    return true;
}

void SunshineHost::applyTrustedDevices(const QVector<PeerDevice> &peers)
{
    // peers 为空也要执行：账号下设备被全部解绑时要清掉残留的 named_devices
    if (!m_identity || pairKey().isEmpty())
        return;

    const QString path = statePath();
    QJsonObject obj = readStateObject(path);
    const QJsonObject oldRoot = obj.value(QStringLiteral("root")).toObject();
    const QJsonObject root = trustedRoot(oldRoot, peers, m_identity->hostUniqueId());

    // 先算后比：没变就不落盘、也不重启（同步每 60 秒一次，状态文件不该被反复重写）
    if (QJsonDocument(canonicalRoot(root)).toJson(QJsonDocument::Compact)
        == QJsonDocument(canonicalRoot(oldRoot)).toJson(QJsonDocument::Compact)) {
        return;
    }

    obj.insert(QStringLiteral("root"), root);
    if (!writeStateObject(path, obj)) {
        qWarning().noquote() << "写入被控端状态失败:" << path;
        return;
    }

    if (!running() || m_busy)
        return;

    if (peers.isEmpty()) {
        // 权限要立刻回收（全部解绑、切服），不等人
        restartHost();
        return;
    }
    // 名单变了但可能正有人在串流：本轮先探测，忙就挂到空闲再重载
    checkServerBusy();
}

void SunshineHost::applyDisplayConfig()
{
    QDir().mkpath(configDir());
    const QString conf = configPath();
    QByteArray oldData;
    QStringList lines;
    QFile existingConf(conf);
    if (existingConf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        oldData = existingConf.readAll();
        const QString text = QString::fromUtf8(oldData);
        for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            lines.append(line);
    }
    applyDisplaySettingsToConf(lines);
    const QByteArray newData = lines.join(QLatin1Char('\n')).toUtf8() + '\n';
    if (newData == oldData)
        return;

    QFile confOut(conf);
    if (!confOut.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        qWarning().noquote() << "写入被控端显示配置失败:" << conf;
        return;
    }
    confOut.write(newData);
    confOut.close();

    if (running() && !m_busy)
        checkServerBusy();
}

void SunshineHost::checkServerBusy()
{
    if (!running()) {
        stopDeferredRestart();
        return;
    }
    if (m_busy)
        return;

    if (!m_localProbe)
        m_localProbe = privateNetworkManager(this); // 本机回环，禁用系统代理

    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:47989/serverinfo")));
    req.setTransferTimeout(1500);
    QNetworkReply *reply = m_localProbe->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const bool busy = reply->error() == QNetworkReply::NoError
            && reply->readAll().contains("SUNSHINE_SERVER_BUSY");
        if (busy) {
            // 有活跃串流：挂起重启，定时器下一轮再看；探测失败按空闲处理，保持原有行为
            m_pendingRestart = true;
            if (!m_deferTimer->isActive())
                m_deferTimer->start();
            return;
        }
        stopDeferredRestart();
        if (running() && !m_busy)
            restartHost();
    });
}

void SunshineHost::stopDeferredRestart()
{
    m_pendingRestart = false;
    if (m_deferTimer)
        m_deferTimer->stop();
}

void SunshineHost::restartHost()
{
    m_busy = true;
    stopDeferredRestart();
    stopHost();
    QTimer::singleShot(300, this, [this] {
        QString err;
        if (!ensureCredentials(&err) || !startHost(&err)) {
            finishToggle(true, false, err);
            return;
        }
        pollPort(0);
    });
}


void SunshineHost::stopSystemServiceAsync(std::function<void()> then)
{
#ifdef Q_OS_WIN
    then();
#else
    auto *check = new QProcess(this);
    check->setProgram(QStringLiteral("systemctl"));
    check->setArguments({QStringLiteral("is-active"), QStringLiteral("sunshine")});
    check->setProcessChannelMode(QProcess::MergedChannels);
    connect(check, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, check, then](int, QProcess::ExitStatus) {
        const QByteArray out = check->readAll().trimmed();
        check->deleteLater();
        if (out != QByteArrayLiteral("active")) {
            then(); // 系统服务本来就没跑
            return;
        }
        auto *stop = new QProcess(this);
        stop->setProgram(QStringLiteral("sudo"));
        stop->setArguments({QStringLiteral("-n"), QStringLiteral("systemctl"),
                            QStringLiteral("stop"), QStringLiteral("sunshine")});
        stop->setProcessChannelMode(QProcess::MergedChannels);
        connect(stop, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, stop, then](int, QProcess::ExitStatus) {
            stop->deleteLater();
            then();
        });
        stop->start();
    });
    check->start();
#endif
}

void SunshineHost::pollPort(int attempt)
{
    if (!hostAlive()) {
        finishToggle(true, false, QStringLiteral("被控组件启动失败"));
        return;
    }
    if (attempt >= 60) {
        stopHost();
        finishToggle(true, false, QStringLiteral("被控组件没有就绪，见 %1").arg(logPath()));
        return;
    }

    auto *sock = new QTcpSocket(this);
    connect(sock, &QTcpSocket::connected, this, [this, sock] {
        sock->disconnect(this);
        sock->deleteLater();
        m_portUp = true;
        finishToggle(true, true, QString());
    });
    connect(sock, &QTcpSocket::errorOccurred, this,
            [this, sock, attempt](QAbstractSocket::SocketError) {
        sock->deleteLater();
        QTimer::singleShot(250, this, [this, attempt] { pollPort(attempt + 1); });
    });
    sock->connectToHost(QStringLiteral("127.0.0.1"), 47989);
}

void SunshineHost::finishToggle(bool on, bool ok, const QString &error)
{
    m_busy = false;
    if (!ok)
        m_lastError = error;
    if (!on)
        m_portUp = false;
    emit changed();
    emit toggleFinished(on, ok, error);
}

bool SunshineHost::startHost(QString *detail)
{
    const QString exe = binary();
    if (exe.isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    QDir().mkpath(QFileInfo(logPath()).absolutePath());
    rotateIfLarge(logPath(), 10 * 1024 * 1024);

#ifdef Q_OS_WIN
    // 被控端自己必须拿到 UIAccess（TokenUIAccess 不随子进程继承），
    // 只能经 ShellExecuteEx → AppInfo 校验后启动；失败则退回普通子进程保底串流
    if (launchHostWindows(exe, detail))
        return true;
    qWarning().noquote() << "被控端未能以 UIAccess 启动，退回普通子进程:" << *detail;
#endif

    m_proc = new QProcess(this);
    m_proc->setProgram(exe);
    // system_tray=false：被控端由主程序托管，不再单独占一个系统托盘图标
    m_proc->setArguments({configPath(), QStringLiteral("system_tray=false")});
    // 被控端要按自己所在目录找 assets，工作目录必须跟着走
    m_proc->setWorkingDirectory(QFileInfo(exe).absolutePath());
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    m_proc->setStandardOutputFile(logPath(), QIODevice::Append);
    connect(m_proc, &QProcess::finished, this, [this](int code) {
        Q_UNUSED(code);
        m_proc->deleteLater();
        m_proc = nullptr;
        emit changed();
    });
    m_proc->start();
    if (!m_proc->waitForStarted(5000)) {
        *detail = QStringLiteral("被控组件启动失败");
        m_proc->deleteLater();
        m_proc = nullptr;
        return false;
    }
#ifdef Q_OS_WIN
    qInfo().noquote() << "被控端进程权限状态:" << childTokenState(m_proc->processId());
#endif
    return true;
}

void SunshineHost::stopHost()
{
    stopDeferredRestart();
    setSessionActive(false);
#ifdef Q_OS_WIN
    if (m_winProc) {
        if (m_procWatch)
            m_procWatch->stop();
        HANDLE proc = static_cast<HANDLE>(m_winProc);
        const DWORD pid = static_cast<DWORD>(m_winPid);
        m_winProc = nullptr;
        m_winPid = 0;
        requestGracefulClose(pid);
        QTimer::singleShot(3000, this, [proc] {
            if (WaitForSingleObject(proc, 0) == WAIT_TIMEOUT)
                TerminateProcess(proc, 0);
            CloseHandle(proc);
        });
    }
#endif
    if (m_proc) {
        QProcess *proc = m_proc;
        m_proc = nullptr;
        proc->disconnect(this);
        if (proc->state() == QProcess::NotRunning) {
            proc->deleteLater();
        } else {
            connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    proc, &QObject::deleteLater);
            proc->terminate();
            QTimer::singleShot(3000, proc, [proc] {
                if (proc->state() != QProcess::NotRunning)
                    proc->kill();
            });
        }
    }
    m_portUp = false;
}

void SunshineHost::shutdown()
{
#ifdef Q_OS_WIN
    if (m_winProc) {
        if (m_procWatch)
            m_procWatch->stop();
        HANDLE proc = static_cast<HANDLE>(m_winProc);
        const DWORD pid = static_cast<DWORD>(m_winPid);
        m_winProc = nullptr;
        m_winPid = 0;
        requestGracefulClose(pid);
        if (WaitForSingleObject(proc, 3000) == WAIT_TIMEOUT) {
            TerminateProcess(proc, 0);
            WaitForSingleObject(proc, 1000);
        }
        CloseHandle(proc);
        m_portUp = false;
    }
#endif
    if (!m_proc)
        return;
    QProcess *proc = m_proc;
    m_proc = nullptr;
    proc->disconnect(this);
    proc->terminate();
    if (!proc->waitForFinished(3000)) {
        proc->kill();
        proc->waitForFinished(1000);
    }
    proc->deleteLater();
    m_portUp = false;
}

void SunshineHost::setEnabled(bool on)
{
    if (m_busy)
        return;

    m_lastError.clear();
    if (!on) {
        stopHost();
        m_busy = false;
        m_portUp = false;
        emit changed();
        emit toggleFinished(false, true, QString());
        return;
    }

    m_busy = true;
    QString detail;
    // 先备好凭据再动系统服务：没登录/没口令时不要影响机器上已有的 Sunshine
    if (!ensureCredentials(&detail)) {
        finishToggle(true, false, detail);
        return;
    }
    stopSystemServiceAsync([this] {
        QString err;
        if (!startHost(&err)) {
            finishToggle(true, false, err);
            return;
        }
        pollPort(0);
    });
}
