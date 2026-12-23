#include "PeerChat.h"

#include "Tailnet.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QNetworkProxy>
#include <QSaveFile>
#include <QSharedPointer>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <QtEndian>

#include <algorithm>

namespace {

constexpr qint64 kChunkBytes = 64 * 1024;
constexpr quint32 kMaxMetaBytes = 256 * 1024;
constexpr int kMaxHistoryPerPeer = 400;

QString kindToString(ChatMessage::Kind kind)
{
    switch (kind) {
    case ChatMessage::Kind::Image: return QStringLiteral("image");
    case ChatMessage::Kind::FileOffer: return QStringLiteral("file");
    case ChatMessage::Kind::Text:
    default: return QStringLiteral("text");
    }
}

ChatMessage::Kind kindFromString(const QString &s)
{
    if (s == QLatin1String("image"))
        return ChatMessage::Kind::Image;
    if (s == QLatin1String("file"))
        return ChatMessage::Kind::FileOffer;
    return ChatMessage::Kind::Text;
}

QJsonObject messageToJson(const ChatMessage &m)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), m.id);
    o.insert(QStringLiteral("peerIp"), m.peerIp);
    o.insert(QStringLiteral("peerHost"), m.peerHost);
    o.insert(QStringLiteral("outgoing"), m.outgoing);
    o.insert(QStringLiteral("kind"), kindToString(m.kind));
    o.insert(QStringLiteral("text"), m.text);
    o.insert(QStringLiteral("fileName"), m.fileName);
    o.insert(QStringLiteral("fileSize"), m.fileSize);
    o.insert(QStringLiteral("localPath"), m.localPath);
    o.insert(QStringLiteral("timestamp"), m.timestamp);
    o.insert(QStringLiteral("state"), int(m.state));
    o.insert(QStringLiteral("stateDetail"), m.stateDetail);
    return o;
}

ChatMessage messageFromJson(const QJsonObject &o)
{
    ChatMessage m;
    m.id = o.value(QStringLiteral("id")).toString();
    m.peerIp = o.value(QStringLiteral("peerIp")).toString();
    m.peerHost = o.value(QStringLiteral("peerHost")).toString();
    m.outgoing = o.value(QStringLiteral("outgoing")).toBool();
    m.kind = kindFromString(o.value(QStringLiteral("kind")).toString());
    m.text = o.value(QStringLiteral("text")).toString();
    m.fileName = o.value(QStringLiteral("fileName")).toString();
    m.fileSize = o.value(QStringLiteral("fileSize")).toInteger(0);
    m.localPath = o.value(QStringLiteral("localPath")).toString();
    m.timestamp = o.value(QStringLiteral("timestamp")).toInteger(0);
    m.state = ChatMessage::TransferState(o.value(QStringLiteral("state")).toInt(0));
    m.stateDetail = o.value(QStringLiteral("stateDetail")).toString();
    return m;
}

QString historyDir()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString dir = QDir(base).filePath(QStringLiteral("chat-history"));
    QDir().mkpath(dir);
    return dir;
}

QByteArray buildFrame(const QJsonObject &meta, const QByteArray &payload = {})
{
    const QByteArray metaBytes = QJsonDocument(meta).toJson(QJsonDocument::Compact);
    QByteArray out;
    out.resize(4);
    qToBigEndian(quint32(metaBytes.size()), reinterpret_cast<uchar *>(out.data()));
    out.append(metaBytes);
    if (!payload.isEmpty())
        out.append(payload);
    return out;
}

QString cleanRemoteIp(const QHostAddress &addr)
{
    bool ok = false;
    const quint32 v4 = addr.toIPv4Address(&ok);
    if (ok)
        return QHostAddress(v4).toString();
    return addr.toString();
}

} // namespace

PeerChat::PeerChat(QObject *parent)
    : QObject(parent)
{
    loadHistory();
}

PeerChat::~PeerChat()
{
    stop();
}

