#include "AccountCert.h"
#include "DeviceIdentity.h"

#include "Tailnet.h"

#include <QCryptographicHash>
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
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUuid>
#include <QUrl>

#include <algorithm>

namespace {

QString newUuid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// 静态解析设备列表时也要知道本机 ID，避免把调用方自己当成对端
QString readSelfDeviceId()
{
    const QString path =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
            .filePath(QStringLiteral("identity/device_id"));
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromLatin1(f.readAll()).trimmed();
}

} // namespace

DeviceIdentity::DeviceIdentity(QObject *parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
    // 与登录链路保持一致，沿用系统代理（部分网络只能经代理访问 VPS）；
    // 只有 100.64.x.x 私网探测才用 privateNetworkManager() 显式禁用代理
    const QSettings settings;
    const QString user = settings.value(QStringLiteral("account/username")).toString();
    if (user == settings.value(QStringLiteral("account/token_user")).toString())
        m_token = settings.value(QStringLiteral("account/token")).toString();
    // 先把本机设备 ID 落盘，parseDevices 才有依据把自己从信任名单里排除
    deviceId();
    loadCache();
}

QString DeviceIdentity::dir() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("identity"));
}

QString DeviceIdentity::deviceId()
{
    const QString path = QDir(dir()).filePath(QStringLiteral("device_id"));
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const QString id = QString::fromLatin1(f.readAll()).trimmed();
        if (!id.isEmpty())
            return id;
    }
    const QString id = newUuid();
    writePrivate(path, id.toLatin1());
    return id;
}

QString DeviceIdentity::hostUniqueId()
{
    const QString path = QDir(dir()).filePath(QStringLiteral("host_uniqueid"));
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const QString id = QString::fromLatin1(f.readAll()).trimmed();
        if (!id.isEmpty())
            return id;
    }
    // Sunshine 用 root.uniqueid 标识主机；Moonlight 的主机记录也按它做 uuid
    const QString id = newUuid();
    writePrivate(path, id.toLatin1());
    return id;
}

QString DeviceIdentity::hostCertPath() const
{
    return QDir(dir()).filePath(QStringLiteral("host.pem"));
}

QString DeviceIdentity::hostKeyPath() const
{
    return QDir(dir()).filePath(QStringLiteral("host.key"));
}

QString DeviceIdentity::clientCertPem()
{
    return readPem(QDir(dir()).filePath(QStringLiteral("client.pem")));
}

QString DeviceIdentity::clientKeyPem()
{
    const QString path = QDir(dir()).filePath(QStringLiteral("client.key"));
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    return QString::fromUtf8(f.readAll());
}

QString DeviceIdentity::readPem(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray data = f.readAll();
    if (!data.contains("-----BEGIN CERTIFICATE-----"))
        return QString();
    return QString::fromUtf8(data);
}

bool DeviceIdentity::writePrivate(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    // 私钥和固定标识只允许本用户读写；QSaveFile 原子替换避免写一半崩溃留下坏私钥
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    f.write(data);
    return f.commit();
}

void DeviceIdentity::setToken(const QString &token)
{
    // 换号或登出：旧账号的设备公钥不能再被当成当前账号写进本机 Sunshine
    const QSettings settings;
    const QString user = settings.value(QStringLiteral("account/username")).toString();
    const QString owner = settings.value(QStringLiteral("identity/devices_user")).toString();
    if (token.isEmpty() || owner != user) {
        m_peers.clear();
        QSettings cache;
        cache.remove(QStringLiteral("identity/devices"));
        cache.remove(QStringLiteral("identity/devices_user"));
    }
    m_token = token;
    m_clock.invalidate();
}

QString DeviceIdentity::moonlightDir() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("moonlight"));
}

QString DeviceIdentity::moonlightConfPath() const
{
    // Moonlight 便携模式（cwd 下有 portable.dat）把配置写在 <cwd>/<组织名>/Moonlight.ini，
    // 与用户系统里独立安装的官方 Moonlight 完全隔离
    return QDir(moonlightDir())
        .filePath(QStringLiteral("Moonlight Game Streaming Project/Moonlight.ini"));
}

