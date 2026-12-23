#pragma once

#include "PeerChat.h"
#include "Tailnet.h"

#include <QDate>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QLabel;
class QMenu;
class QMimeData;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QScrollArea;
class QShowEvent;
class QToolButton;
class QVBoxLayout;

// 可复用的聊天 / 文件互传面板：
// - 既嵌在远控 / 被控顶栏的下拉层里，也放在主窗口顶栏「互传」按钮的下拉层里
// - 聊天记录按日期分段（今天 / 昨天 / 日期），并按对端设备分别持久化
// - 图片与文件合并为一个「+」按钮；整个面板（含输入框、头部、空白区）都接受拖拽并直接发送
// - 点击图片气泡可放大预览，支持复制 / 用系统程序打开
class ChatPanel : public QWidget {
    Q_OBJECT

public:
    explicit ChatPanel(QWidget *parent = nullptr);
    ~ChatPanel() override;

    void setChat(PeerChat *chat);
    void setDevices(const QVector<Device> &devices);
    void setCloseButtonVisible(bool visible);

    void sendQuickImage(const QByteArray &pngData, const QString &name);
    void sendLocalPaths(const QStringList &paths);
    void focusInput();
    void scrollToLatest();
    void clearUnread();
    bool hasUnread() const { return m_hasUnread; }
    QString currentPeerIp() const;
    void selectPeerByIp(const QString &ip);

signals:
    void closeRequested();
    void unreadChanged(bool unread);
    void attentionRequested(); // 对方请求发送文件，需要宿主把面板露出来

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragMoveEvent(QDragMoveEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void showEvent(QShowEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    struct BubbleWidgets {
        QLabel *statusLabel = nullptr;
        QProgressBar *progress = nullptr;
        QPushButton *acceptBtn = nullptr;
        QPushButton *rejectBtn = nullptr;
        QPushButton *openBtn = nullptr;
        QString localPath;
    };

    void rebuildStyles();
    void refreshPeerLabels();
    void rebuildPeerCombo();
    void onPeerChanged();
    void rebuildMessageList();
    void appendMessageWidget(const ChatMessage &msg, bool scroll);
    void appendDateSeparator(const QDate &date);
    void updateComposerState();
    void adjustInputHeight();
    void sendCurrentText();
    void pickImages();
    void pickFiles();
    QString currentPeerHost() const;
    void scrollToBottom();
    void setDropActive(bool active);
    void handleDropEvent(QDropEvent *e);
    void onChatMessage(const ChatMessage &msg);
    void markPeerUnread(const QString &peerIp);
    void clearPeerUnread(const QString &peerIp);
    void setUnread(bool unread);
    void showNotice(const QString &text);
    void openLocalFile(const QString &path);
    void previewImage(const QString &path);
    void updateInputFocus(bool focused);
    bool acceptDragPayload(const QMimeData *mime) const;

    PeerChat *m_chat = nullptr;
    QLabel *m_title = nullptr;
    QComboBox *m_peerCombo = nullptr;
    QPushButton *m_closeBtn = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_listWrap = nullptr;
    QVBoxLayout *m_msgLayout = nullptr;
    QWidget *m_emptyHint = nullptr;
    QLabel *m_emptyTitle = nullptr;
    QLabel *m_emptySub = nullptr;
    QFrame *m_inputCard = nullptr;
    QPlainTextEdit *m_input = nullptr;
    QToolButton *m_plusBtn = nullptr;
    QMenu *m_plusMenu = nullptr;
    QPushButton *m_sendBtn = nullptr;
    QWidget *m_dropOverlay = nullptr;

    QHash<QString, BubbleWidgets> m_bubbles;
    QVector<Device> m_devices;
    QSet<QString> m_peerUnread;
    QString m_devicesSignature;
    QString m_renderedPeerIp;
    QDate m_lastDate;
    bool m_hasUnread = false;
    bool m_dropActive = false;
    bool m_pendingReload = false;
};