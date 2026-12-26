#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

class QJsonObject;
class QNetworkAccessManager;

// 同账号内一台设备的公开信息：只含公钥证书，私钥始终留在各自机器上
struct PeerDevice {
    QString deviceId;
    QString hostname;
    QString clientCert;
    QString hostCert;
    QString hostUniqueId;
};

// 本机身份：device_id、客户端/被控端证书与 Sunshine root.uniqueid。
// 证书由随包组件首次运行时生成（Moonlight 生成客户端密钥对、Sunshine 生成被控端密钥对），
// 这里只负责落盘、上报公钥、缓存同账号设备表，绝不把私钥发出去。
class DeviceIdentity : public QObject {
    Q_OBJECT

public:
    explicit DeviceIdentity(QObject *parent = nullptr);

    QString dir() const;
    QString deviceId();
    QString hostUniqueId();

    // 被控端证书路径：sunshine.conf 的 pkey/cert 指到这里，由 Sunshine 首次启动时生成
    QString hostCertPath() const;
    QString hostKeyPath() const;

    QString clientCertPem();
    QString clientKeyPem();

    // 登录下发的会话令牌，用于公钥同步接口
    void setToken(const QString &token);
    QString token() const { return m_token; }

    // 上报本机公钥并拉取同账号设备表；未登录或证书未就绪时安静跳过
    void sync(bool force = false);
    bool syncing() const { return m_syncing; }

    QVector<PeerDevice> peers() const { return m_peers; }
    // 按 tailnet IP + 主机名匹配目标设备；同名多台时返回 nullptr
    const PeerDevice *peerFor(const QString &ip, const QString &hostname) const;
    // 同名多台时用 serverinfo 的 uniqueid 精确匹配
    const PeerDevice *peerByUniqueId(const QString &uniqueId) const;

    // 把本机客户端证书与本机对目标主机的信任写进隔离的 Moonlight 配置
    bool prepareMoonlight(const PeerDevice &peer, const QString &ip, QString *error);
    QString moonlightDir() const;
    QString moonlightConfPath() const;

signals:
    void devicesUpdated();
    void syncFinished(bool ok, const QString &error);

private:
    bool ensureClientIdentity(QString *error);
    void upload();
    void loadCache();
    void saveCache();
    static QString readPem(const QString &path);
    static bool writePrivate(const QString &path, const QByteArray &data);
    static QVector<PeerDevice> parseDevices(const QJsonObject &root);

    QNetworkAccessManager *m_net = nullptr;
    QVector<PeerDevice> m_peers;
    QString m_token;
    bool m_syncing = false;
    QElapsedTimer m_clock;
    QHash<QString, QByteArray> m_moonlightHashes;
};