bool DeviceIdentity::ensureClientIdentity(QString *error)
{
    const QString certPath = QDir(dir()).filePath(QStringLiteral("client.pem"));
    const QString keyPath = QDir(dir()).filePath(QStringLiteral("client.key"));
    const QString markerPath = QDir(dir()).filePath(QStringLiteral("client_cert_source"));
    if (error) error->clear();

    // 账号统一客户端证书：同一 pairkey 派生出的证书在所有设备、每次重装后完全相同，
    // Sunshine named_devices 名单恒定不再变动，不需要为换证书重启 Sunshine。
    const QString pk = pairKey();
    if (!pk.isEmpty()) {
        const QByteArray expectedMark = QCryptographicHash::hash(
            QByteArray("account-cert-v1:") + pk.toUtf8(), QCryptographicHash::Sha256).toHex();
        QByteArray savedMark;
        QFile mf(markerPath);
        if (mf.open(QIODevice::ReadOnly))
            savedMark = mf.readAll().trimmed();

        if (savedMark == expectedMark
            && !readPem(certPath).isEmpty() && QFile::exists(keyPath)) {
            return true;
        }

        const AccountCert::Identity id = AccountCert::derive(pk);
        if (!id.ok || id.certPem.isEmpty() || id.keyPem.isEmpty()) {
            if (error) *error = QStringLiteral("账号证书派生失败");
            return false;
        }
        if (!writePrivate(certPath, id.certPem.toUtf8())
            || !writePrivate(keyPath, id.keyPem.toUtf8())
            || !writePrivate(markerPath, expectedMark)) {
            if (error) *error = QStringLiteral("写入统一账号证书失败");
            return false;
        }
        return true;
    }

    // 尚未拿到 pairkey（例如离线先启动）：沿用已有证书或回退旧随机证书生成路径
    if (!readPem(certPath).isEmpty() && QFile::exists(keyPath))
        return true;

    const QString moonlight = findTool(QStringLiteral("moonlight"));
    if (moonlight.isEmpty()) {
        *error = QStringLiteral("缺少 moonlight 组件");
        return false;
    }

    QDir().mkpath(moonlightDir());
    QFile marker(QDir(moonlightDir()).filePath(QStringLiteral("portable.dat")));
    if (!marker.exists() && marker.open(QIODevice::WriteOnly))
        marker.close();

    // 借随包 Moonlight 的 OpenSSL 生成客户端密钥对（首次运行即写入隔离配置），
    // 私钥只落在本机，之后由这里接管路径
    QProcess proc;
    proc.setProgram(moonlight);
    proc.setWorkingDirectory(moonlightDir());
    QStringList args;
#ifndef Q_OS_WIN
    // 无图形会话的机器上跑一次无头实例，只为让 Moonlight 生成身份文件
    if (qEnvironmentVariableIsEmpty("DISPLAY") && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
        args << QStringLiteral("-platform") << QStringLiteral("offscreen");
#endif
    args << QStringLiteral("list"); // 缺 host 参数会直接退出，但身份在这一步之前已生成
    proc.setArguments(args);
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(5000)) {
        *error = QStringLiteral("无法启动串流组件生成证书");
        return false;
    }
    proc.waitForFinished(20000);

    const QSettings conf(moonlightConfPath(), QSettings::IniFormat);
    const QByteArray cert = conf.value(QStringLiteral("certificate")).toByteArray();
    const QByteArray key = conf.value(QStringLiteral("key")).toByteArray();
    if (cert.isEmpty() || key.isEmpty()) {
        *error = QStringLiteral("串流组件未能生成客户端证书");
        return false;
    }
    if (!writePrivate(certPath, cert) || !writePrivate(keyPath, key)) {
        *error = QStringLiteral("写入本机证书失败");
        return false;
    }
    return true;
}

void DeviceIdentity::sync(bool force)
{
    if (m_syncing)
        return;

    const QSettings settings;
    if (m_token.isEmpty()) {
        const QString user = settings.value(QStringLiteral("account/username")).toString();
        if (user == settings.value(QStringLiteral("account/token_user")).toString())
            m_token = settings.value(QStringLiteral("account/token")).toString();
    }
    if (m_token.isEmpty())
        return; // 未登录，不需要公钥同步

    // 设备表变化不频繁，普通刷新 60 秒一次即可
    if (!force && m_clock.isValid() && m_clock.elapsed() < 60000)
        return;
    m_clock.start();

    QString error;
    if (!ensureClientIdentity(&error)) {
        emit syncFinished(false, error);
        return;
    }
    // 纯主控端没有 host.pem 也要同步：先把自己的客户端公钥与设备表拉回来，
    // 以后开启被控时 Sunshine 生成证书后下一轮自然补传
    upload();
}