bool PeerChat::start()
{
    if (m_selfIp.isEmpty())
        return false;
    if (m_server && m_server->isListening() && m_boundIp == m_selfIp)
        return true;
    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, &PeerChat::onNewConnection);
    } else if (m_server->isListening()) {
        m_server->close();
    }
    QHostAddress bindAddr;
    if (!bindAddr.setAddress(m_selfIp))
        return false;
    if (!m_server->listen(bindAddr, kPort)) {
        qWarning().noquote() << "聊天传输服务监听失败:" << m_selfIp << kPort << m_server->errorString();
        return false;
    }
    m_boundIp = m_selfIp;
    return true;
}

void PeerChat::stop()
{
    if (m_server)
        m_server->close();
    m_boundIp.clear();
}

void PeerChat::setSelfInfo(const QString &host, const QString &ip)
{
    m_selfHost = host;
    m_selfIp = ip;
}

QString PeerChat::defaultDownloadDir()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (base.isEmpty())
        base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QString dir = QDir(base).filePath(QStringLiteral("Starlingdesk"));
    QDir().mkpath(dir);
    return dir;
}

QString PeerChat::formatSize(qint64 bytes)
{
    if (bytes < 1024)
        return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024LL * 1024)
        return QStringLiteral("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(double(bytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QString PeerChat::computeAuth(const QString &nonce, const QString &type, const QString &id)
{
    const QString key = pairKey();
    if (key.isEmpty())
        return {};
    const QByteArray msg = (nonce + QLatin1Char('|') + type + QLatin1Char('|') + id).toUtf8();
    return QString::fromLatin1(
        QMessageAuthenticationCode::hash(msg, key.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool PeerChat::verifyAuth(const QJsonObject &meta)
{
    const QString nonce = meta.value(QStringLiteral("nonce")).toString();
    const QString type = meta.value(QStringLiteral("type")).toString();
    const QString id = meta.value(QStringLiteral("id")).toString();
    const QString auth = meta.value(QStringLiteral("auth")).toString();
    if (nonce.isEmpty() || type.isEmpty() || id.isEmpty() || auth.isEmpty())
        return false;
    const QString expected = computeAuth(nonce, type, id);
    return !expected.isEmpty() && expected == auth;
}

QString PeerChat::uniqueSavePath(const QString &dirPath, const QString &rawName)
{
    QDir().mkpath(dirPath);
    QString safeName = QFileInfo(rawName).fileName().trimmed();
    if (safeName.isEmpty() || safeName == QStringLiteral(".") || safeName == QStringLiteral(".."))
        safeName = QStringLiteral("file.bin");

    const QDir dir(dirPath);
    if (!QFileInfo::exists(dir.filePath(safeName)))
        return dir.filePath(safeName);

    const QFileInfo fi(safeName);
    const QString base = fi.completeBaseName();
    const QString ext = fi.suffix();
    for (int i = 1; i < 1000; ++i) {
        const QString cand = ext.isEmpty()
            ? QStringLiteral("%1 (%2)").arg(base).arg(i)
            : QStringLiteral("%1 (%2).%3").arg(base).arg(i).arg(ext);
        if (!QFileInfo::exists(dir.filePath(cand)))
            return dir.filePath(cand);
    }
    return dir.filePath(QUuid::createUuid().toString(QUuid::Id128) + QLatin1Char('_') + safeName);
}

QString PeerChat::sendText(const QString &peerIp, const QString &peerHost, const QString &text)
{
    const QString trimmed = text.trimmed();
    if (peerIp.isEmpty() || trimmed.isEmpty() || pairKey().isEmpty())
        return {};

    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    const qint64 ts = QDateTime::currentSecsSinceEpoch();

    ChatMessage msg;
    msg.id = id;
    msg.peerIp = peerIp;
    msg.peerHost = peerHost;
    msg.outgoing = true;
    msg.kind = ChatMessage::Kind::Text;
    msg.text = trimmed;
    msg.timestamp = ts;
    emit messageAdded(msg);

    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("text"));
    meta.insert(QStringLiteral("id"), id);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("text"), id));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);
    meta.insert(QStringLiteral("text"), trimmed);
    meta.insert(QStringLiteral("ts"), ts);

    sendControlFrame(peerIp, meta, {}, id);
    appendHistory(msg);
    return id;
}

