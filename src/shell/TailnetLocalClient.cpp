#include "TailnetLocalClient.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QTimer>
#include <QUrl>
#include <QtMath>

#include <memory>

TailnetLocalClient::TailnetLocalClient(QObject *parent)
    : QObject(parent)
{
    m_watchDebounce = new QTimer(this);
    m_watchDebounce->setSingleShot(true);
    m_watchDebounce->setInterval(150);
    connect(m_watchDebounce, &QTimer::timeout, this, &TailnetLocalClient::ipnChanged);

    m_watchReconnect = new QTimer(this);
    m_watchReconnect->setSingleShot(true);
    m_watchReconnect->setInterval(1500);
    connect(m_watchReconnect, &QTimer::timeout, this, &TailnetLocalClient::connectWatchSocket);
}

TailnetLocalClient::~TailnetLocalClient()
{
    stopWatch();
}

void TailnetLocalClient::setSocketPath(const QString &path)
{
    if (m_socketPath == path)
        return;
    const bool wasWatching = m_watchActive;
    stopWatch();
    m_socketPath = path;
    if (wasWatching && !m_socketPath.isEmpty())
        startWatch();
}

QByteArray TailnetLocalClient::decodeChunked(const QByteArray &data)
{
    QByteArray out;
    int pos = 0;
    const int n = data.size();
    while (pos < n) {
        const int lineEnd = data.indexOf("\r\n", pos);
        if (lineEnd < 0)
            break;
        QByteArray sizeHex = data.mid(pos, lineEnd - pos).trimmed();
        const int semi = sizeHex.indexOf(';');
        if (semi >= 0)
            sizeHex = sizeHex.left(semi).trimmed();
        bool ok = false;
        const int chunkLen = sizeHex.toInt(&ok, 16);
        if (!ok || chunkLen <= 0)
            break;
        pos = lineEnd + 2;
        if (pos + chunkLen > n) {
            out.append(data.mid(pos));
            break;
        }
        out.append(data.mid(pos, chunkLen));
        pos += chunkLen + 2; // skip trailing \r\n
    }
    return out;
}

bool TailnetLocalClient::parseHttpResponse(const QByteArray &raw, int *statusCode, QByteArray *body)
{
    const int sep = raw.indexOf("\r\n\r\n");
    if (sep < 0)
        return false;
    const QByteArray headerBlock = raw.left(sep);
    const int firstLineEnd = headerBlock.indexOf("\r\n");
    const QByteArray statusLine = firstLineEnd >= 0 ? headerBlock.left(firstLineEnd) : headerBlock;
    const QList<QByteArray> parts = statusLine.split(' ');
    if (parts.size() < 2)
        return false;
    bool ok = false;
    const int code = parts.at(1).toInt(&ok);
    if (!ok)
        return false;
    *statusCode = code;

    const QByteArray rawBody = raw.mid(sep + 4);
    const QByteArray lowerHeaders = headerBlock.toLower();
    if (lowerHeaders.contains("transfer-encoding: chunked"))
        *body = decodeChunked(rawBody);
    else
        *body = rawBody;
    return true;
}

void TailnetLocalClient::sendRequest(
    const QByteArray &httpReq,
    int timeoutMs,
    std::function<void(bool ok, int statusCode, const QByteArray &body)> onDone)
{
    if (m_socketPath.isEmpty()) {
        onDone(false, 0, {});
        return;
    }

    auto *sock = new QLocalSocket(this);
    auto *timer = new QTimer(sock);
    timer->setSingleShot(true);
    timer->setInterval(timeoutMs);

    auto buf = std::make_shared<QByteArray>();
    auto done = std::make_shared<bool>(false);

    auto finish = [sock, timer, done, onDone = std::move(onDone)](bool ok, int code, const QByteArray &body) mutable {
        if (*done)
            return;
        *done = true;
        timer->stop();
        sock->disconnect();
        sock->abort();
        sock->deleteLater();
        onDone(ok, code, body);
    };

    connect(sock, &QLocalSocket::connected, sock, [sock, httpReq] {
        sock->write(httpReq);
        sock->flush();
    });
    connect(sock, &QLocalSocket::readyRead, sock, [sock, buf, finish]() mutable {
        buf->append(sock->readAll());
        const int sep = buf->indexOf("\r\n\r\n");
        if (sep < 0)
            return;
        const QByteArray lowerHeaders = buf->left(sep).toLower();
        const int bodyStart = sep + 4;
        if (lowerHeaders.contains("transfer-encoding: chunked")) {
            if (buf->indexOf("\r\n0\r\n\r\n", bodyStart - 2) >= 0) {
                int code = 0;
                QByteArray body;
                if (parseHttpResponse(*buf, &code, &body))
                    finish(code >= 200 && code < 300, code, body);
            }
            return;
        }
        const int clIdx = lowerHeaders.indexOf("content-length:");
        if (clIdx >= 0) {
            int lineEnd = lowerHeaders.indexOf("\r\n", clIdx);
            if (lineEnd < 0)
                lineEnd = lowerHeaders.size();
            bool ok = false;
            const int cl = lowerHeaders.mid(clIdx + 15, lineEnd - (clIdx + 15)).trimmed().toInt(&ok);
            if (ok && buf->size() - bodyStart >= cl) {
                int code = 0;
                QByteArray body;
                if (parseHttpResponse(*buf, &code, &body))
                    finish(code >= 200 && code < 300, code, body);
            }
        }
    });
    connect(sock, &QLocalSocket::disconnected, sock, [buf, finish]() mutable {
        int code = 0;
        QByteArray body;
        if (parseHttpResponse(*buf, &code, &body))
            finish(code >= 200 && code < 300, code, body);
        else
            finish(false, 0, {});
    });
    connect(sock, &QLocalSocket::errorOccurred, sock, [sock, buf, finish](QLocalSocket::LocalSocketError err) mutable {
        if (err == QLocalSocket::PeerClosedError && !buf->isEmpty()) {
            int code = 0;
            QByteArray body;
            if (parseHttpResponse(*buf, &code, &body)) {
                finish(code >= 200 && code < 300, code, body);
                return;
            }
        }
        finish(false, 0, {});
    });
    connect(timer, &QTimer::timeout, sock, [finish]() mutable {
        finish(false, 0, {});
    });

    timer->start();
    sock->connectToServer(m_socketPath);
}