void DeviceIdentity::upload()
{
    m_syncing = true;

    const QString hostCert = readPem(hostCertPath());
    QFile keyFile(hostKeyPath());
    if (keyFile.exists())
        keyFile.setPermissions(QFile::ReadOwner | QFile::WriteOwner);

    QJsonObject body;
    body.insert(QStringLiteral("device_id"), deviceId());
    body.insert(QStringLiteral("hostname"), QSysInfo::machineHostName());
    body.insert(QStringLiteral("client_cert"), clientCertPem());
    body.insert(QStringLiteral("host_cert"), hostCert);
    // 没有主机证书就不上报主机标识，避免对端把它当成一台可被控的机器
    body.insert(QStringLiteral("host_uniqueid"),
                hostCert.isEmpty() ? QString() : hostUniqueId());

    QNetworkRequest req(QUrl(authdUrl() + QStringLiteral("/authd/v1/devices/certs")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    req.setTransferTimeout(15000);

    QNetworkReply *reply = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_syncing = false;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        if (code != 200) {
            emit syncFinished(false,
                              code == 401 ? QStringLiteral("登录已过期，请重新登录")
                                          : QStringLiteral("公钥同步失败（HTTP %1）").arg(code));
            return;
        }
        m_peers = parseDevices(QJsonDocument::fromJson(data).object());
        saveCache();
        emit devicesUpdated();
        emit syncFinished(true, QString());
    });
}

const PeerDevice *DeviceIdentity::peerFor(const QString &ip, const QString &hostname) const
{
    Q_UNUSED(ip);
    if (hostname.isEmpty())
        return nullptr;
    const PeerDevice *found = nullptr;
    for (const PeerDevice &peer : m_peers) {
        if (peer.hostname.compare(hostname, Qt::CaseInsensitive) != 0)
            continue;
        if (found)
            return nullptr; // 同名多台，交给 serverinfo 的 uniqueid 精确匹配
        found = &peer;
    }
    return found;
}

const PeerDevice *DeviceIdentity::peerByUniqueId(const QString &uniqueId) const
{
    if (uniqueId.isEmpty())
        return nullptr;
    for (const PeerDevice &peer : m_peers) {
        if (peer.hostUniqueId == uniqueId)
            return &peer;
    }
    return nullptr;
}