QString PeerChat::sendImage(const QString &peerIp, const QString &peerHost, const QString &filePath)
{
    const QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile())
        return {};
    if (fi.size() > kAutoImageLimitBytes)
        return sendFileOffer(peerIp, peerHost, filePath);

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = f.readAll();
    return sendImageData(peerIp, peerHost, data, fi.fileName());
}

QString PeerChat::sendImageData(const QString &peerIp, const QString &peerHost,
                                const QByteArray &pngData, const QString &suggestedName)
{
    if (peerIp.isEmpty() || pngData.isEmpty() || pairKey().isEmpty())
        return {};

    const QString imgDir = QDir(defaultDownloadDir()).filePath(QStringLiteral("images"));
    const QString localCopy = uniqueSavePath(imgDir, suggestedName);
    QFile out(localCopy);
    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        out.write(pngData);
        out.close();
    }

    if (pngData.size() > kAutoImageLimitBytes)
        return sendFile(peerIp, peerHost, localCopy);

    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    const qint64 ts = QDateTime::currentSecsSinceEpoch();

    ChatMessage msg;
    msg.id = id;
    msg.peerIp = peerIp;
    msg.peerHost = peerHost;
    msg.outgoing = true;
    msg.kind = ChatMessage::Kind::Image;
    msg.fileName = QFileInfo(localCopy).fileName();
    msg.fileSize = pngData.size();
    msg.localPath = localCopy;
    msg.timestamp = ts;
    emit messageAdded(msg);

    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("image"));
    meta.insert(QStringLiteral("id"), id);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("image"), id));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);
    meta.insert(QStringLiteral("fileName"), msg.fileName);
    meta.insert(QStringLiteral("payloadLen"), qint64(pngData.size()));
    meta.insert(QStringLiteral("ts"), ts);

    sendControlFrame(peerIp, meta, pngData, id);
    appendHistory(msg);
    return id;
}

QString PeerChat::sendFile(const QString &peerIp, const QString &peerHost, const QString &filePath)
{
    const QFileInfo fi(filePath);
    if (peerIp.isEmpty() || pairKey().isEmpty() || !fi.exists() || !fi.isFile())
        return {};
    if (fi.size() > kAutoFileLimitBytes)
        return sendFileOffer(peerIp, peerHost, filePath);

    QFile f(fi.absoluteFilePath());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = f.readAll();
    if (data.size() > kAutoFileLimitBytes)
        return sendFileOffer(peerIp, peerHost, filePath);

    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    const qint64 ts = QDateTime::currentSecsSinceEpoch();

    ChatMessage msg;
    msg.id = id;
    msg.peerIp = peerIp;
    msg.peerHost = peerHost;
    msg.outgoing = true;
    msg.kind = ChatMessage::Kind::FileOffer;
    msg.fileName = fi.fileName();
    msg.fileSize = data.size();
    msg.localPath = fi.absoluteFilePath();
    msg.timestamp = ts;
    msg.state = ChatMessage::TransferState::Completed;
    msg.stateDetail = QStringLiteral("发送完成");
    emit messageAdded(msg);

    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("file_direct"));
    meta.insert(QStringLiteral("id"), id);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("file_direct"), id));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);
    meta.insert(QStringLiteral("fileName"), msg.fileName);
    meta.insert(QStringLiteral("fileSize"), qint64(data.size()));
    meta.insert(QStringLiteral("payloadLen"), qint64(data.size()));
    meta.insert(QStringLiteral("ts"), ts);

    sendControlFrame(peerIp, meta, data, id);
    appendHistory(msg);
    return id;
}

