#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QProcess;

struct Device {
    QString host;
    QString os;
    QString ip;
    QString endpoint;
    bool online = false;
    bool direct = false;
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

// 网络层：自带 tailscaled，不依赖系统安装；系统已装则直接复用
class Tailnet : public QObject {
    Q_OBJECT

public:
    explicit Tailnet(QObject *parent = nullptr);

    TailnetState refresh();

    // 用内置的服务器与密钥静默接入，失败自动重试，无需用户操作
    void login();

private:
    QByteArray statusJson();
    bool startDaemon();
    void pokeDirect(const QString &ip);
    QString socketPath() const;
    static QString dedicatedSocket();
    QString statePath() const;
    QStringList cliArgs(const QStringList &args) const;

    QString m_cli;
    QString m_daemon;
    QString m_error;
    QString m_loginOutput;
    bool m_bundled = false;
    bool m_probed = false;
    qint64 m_lastLogin = 0;
    QHash<QString, qint64> m_poked;
    QProcess *m_daemonProc = nullptr;
    QProcess *m_loginProc = nullptr;
};
