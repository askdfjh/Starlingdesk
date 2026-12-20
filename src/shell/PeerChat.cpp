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
#include <QSharedPointer>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <QtEndian>

namespace {

constexpr qint64 kChunkBytes = 64 * 1024;
constexpr quint32 kMaxMetaBytes = 256 * 1024;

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
        return sendFileOffer(peerIp, peerHost, localCopy);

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
    return id;
}

void PeerChat::acceptFileOffer(const QString &transferId)
{
    if (!m_incoming.contains(transferId))
        return;
    const PendingIncoming inc = m_incoming.value(transferId);
    emit transferStateChanged(transferId, ChatMessage::TransferState::Transferring,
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
    emit transferStateChanged(transferId, ChatMessage::TransferState::Rejected,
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
                emit transferStateChanged(transferIdForError, ChatMessage::TransferState::Failed,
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
            emit transferStateChanged(transferIdForError, ChatMessage::TransferState::Failed,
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
        emit transferStateChanged(item.id, ChatMessage::TransferState::Failed,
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
            emit transferStateChanged(item.id, ChatMessage::TransferState::Completed,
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
        emit transferStateChanged(item.id, ChatMessage::TransferState::Failed,
                                  item.filePath, QStringLiteral("传输中断：%1").arg(sock->errorString()));
        sock->deleteLater();
    });

    emit transferStateChanged(item.id, ChatMessage::TransferState::Transferring,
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
                    emit messageAdded(msg);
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
                    emit transferStateChanged(id, ChatMessage::TransferState::Rejected,
                                              QString(), QStringLiteral("对方已拒绝接收"));
                    sock->disconnectFromHost();
                    return;
                }

                if (type == QStringLiteral("image") || type == QStringLiteral("file_data")) {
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
                    } else {
                        m_incoming.remove(id);
                        emit transferStateChanged(id, ChatMessage::TransferState::Completed,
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
                    emit transferStateChanged(id, ChatMessage::TransferState::Failed,
                                              QString(), QStringLiteral("传输中断"));
                }
            }
            sock->deleteLater();
        });
    }
}