QString PeerChat::sendFileOffer(const QString &peerIp, const QString &peerHost, const QString &filePath)
{
    const QFileInfo fi(filePath);
    if (peerIp.isEmpty() || pairKey().isEmpty() || !fi.exists() || !fi.isFile())
        return {};

    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    const qint64 ts = QDateTime::currentSecsSinceEpoch();

    PendingOutgoing item;
    item.id = id;
    item.peerIp = peerIp;
    item.peerHost = peerHost;
    item.filePath = fi.absoluteFilePath();
    item.fileName = fi.fileName();
    item.fileSize = fi.size();
    m_outgoing.insert(id, item);

    ChatMessage msg;
    msg.id = id;
    msg.peerIp = peerIp;
    msg.peerHost = peerHost;
    msg.outgoing = true;
    msg.kind = ChatMessage::Kind::FileOffer;
    msg.fileName = item.fileName;
    msg.fileSize = item.fileSize;
    msg.localPath = item.filePath;
    msg.timestamp = ts;
    msg.state = ChatMessage::TransferState::PendingConfirm;
    msg.stateDetail = QStringLiteral("等待对方点击确认接收…");
    emit messageAdded(msg);

    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("file_offer"));
    meta.insert(QStringLiteral("id"), id);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("file_offer"), id));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);
    meta.insert(QStringLiteral("fileName"), item.fileName);
    meta.insert(QStringLiteral("fileSize"), item.fileSize);
    meta.insert(QStringLiteral("ts"), ts);

    sendControlFrame(peerIp, meta, {}, id);
    appendHistory(msg);
    return id;
}

void PeerChat::acceptFileOffer(const QString &transferId)
{
    if (!m_incoming.contains(transferId))
        return;
    const PendingIncoming inc = m_incoming.value(transferId);
    emitTransferState(transferId, ChatMessage::TransferState::Transferring,
                              QString(), QStringLiteral("等待对方发送…"));

    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("file_accept"));
    meta.insert(QStringLiteral("id"), transferId);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("file_accept"), transferId));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);

    sendControlFrame(inc.peerIp, meta, {}, transferId);
}

void PeerChat::rejectFileOffer(const QString &transferId)
{
    if (!m_incoming.contains(transferId))
        return;
    const PendingIncoming inc = m_incoming.take(transferId);
    emitTransferState(transferId, ChatMessage::TransferState::Rejected,
                              QString(), QStringLiteral("已拒绝接收"));

    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("file_reject"));
    meta.insert(QStringLiteral("id"), transferId);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("file_reject"), transferId));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);

    sendControlFrame(inc.peerIp, meta);
}

void PeerChat::sendControlFrame(const QString &peerIp, const QJsonObject &meta,
                                const QByteArray &payload, const QString &transferIdForError)
{
    auto *sock = new QTcpSocket(this);
    sock->setProxy(QNetworkProxy::NoProxy); // 走 Tailscale 私网，绝不经过系统代理
    const QByteArray frame = buildFrame(meta, payload);

    auto *timeout = new QTimer(sock);
    timeout->setSingleShot(true);
    timeout->setInterval(8000);
    connect(timeout, &QTimer::timeout, sock, [this, sock, transferIdForError] {
        if (sock->state() != QAbstractSocket::ConnectedState) {
            if (!transferIdForError.isEmpty()) {
                emitTransferState(transferIdForError, ChatMessage::TransferState::Failed,
                                          QString(), QStringLiteral("连接超时，对方可能离线"));
            }
            sock->abort();
            sock->deleteLater();
        }
    });
    timeout->start();

    connect(sock, &QTcpSocket::connected, this, [sock, frame, timeout] {
        timeout->stop();
        sock->write(frame);
        sock->flush();
    });
    connect(sock, &QTcpSocket::bytesWritten, this, [sock](qint64) {
        if (sock->bytesToWrite() == 0)
            sock->disconnectFromHost();
    });
    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
    connect(sock, &QTcpSocket::errorOccurred, this,
            [this, sock, transferIdForError](QAbstractSocket::SocketError err) {
        if (err == QAbstractSocket::RemoteHostClosedError && sock->bytesToWrite() == 0)
            return;
        if (!transferIdForError.isEmpty()) {
            emitTransferState(transferIdForError, ChatMessage::TransferState::Failed,
                                      QString(), QStringLiteral("发送失败：%1").arg(sock->errorString()));
        }
        sock->deleteLater();
    });
    sock->connectToHost(peerIp, kPort);
}

