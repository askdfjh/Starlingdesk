#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

class DeviceIdentity;
class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTimer;
struct PeerDevice;

// 被控端：由壳托管 Sunshine 进程，并把 Web 凭据写成账号登录时下发的配对口令
// （同一账号各机器一致，远程自动配对才能通过鉴权）
class SunshineHost : public QObject {
    Q_OBJECT

public:
    explicit SunshineHost(QObject *parent = nullptr);
    ~SunshineHost() override;

    // 本机身份（证书路径、host.uniqueid、同账号设备公钥）
    void setIdentity(DeviceIdentity *identity) { m_identity = identity; }

    bool running() const;
    bool busy() const { return m_busy; }
    // 当前是否有远端正在观看/控制本机（由 /serverinfo 的 SUNSHINE_SERVER_BUSY 探测）
    bool activeSession() const { return m_sessionActive; }
    // 异步启停；结果通过 toggleFinished 返回
    void setEnabled(bool on);
    // 同账号设备表变化后更新 named_devices；运行中会重启一次使其生效
    void applyTrustedDevices(const QVector<PeerDevice> &peers);
    // 被控端显示与多屏设置变化后写入 sunshine.conf；运行中按空闲重载，不踢断活跃串流
    void applyDisplayConfig();
    // 退出程序时同步结束被控端，确保不残留进程
    void shutdown();
    QString lastError() const { return m_lastError; }

signals:
    void changed();
    void toggleFinished(bool on, bool ok, const QString &error);
    void activeSessionChanged(bool active);

private:
    bool ensureCredentials(QString *detail);
    bool startHost(QString *detail);
    void stopHost();
    void restartHost();
    // 有活跃串流时把重启挂起，空闲后自动重载信任链
    void checkServerBusy();
    void stopDeferredRestart();
    void stopSystemServiceAsync(std::function<void()> then);
    void pollPort(int attempt);
    void pollSession();
    void setSessionActive(bool active);
    void finishToggle(bool on, bool ok, const QString &error);
    bool hostAlive() const;
#ifdef Q_OS_WIN
    bool launchHostWindows(const QString &exe, QString *detail);
    void reapHostWindows();
    // ShellExecuteEx 拿到的进程句柄（ShellExecute 走的 AppInfo 路径才能给被控端授予 UIAccess）
    void *m_winProc = nullptr;
    qint64 m_winPid = 0;
    QTimer *m_procWatch = nullptr;
#endif

    QString binary() const;
    QString configDir() const;
    QString configPath() const;
    QString statePath() const;
    QString logPath() const;
    QString configuredHostCert() const;
    QString configuredHostKey() const;
    bool writeTrustState(const QVector<PeerDevice> &peers);
    QProcess *m_proc = nullptr;
    DeviceIdentity *m_identity = nullptr;
    QNetworkAccessManager *m_localProbe = nullptr;
    QTimer *m_deferTimer = nullptr;
    QTimer *m_sessionTimer = nullptr;
    QNetworkReply *m_sessionProbe = nullptr;
    QString m_lastError;
    bool m_busy = false;
    bool m_portUp = false;
    bool m_pendingRestart = false;
    bool m_sessionActive = false;
};