bool DeviceIdentity::prepareMoonlight(const PeerDevice &peer, const QString &ip, QString *error)
{
    if (!ensureClientIdentity(error))
        return false;

    const QString cert = clientCertPem();
    const QString key = clientKeyPem();
    if (cert.isEmpty() || key.isEmpty()) {
        *error = QStringLiteral("本机证书不完整");
        return false;
    }
    if (peer.hostCert.isEmpty() || peer.hostUniqueId.isEmpty()) {
        *error = QStringLiteral("对端尚未同步主机公钥");
        return false;
    }

    // 脏检查：同一主机的证书、IP、名称均未变更且配置文件存在时跳过整份 Moonlight.ini 重写与 sync
    QCryptographicHash digest(QCryptographicHash::Sha256);
    digest.addData(cert.toUtf8());
    digest.addData("\n");
    digest.addData(key.toUtf8());
    digest.addData("\n");
    digest.addData(peer.hostname.toUtf8());
    digest.addData("\n");
    digest.addData(peer.hostUniqueId.toUtf8());
    digest.addData("\n");
    digest.addData(ip.toUtf8());
    digest.addData("\n");
    digest.addData(peer.hostCert.toUtf8());
    const QByteArray fp = digest.result();
    const QString cacheKey = peer.hostUniqueId.isEmpty() ? ip : peer.hostUniqueId;
    const QString confPath = moonlightConfPath();
    if (m_moonlightHashes.value(cacheKey) == fp && QFileInfo::exists(confPath)) {
        return true;
    }

    QDir().mkpath(moonlightDir());
    QFile marker(QDir(moonlightDir()).filePath(QStringLiteral("portable.dat")));
    if (!marker.exists() && marker.open(QIODevice::WriteOnly))
        marker.close();

    QSettings conf(confPath, QSettings::IniFormat);
    conf.setValue(QStringLiteral("certificate"), cert.toUtf8());
    conf.setValue(QStringLiteral("key"), key.toUtf8());
    // 关闭 Moonlight 的配置告警弹窗：远控必须带 --absolute-mouse，会触发“远程桌面鼠标模式”告警，
    // Moonlight 的 QML 会等告警 toast（3s）+ 500ms 才启动串流，导致桌面端点到连上后干等约 3.5 秒。
    conf.setValue(QStringLiteral("confwarnings"), false);

    QVector<QVariantMap> hosts;
    int count = conf.beginReadArray(QStringLiteral("hosts"));
    for (int i = 0; i < count; ++i) {
        conf.setArrayIndex(i);
        QVariantMap entry;
        for (const QString &k : conf.childKeys())
            entry.insert(k, conf.value(k));
        hosts.append(entry);
    }
    conf.endArray();

    QVariantMap target;
    target.insert(QStringLiteral("hostname"),
                  peer.hostname.isEmpty() ? ip : peer.hostname);
    target.insert(QStringLiteral("customname"), false);
    target.insert(QStringLiteral("uuid"), peer.hostUniqueId);
    target.insert(QStringLiteral("mac"), QByteArray());
    target.insert(QStringLiteral("localaddress"), ip);
    target.insert(QStringLiteral("localport"), 47989);
    target.insert(QStringLiteral("remoteaddress"), QString());
    target.insert(QStringLiteral("remoteport"), 47989);
    target.insert(QStringLiteral("ipv6address"), QString());
    target.insert(QStringLiteral("ipv6port"), 47989);
    target.insert(QStringLiteral("manualaddress"), ip);
    target.insert(QStringLiteral("manualport"), 47989);
    target.insert(QStringLiteral("srvcert"), peer.hostCert.toUtf8());
    target.insert(QStringLiteral("nvidiasw"), false);

    bool replaced = false;
    for (QVariantMap &entry : hosts) {
        if (entry.value(QStringLiteral("uuid")).toString() == peer.hostUniqueId
            || entry.value(QStringLiteral("manualaddress")).toString() == ip) {
            entry = target;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        hosts.append(target);

    conf.remove(QStringLiteral("hosts"));
    conf.beginWriteArray(QStringLiteral("hosts"), hosts.size());
    for (int i = 0; i < hosts.size(); ++i) {
        conf.setArrayIndex(i);
        const QVariantMap &entry = hosts.at(i);
        for (auto it = entry.cbegin(); it != entry.cend(); ++it)
            conf.setValue(it.key(), it.value());
    }
    conf.endArray();
    conf.sync();

    if (conf.status() != QSettings::NoError) {
        *error = QStringLiteral("写入串流配置失败");
        return false;
    }
    m_moonlightHashes.insert(cacheKey, fp);
    return true;
}

QVector<PeerDevice> DeviceIdentity::parseDevices(const QJsonObject &root)
{
    QVector<PeerDevice> out;
    const QJsonArray list = root.value(QStringLiteral("devices")).toArray();
    const QString selfId = readSelfDeviceId();
    out.reserve(list.size());
    for (const QJsonValue &value : list) {
        const QJsonObject obj = value.toObject();
        PeerDevice peer;
        peer.deviceId = obj.value(QStringLiteral("device_id")).toString();
        peer.hostname = obj.value(QStringLiteral("hostname")).toString();
        peer.clientCert = obj.value(QStringLiteral("client_cert")).toString();
        peer.hostCert = obj.value(QStringLiteral("host_cert")).toString();
        peer.hostUniqueId = obj.value(QStringLiteral("host_uniqueid")).toString();
        // 同账号接口会把调用方自己也返回；自己既不能连自己，也不该进 Sunshine 信任名单
        if (!peer.deviceId.isEmpty() && peer.deviceId != selfId)
            out.append(peer);
    }
    // 服务端按 map 遍历返回，顺序随机；这里按设备 ID 排稳，避免把“顺序变了”误判成“名单变了”
    std::sort(out.begin(), out.end(), [](const PeerDevice &a, const PeerDevice &b) {
        return a.deviceId < b.deviceId;
    });
    return out;
}

void DeviceIdentity::loadCache()
{
    const QSettings settings;
    const QString user = settings.value(QStringLiteral("account/username")).toString();
    const QString owner = settings.value(QStringLiteral("identity/devices_user")).toString();
    if (user.isEmpty() || owner != user)
        return; // 缓存属于别的账号（或尚未同步过），不能拿来用
    const QByteArray raw = settings.value(QStringLiteral("identity/devices")).toByteArray();
    if (raw.isEmpty())
        return;
    m_peers = parseDevices(QJsonDocument::fromJson(raw).object());
}

void DeviceIdentity::saveCache()
{
    const QSettings settings;
    const QString user = settings.value(QStringLiteral("account/username")).toString();
    QJsonArray list;
    for (const PeerDevice &peer : m_peers) {
        QJsonObject obj;
        obj.insert(QStringLiteral("device_id"), peer.deviceId);
        obj.insert(QStringLiteral("hostname"), peer.hostname);
        obj.insert(QStringLiteral("client_cert"), peer.clientCert);
        obj.insert(QStringLiteral("host_cert"), peer.hostCert);
        obj.insert(QStringLiteral("host_uniqueid"), peer.hostUniqueId);
        list.append(obj);
    }
    QJsonObject root;
    root.insert(QStringLiteral("devices"), list);
    const QByteArray raw = QJsonDocument(root).toJson(QJsonDocument::Compact);

    QSettings cache;
    // 60 秒一次的同步大多数时候没有变化，别为了写而写
    if (cache.value(QStringLiteral("identity/devices_user")).toString() == user
        && cache.value(QStringLiteral("identity/devices")).toByteArray() == raw) {
        return;
    }
    cache.setValue(QStringLiteral("identity/devices"), raw);
    cache.setValue(QStringLiteral("identity/devices_user"), user);
}
