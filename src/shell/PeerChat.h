#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

class QTcpServer;
class QTcpSocket;

struct ChatMessage {
    enum class Kind {
        Text,
        Image,
        FileOffer,
    };

    enum class TransferState {
        None,
        PendingConfirm, // 等待对方/本机确认接收
        Transferring,
        Completed,
        Rejected,
        Failed,
    };

    QString id;
    QString peerIp;
    QString peerHost;
    bool outgoing = false;
    Kind kind = Kind::Text;
    QString text;
    QString fileName;
    qint64 fileSize = 0;
    QString localPath;
    qint64 timestamp = 0;
    TransferState state = TransferState::None;
    QString stateDetail; // 传输状态说明（"发送完成" 等），持久化到本地聊天记录
};

// 同账号 P2P 聊天与文件传输服务：
// - 监听 TCP 47995，运行在 Tailscale (Starling) 加密私网内，不经过 VPS 中转
// - 所有帧均使用同账号 pairKey() 做 HMAC-SHA256 握手鉴权
// - 文字与 <=10MB 图片即时送达；普通文件及 >10MB 大文件先发 FileOffer，对方确认后再分块流式传输
class PeerChat : public QObject {
    Q_OBJECT

public:
    static constexpr quint16 kPort = 47995;
    static constexpr qint64 kAutoImageLimitBytes = 10LL * 1024 * 1024;
    // 该大小以内的普通文件拖入即直接发送，超过时才走对方确认流程
    static constexpr qint64 kAutoFileLimitBytes = 20LL * 1024 * 1024;

    explicit PeerChat(QObject *parent = nullptr);
    ~PeerChat() override;

    bool start();
    void stop();
    void setSelfInfo(const QString &host, const QString &ip);
    QString selfIp() const { return m_selfIp; }

    static QString defaultDownloadDir();
    static QString formatSize(qint64 bytes);

    // 发送文字消息
    QString sendText(const QString &peerIp, const QString &peerHost, const QString &text);
    // 发送图片（<=10MB 自动内联传输；>10MB 自动走文件确认流程）
    QString sendImage(const QString &peerIp, const QString &peerHost, const QString &filePath);
    QString sendImageData(const QString &peerIp, const QString &peerHost,
                          const QByteArray &pngData, const QString &suggestedName);
    // 发送文件：<=20MB 直接以 file_direct 一次送达；更大的先发确认请求
    QString sendFile(const QString &peerIp, const QString &peerHost, const QString &filePath);
    // 发送文件（始终先向对方发出确认请求，对方点击接收后才开始传输）
    QString sendFileOffer(const QString &peerIp, const QString &peerHost, const QString &filePath);

    // 接收方点击确认或拒绝大文件
    void acceptFileOffer(const QString &transferId);
    void rejectFileOffer(const QString &transferId);

    // 本地持久化的聊天记录（按时间升序），按对端 IP 分组
    QVector<ChatMessage> history(const QString &peerIp) const;
    void clearHistory(const QString &peerIp);

signals:
    void messageAdded(const ChatMessage &msg);
    void transferStateChanged(const QString &id, ChatMessage::TransferState state,
                              const QString &localPath, const QString &detail);
    void transferProgress(const QString &id, qint64 doneBytes, qint64 totalBytes);

private:
    struct PendingOutgoing {
        QString id;
        QString peerIp;
        QString peerHost;
        QString filePath;
        QString fileName;
        qint64 fileSize = 0;
    };

    struct PendingIncoming {
        QString id;
        QString peerIp;
        QString peerHost;
        QString fileName;
        qint64 fileSize = 0;
    };

    void onNewConnection();
    void sendControlFrame(const QString &peerIp, const QJsonObject &meta,
                          const QByteArray &payload = {},
                          const QString &transferIdForError = {});
    void startFileUpload(const PendingOutgoing &item);
    static QString computeAuth(const QString &nonce, const QString &type, const QString &id);
    static bool verifyAuth(const QJsonObject &meta);
    static QString uniqueSavePath(const QString &dirPath, const QString &rawName);

    // 聊天记录落盘：<AppLocalData>/chat-history/<peerHash>.jsonl
    void loadHistory();
    void appendHistory(const ChatMessage &msg);
    void updateHistoryState(const QString &id, ChatMessage::TransferState state,
                            const QString &localPath, const QString &detail);
    void persistHistory(const QString &peerIp);
    static QString historyFilePath(const QString &peerIp);
    void emitTransferState(const QString &id, ChatMessage::TransferState state,
                           const QString &localPath, const QString &detail);

    QTcpServer *m_server = nullptr;
    QString m_selfHost;
    QString m_selfIp;
    QString m_boundIp;
    QHash<QString, PendingOutgoing> m_outgoing;
    QHash<QString, PendingIncoming> m_incoming;
    QHash<QString, QVector<ChatMessage>> m_history;
};