void PeerChat::startFileUpload(const PendingOutgoing &item)
{
    auto *file = new QFile(item.filePath);
    if (!file->open(QIODevice::ReadOnly)) {
        delete file;
        emitTransferState(item.id, ChatMessage::TransferState::Failed,
                                  item.filePath, QStringLiteral("无法读取本地文件"));
        return;
    }

    auto *sock = new QTcpSocket(this);
    sock->setProxy(QNetworkProxy::NoProxy); // 走 Tailscale 私网，绝不经过系统代理
    file->setParent(sock);

    const QString nonce = QUuid::createUuid().toString(QUuid::Id128);
    QJsonObject meta;
    meta.insert(QStringLiteral("type"), QStringLiteral("file_data"));
    meta.insert(QStringLiteral("id"), item.id);
    meta.insert(QStringLiteral("nonce"), nonce);
    meta.insert(QStringLiteral("auth"), computeAuth(nonce, QStringLiteral("file_data"), item.id));
    meta.insert(QStringLiteral("fromHost"), m_selfHost);
    meta.insert(QStringLiteral("fromIp"), m_selfIp);
    meta.insert(QStringLiteral("fileName"), item.fileName);
    meta.insert(QStringLiteral("fileSize"), item.fileSize);
    meta.insert(QStringLiteral("payloadLen"), item.fileSize);

    struct UploadState {
        qint64 sent = 0;
        bool finished = false;
    };
    auto st = QSharedPointer<UploadState>::create();

    auto pump = [this, sock, file, item, st] {
        while (sock->bytesToWrite() < kChunkBytes * 4 && !file->atEnd()) {
            const QByteArray chunk = file->read(kChunkBytes);
            if (chunk.isEmpty())
                break;
            sock->write(chunk);
            st->sent += chunk.size();
            emit transferProgress(item.id, st->sent, item.fileSize);
        }
        if (file->atEnd() && sock->bytesToWrite() == 0 && !st->finished) {
            st->finished = true;
            emitTransferState(item.id, ChatMessage::TransferState::Completed,
                                      item.filePath, QStringLiteral("发送完成"));
            sock->disconnectFromHost();
        }
    };

    connect(sock, &QTcpSocket::connected, this, [sock, meta, pump] {
        sock->write(buildFrame(meta));
        pump();
    });
    connect(sock, &QTcpSocket::bytesWritten, this, [pump](qint64) { pump(); });
    connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
    connect(sock, &QTcpSocket::errorOccurred, this,
            [this, sock, item, st](QAbstractSocket::SocketError) {
        if (st->finished)
            return;
        emitTransferState(item.id, ChatMessage::TransferState::Failed,
                                  item.filePath, QStringLiteral("传输中断：%1").arg(sock->errorString()));
        sock->deleteLater();
    });

    emitTransferState(item.id, ChatMessage::TransferState::Transferring,
                              item.filePath, QStringLiteral("正在发送…"));
    sock->connectToHost(item.peerIp, kPort);
}

