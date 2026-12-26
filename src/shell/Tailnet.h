#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QJsonObject;
class QNetworkAccessManager;
class QProcess;
class QTimer;
class TailnetLocalClient;

struct Device {
    QString host;
    QString os;
    QString ip;
    QString endpoint;
    bool online = false;
    bool direct = false;
    int latency = -1; // 毫秒；-1 表示尚未测出
};

struct TailnetState {
    bool ok = false;
    QString error;
    QString backend;
    QString login;
    QString selfHost;
    QString selfIp;
    QString authUrl;
    QVector<Device> devices;
};

// 查找随包二进制（<程序目录>/bin、../bin、../../bin）或系统安装位置
QString findTool(const QString &name);

// 账号服务入口（可用 RD_AUTHD 覆盖），设备公钥同步等接口都用它
QString authdUrl();

// 访问 100.64.x.x 私网用的请求管理器：强制禁用系统代理，避免被劫持
QNetworkAccessManager *privateNetworkManager(QObject *parent);

// 账号登录时下发、同账号各机器一致的被控端配对口令；只存本机，不写进安装包。
// 未登录时为空，此时不能启用被控/自动配对。
QString pairKey();

// 网络层：自带 tailscaled，不依赖系统安装；系统已装则直接复用
class Tailnet : public QObject {
    Q_OBJECT

public:
    explicit Tailnet(QObject *parent = nullptr);

    // 异步探测：结果通过 refreshed 信号返回；上一轮未结束时重复调用会被忽略
    void requestRefresh();

    // 登录已有账号。401 直接报错，不会静默注册。
    void login(const QString &user, const QString &password);
    // 注册新账号成功后自动登录；账号已存在则提示直接登录。
    void registerAndLogin(const QString &user, const QString &password);
    // 切换服务器前退出本机 tailscale 登录态（不清账号缓存，调用方负责清理）；
    // 异步执行，进程结束或 3 秒超时后回调，便于调用方等它跑完再刷新状态
    void logout(const std::function<void()> &onDone = {});
    // 退出程序时结束随包守护进程与探测进程，避免残留
    void shutdown();

signals:
    void loginFinished(bool ok, const QString &error);
    void refreshed(const TailnetState &state);

private:
    void startStatusProbe(bool firstProbe);
    void startStatusProbeCli(bool firstProbe);
    void handleStatus(const QByteArray &json);
    void emitError(const QString &message);
    bool launchDaemon();
    void pollDaemon(int attempt);
    void pokeDirect(const QString &ip);
    void measureLatency(const QString &ip);
    QString socketPath() const;
    QString activeSocketPath() const;
    QString localApiSocketPath() const;
    static QString dedicatedSocket();
    QString statePath() const;
    QStringList cliArgs(const QStringList &args) const;
    void authRequest(const QString &path, const QByteArray &body,
                     const std::function<void(int code, const QByteArray &reply)> &onDone);
    bool applyLoginCredentials(const QString &user, const QJsonObject &obj);
    void tryLogin(const QString &user, const QString &password);
    void registerAccount(const QString &user, const QString &password);
    void runUp(const QString &server, const QString &authkey);
#ifndef Q_OS_WIN
    // root 守护进程改 pref 需要 operator；deb 的 postinst 通常已设好，
    // 这里兜底：pkexec 授权设置一次后重试
    void grantOperatorThen(std::function<void()> then);
#endif

    QString m_cli;
    QString m_daemon;
    QString m_loginOutput;
    QString m_pendingUser;
    QString m_pendingPassword;
    QString m_pendingServer;
    QString m_pendingKey;
    bool m_bundled = false;
    bool m_probed = false;
    bool m_loggingIn = false;
    bool m_operatorRetried = false;
    QHash<QString, qint64> m_poked;
    QHash<QString, int> m_latency;
    QHash<QString, qint64> m_latencyAt;
    QStringList m_pinging;
    QNetworkAccessManager *m_auth = nullptr;
    TailnetLocalClient *m_localApi = nullptr;
    QProcess *m_daemonProc = nullptr;
    QProcess *m_loginProc = nullptr;
    QProcess *m_statusProc = nullptr;
    QTimer *m_statusTimer = nullptr;
    bool m_localFetching = false;
    bool m_statusTimedOut = false;
    bool m_daemonPolling = false;
};
