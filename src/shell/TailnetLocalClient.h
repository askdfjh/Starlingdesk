#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>

class QLocalSocket;
class QTimer;

// 直连 tailscaled LocalAPI（Windows Named Pipe / Linux & macOS Unix Socket），
// 消除周期性 fork/spawn tailscale.exe 进程，实现毫秒级状态查询、IPN 事件推送与 disco 打洞测速。
class TailnetLocalClient : public QObject {
    Q_OBJECT

public:
    explicit TailnetLocalClient(QObject *parent = nullptr);
    ~TailnetLocalClient() override;

    void setSocketPath(const QString &path);
    QString socketPath() const { return m_socketPath; }
    bool isWatching() const { return m_watchActive; }

    // GET /localapi/v0/status
    void fetchStatus(std::function<void(bool ok, const QByteArray &body)> onDone);

    // POST /localapi/v0/ping?ip=<ip>&type=disco
    // 单次请求同时完成打洞激活与 RTT 测量，零子进程开销。
    void pingDisco(const QString &ip,
                   std::function<void(bool ok, int latencyMs, bool direct)> onDone);

    // 订阅 GET /localapi/v0/watch-ipn-bus，收到状态/节点变化事件后防抖发出 ipnChanged()
    void startWatch();
    void stopWatch();

signals:
    void ipnChanged();

private:
    void sendRequest(const QByteArray &httpReq, int timeoutMs,
                     std::function<void(bool ok, int statusCode, const QByteArray &body)> onDone);
    void connectWatchSocket();
    void scheduleWatchReconnect();
    static bool parseHttpResponse(const QByteArray &raw, int *statusCode, QByteArray *body);
    static QByteArray decodeChunked(const QByteArray &data);

    QString m_socketPath;
    QLocalSocket *m_watchSock = nullptr;
    QTimer *m_watchDebounce = nullptr;
    QTimer *m_watchReconnect = nullptr;
    bool m_watchActive = false;
    bool m_watchHeadersDone = false;
    QByteArray m_watchBuf;
};