void PeerChat::onNewConnection()
{
    while (QTcpSocket *sock = m_server->nextPendingConnection()) {
        struct ConnState {
            bool headerParsed = false;
            quint32 metaLen = 0;
            QByteArray buffer;
            QJsonObject meta;
            qint64 expectedPayload = 0;
            qint64 receivedPayload = 0;
            QFile *outFile = nullptr;
            QString tempPath;
            QString finalPath;
        };
        auto st = QSharedPointer<ConnState>::create();

        connect(sock, &QTcpSocket::readyRead, this, [this, sock, st] {
            if (!st->headerParsed) {
                st->buffer.append(sock->readAll());
                if (st->metaLen == 0) {
                    if (st->buffer.size() < 4)
                        return;
                    st->metaLen = qFromBigEndian<quint32>(
                        reinterpret_cast<const uchar *>(st->buffer.constData()));
                    if (st->metaLen == 0 || st->metaLen > kMaxMetaBytes) {
                        sock->abort();
                        return;
                    }
                }
                if (st->buffer.size() < qint64(4 + st->metaLen))
                    return;

                const QByteArray metaBytes = st->buffer.mid(4, int(st->metaLen));
                const QJsonDocument doc = QJsonDocument::fromJson(metaBytes);
                if (!doc.isObject() || !verifyAuth(doc.object())) {
                    sock->abort();
                    return;
                }
                st->meta = doc.object();
                st->headerParsed = true;
                st->expectedPayload = st->meta.value(QStringLiteral("payloadLen")).toInteger(0);
                QByteArray rem = st->buffer.mid(4 + int(st->metaLen));
                st->buffer.clear();

                const QString type = st->meta.value(QStringLiteral("type")).toString();
                const QString id = st->meta.value(QStringLiteral("id")).toString();
                const QString peerIp = st->meta.value(QStringLiteral("fromIp")).toString().isEmpty()
                    ? cleanRemoteIp(sock->peerAddress())
                    : st->meta.value(QStringLiteral("fromIp")).toString();
                const QString peerHost = st->meta.value(QStringLiteral("fromHost")).toString();
                const qint64 ts = st->meta.value(QStringLiteral("ts")).toInteger(
                    QDateTime::currentSecsSinceEpoch());

                if (type == QStringLiteral("text")) {
                    ChatMessage msg;
                    msg.id = id;
                    msg.peerIp = peerIp;
                    msg.peerHost = peerHost;
                    msg.outgoing = false;
                    msg.kind = ChatMessage::Kind::Text;
                    msg.text = st->meta.value(QStringLiteral("text")).toString();
                    msg.timestamp = ts;
                    emit messageAdded(msg);
                    appendHistory(msg);
                    sock->disconnectFromHost();
                    return;
                }

                if (type == QStringLiteral("file_offer")) {
                    PendingIncoming inc;
                    inc.id = id;
                    inc.peerIp = peerIp;
                    inc.peerHost = peerHost;
                    inc.fileName = st->meta.value(QStringLiteral("fileName")).toString();
                    inc.fileSize = st->meta.value(QStringLiteral("fileSize")).toInteger(0);
                    m_incoming.insert(id, inc);

                    ChatMessage msg;
                    msg.id = id;
                    msg.peerIp = peerIp;
                    msg.peerHost = peerHost;
                    msg.outgoing = false;
                    msg.kind = ChatMessage::Kind::FileOffer;
                    msg.fileName = inc.fileName;
                    msg.fileSize = inc.fileSize;
                    msg.timestamp = ts;
                    msg.state = ChatMessage::TransferState::PendingConfirm;
                    msg.stateDetail = QStringLiteral("对方请求发送文件，请确认接收");
                    emit messageAdded(msg);
                    appendHistory(msg);
                    sock->disconnectFromHost();
                    return;
                }

                if (type == QStringLiteral("file_accept")) {
                    if (m_outgoing.contains(id)) {
                        const PendingOutgoing item = m_outgoing.take(id);
                        startFileUpload(item);
                    }
                    sock->disconnectFromHost();
                    return;
                }

                if (type == QStringLiteral("file_reject")) {
                    m_outgoing.remove(id);
                    emitTransferState(id, ChatMessage::TransferState::Rejected,
                                              QString(), QStringLiteral("对方已拒绝接收"));
                    sock->disconnectFromHost();
                    return;
                }

                const bool directFile = type == QStringLiteral("file_direct");
                if (type == QStringLiteral("image") || type == QStringLiteral("file_data") || directFile) {
                    if (type == QStringLiteral("file_data") && !m_incoming.contains(id)) {
                        // 未经用户点击确认接收的文件流，直接拒绝写入磁盘
                        sock->abort();
                        return;
                    }
                    const QString rawName = st->meta.value(QStringLiteral("fileName")).toString();
                    const QString targetDir = (type == QStringLiteral("image"))
                        ? QDir(defaultDownloadDir()).filePath(QStringLiteral("images"))
                        : defaultDownloadDir();
                    st->finalPath = uniqueSavePath(targetDir, rawName);
                    st->tempPath = st->finalPath + QStringLiteral(".part");
                    st->outFile = new QFile(st->tempPath, sock);
                    if (!st->outFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        sock->abort();
                        return;
                    }
                    if (!rem.isEmpty()) {
                        st->outFile->write(rem);
                        st->receivedPayload += rem.size();
                    }
                }
            } else if (st->outFile) {
                const QByteArray chunk = sock->readAll();
                if (!chunk.isEmpty()) {
                    st->outFile->write(chunk);
                    st->receivedPayload += chunk.size();
                }
            }

            if (st->outFile) {
                const QString type = st->meta.value(QStringLiteral("type")).toString();
                const QString id = st->meta.value(QStringLiteral("id")).toString();
                if (type == QStringLiteral("file_data"))
                    emit transferProgress(id, st->receivedPayload, st->expectedPayload);

                if (st->receivedPayload >= st->expectedPayload) {
                    st->outFile->close();
                    QFile::remove(st->finalPath);
                    QFile::rename(st->tempPath, st->finalPath);

                    if (type == QStringLiteral("image")) {
                        const QString peerIp = st->meta.value(QStringLiteral("fromIp")).toString().isEmpty()
                            ? cleanRemoteIp(sock->peerAddress())
                            : st->meta.value(QStringLiteral("fromIp")).toString();
                        ChatMessage msg;
                        msg.id = id;
                        msg.peerIp = peerIp;
                        msg.peerHost = st->meta.value(QStringLiteral("fromHost")).toString();
                        msg.outgoing = false;
                        msg.kind = ChatMessage::Kind::Image;
                        msg.fileName = QFileInfo(st->finalPath).fileName();
                        msg.fileSize = st->expectedPayload;
                        msg.localPath = st->finalPath;
                        msg.timestamp = st->meta.value(QStringLiteral("ts")).toInteger(
                            QDateTime::currentSecsSinceEpoch());
                        emit messageAdded(msg);
                        appendHistory(msg);
                    } else if (type == QStringLiteral("file_direct")) {
                        const QString peerIp = st->meta.value(QStringLiteral("fromIp")).toString().isEmpty()
                            ? cleanRemoteIp(sock->peerAddress())
                            : st->meta.value(QStringLiteral("fromIp")).toString();
                        ChatMessage msg;
                        msg.id = id;
                        msg.peerIp = peerIp;
                        msg.peerHost = st->meta.value(QStringLiteral("fromHost")).toString();
                        msg.outgoing = false;
                        msg.kind = ChatMessage::Kind::FileOffer;
                        msg.fileName = QFileInfo(st->finalPath).fileName();
                        msg.fileSize = st->expectedPayload;
                        msg.localPath = st->finalPath;
                        msg.timestamp = st->meta.value(QStringLiteral("ts")).toInteger(
                            QDateTime::currentSecsSinceEpoch());
                        msg.state = ChatMessage::TransferState::Completed;
                        msg.stateDetail = QStringLiteral("接收完成");
                        emit messageAdded(msg);
                        appendHistory(msg);
                    } else {
                        m_incoming.remove(id);
                        emitTransferState(id, ChatMessage::TransferState::Completed,
                                                  st->finalPath, QStringLiteral("接收完成"));
                    }
                    sock->disconnectFromHost();
                }
            }
        });

        connect(sock, &QTcpSocket::disconnected, this, [this, sock, st] {
            if (st->outFile && st->receivedPayload < st->expectedPayload) {
                st->outFile->close();
                QFile::remove(st->tempPath);
                const QString type = st->meta.value(QStringLiteral("type")).toString();
                const QString id = st->meta.value(QStringLiteral("id")).toString();
                if (type == QStringLiteral("file_data")) {
                    m_incoming.remove(id);
                    emitTransferState(id, ChatMessage::TransferState::Failed,
                                              QString(), QStringLiteral("传输中断"));
                }
            }
            sock->deleteLater();
        });
    }
}