void TailnetLocalClient::fetchStatus(std::function<void(bool ok, const QByteArray &body)> onDone)
{
    static const QByteArray kReq =
        "GET /localapi/v0/status HTTP/1.1\r\n"
        "Host: local-tailscaled.sock\r\n"
        "Connection: close\r\n"
        "\r\n";
    sendRequest(kReq, 3000, [onDone = std::move(onDone)](bool ok, int, const QByteArray &body) {
        onDone(ok, body);
    });
}

void TailnetLocalClient::pingDisco(
    const QString &ip,
    std::function<void(bool ok, int latencyMs, bool direct)> onDone)
{
    const QByteArray encodedIp = QUrl::toPercentEncoding(ip);
    const QByteArray req =
        "POST /localapi/v0/ping?ip=" + encodedIp + "&type=disco HTTP/1.1\r\n"
        "Host: local-tailscaled.sock\r\n"
        "Content-Length: 0\r\n"
        "Connection: close\r\n"
        "\r\n";
    sendRequest(req, 5000, [onDone = std::move(onDone)](bool ok, int, const QByteArray &body) {
        if (!ok || body.isEmpty()) {
            onDone(false, -1, false);
            return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        if (!obj.value(QStringLiteral("Err")).toString().isEmpty()) {
            onDone(false, -1, false);
            return;
        }
        const double sec = obj.value(QStringLiteral("LatencySeconds")).toDouble(-1.0);
        const int ms = sec >= 0.0 ? qRound(sec * 1000.0) : -1;
        const bool direct = !obj.value(QStringLiteral("Endpoint")).toString().isEmpty();
        onDone(ms >= 0, ms, direct);
    });
}

void TailnetLocalClient::startWatch()
{
    if (m_watchActive || m_socketPath.isEmpty())
        return;
    m_watchActive = true;
    connectWatchSocket();
}

void TailnetLocalClient::stopWatch()
{
    m_watchActive = false;
    m_watchDebounce->stop();
    m_watchReconnect->stop();
    m_watchHeadersDone = false;
    m_watchBuf.clear();
    if (m_watchSock) {
        QLocalSocket *s = m_watchSock;
        m_watchSock = nullptr;
        s->disconnect(this);
        s->abort();
        s->deleteLater();
    }
}

void TailnetLocalClient::connectWatchSocket()
{
    if (!m_watchActive || m_socketPath.isEmpty())
        return;
    if (m_watchSock) {
        m_watchSock->disconnect(this);
        m_watchSock->abort();
        m_watchSock->deleteLater();
        m_watchSock = nullptr;
    }
    m_watchHeadersDone = false;
    m_watchBuf.clear();

    m_watchSock = new QLocalSocket(this);
    connect(m_watchSock, &QLocalSocket::connected, this, [this] {
        if (!m_watchSock)
            return;
        // mask=3 -> NotifyInitialState(1) | NotifyInitialNetMap(2)
        static const QByteArray kWatchReq =
            "GET /localapi/v0/watch-ipn-bus?mask=3 HTTP/1.1\r\n"
            "Host: local-tailscaled.sock\r\n"
            "\r\n";
        m_watchSock->write(kWatchReq);
        m_watchSock->flush();
    });
    connect(m_watchSock, &QLocalSocket::readyRead, this, [this] {
        if (!m_watchSock)
            return;
        const QByteArray chunk = m_watchSock->readAll();
        if (chunk.isEmpty())
            return;
        if (!m_watchHeadersDone) {
            m_watchBuf.append(chunk);
            const int sep = m_watchBuf.indexOf("\r\n\r\n");
            if (sep < 0)
                return;
            m_watchHeadersDone = true;
            const QByteArray rest = m_watchBuf.mid(sep + 4);
            m_watchBuf.clear();
            if (rest.contains('{') && !m_watchDebounce->isActive())
                m_watchDebounce->start();
            return;
        }
        if (chunk.contains('{') && !m_watchDebounce->isActive())
            m_watchDebounce->start();
    });
    connect(m_watchSock, &QLocalSocket::disconnected, this, &TailnetLocalClient::scheduleWatchReconnect);
    connect(m_watchSock, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        scheduleWatchReconnect();
    });
    m_watchSock->connectToServer(m_socketPath);
}

void TailnetLocalClient::scheduleWatchReconnect()
{
    if (!m_watchActive)
        return;
    if (m_watchSock) {
        m_watchSock->disconnect(this);
        m_watchSock->abort();
        m_watchSock->deleteLater();
        m_watchSock = nullptr;
    }
    if (!m_watchReconnect->isActive())
        m_watchReconnect->start();
}