QString PeerChat::historyFilePath(const QString &peerIp)
{
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(peerIp.toUtf8(), QCryptographicHash::Sha1).toHex().left(20));
    return QDir(historyDir()).filePath(key + QStringLiteral(".jsonl"));
}

void PeerChat::loadHistory()
{
    const QDir dir(historyDir());
    const QStringList files = dir.entryList(QStringList{QStringLiteral("*.jsonl")}, QDir::Files);
    for (const QString &name : files) {
        QFile f(dir.filePath(name));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        while (!f.atEnd()) {
            const QByteArray line = f.readLine().trimmed();
            if (line.isEmpty())
                continue;
            const QJsonDocument doc = QJsonDocument::fromJson(line);
            if (!doc.isObject())
                continue;
            ChatMessage msg = messageFromJson(doc.object());
            if (msg.id.isEmpty() || msg.peerIp.isEmpty())
                continue;
            // 上次运行遗留的未完成传输：对端已离线，标记为过期，避免重启后仍可点确认接收
            if (msg.state == ChatMessage::TransferState::PendingConfirm
                || msg.state == ChatMessage::TransferState::Transferring) {
                msg.state = ChatMessage::TransferState::Failed;
                msg.stateDetail = QStringLiteral("会话已结束，传输未完成");
            }
            auto &list = m_history[msg.peerIp];
            bool replaced = false;
            for (ChatMessage &existing : list) {
                if (existing.id == msg.id) {
                    existing = msg;
                    replaced = true;
                    break;
                }
            }
            if (!replaced)
                list.append(msg);
        }
    }
    for (auto it = m_history.begin(); it != m_history.end(); ++it) {
        auto &list = it.value();
        std::sort(list.begin(), list.end(), [](const ChatMessage &a, const ChatMessage &b) {
            return a.timestamp < b.timestamp;
        });
        if (list.size() > kMaxHistoryPerPeer)
            list.erase(list.begin(), list.begin() + (list.size() - kMaxHistoryPerPeer));
    }
}

void PeerChat::appendHistory(const ChatMessage &msg)
{
    if (msg.id.isEmpty() || msg.peerIp.isEmpty())
        return;
    auto &list = m_history[msg.peerIp];
    bool replaced = false;
    for (ChatMessage &existing : list) {
        if (existing.id == msg.id) {
            existing = msg;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        list.append(msg);
    std::sort(list.begin(), list.end(), [](const ChatMessage &a, const ChatMessage &b) {
        return a.timestamp < b.timestamp;
    });
    if (list.size() > kMaxHistoryPerPeer)
        list.erase(list.begin(), list.begin() + (list.size() - kMaxHistoryPerPeer));
    persistHistory(msg.peerIp);
}

void PeerChat::updateHistoryState(const QString &id, ChatMessage::TransferState state,
                                  const QString &localPath, const QString &detail)
{
    for (auto it = m_history.begin(); it != m_history.end(); ++it) {
        auto &list = it.value();
        for (ChatMessage &m : list) {
            if (m.id != id)
                continue;
            m.state = state;
            if (!localPath.isEmpty())
                m.localPath = localPath;
            m.stateDetail = detail;
            persistHistory(it.key());
            return;
        }
    }
}

void PeerChat::emitTransferState(const QString &id, ChatMessage::TransferState state,
                                 const QString &localPath, const QString &detail)
{
    updateHistoryState(id, state, localPath, detail);
    emit transferStateChanged(id, state, localPath, detail);
}

void PeerChat::persistHistory(const QString &peerIp)
{
    const QVector<ChatMessage> list = m_history.value(peerIp);
    QSaveFile f(historyFilePath(peerIp));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate))
        return;
    for (const ChatMessage &m : list) {
        f.write(QJsonDocument(messageToJson(m)).toJson(QJsonDocument::Compact));
        f.write("\n");
    }
    f.commit();
}

QVector<ChatMessage> PeerChat::history(const QString &peerIp) const
{
    return m_history.value(peerIp);
}

void PeerChat::clearHistory(const QString &peerIp)
{
    if (peerIp.isEmpty())
        return;
    m_history.remove(peerIp);
    QFile::remove(historyFilePath(peerIp));
}
