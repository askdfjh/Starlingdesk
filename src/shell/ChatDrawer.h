#pragma once

#include "PeerChat.h"
#include "Tailnet.h"

#include <QHash>
#include <QVector>
#include <QWidget>

class QComboBox;
class QDragEnterEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QLabel;
class QMouseEvent;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

// 桌面靠边悬浮聊天抽屉：
// - 默认收起为贴在屏幕右边缘的细长拉手（带未读红点，可上下拖动）
// - 点击拉出聊天框，支持打字、Ctrl+V 粘贴截图、拖拽/选择图片与文件、大文件确认接收
// - 全屏游戏时自动隐藏，退出全屏后自动恢复
class ChatDrawer : public QWidget {
    Q_OBJECT

public:
    explicit ChatDrawer(PeerChat *chat, QWidget *parent = nullptr);

    void setDevices(const QVector<Device> &devices);
    void setSessionActive(bool active);
    void setEnabledByUser(bool enabled);
    void setHideInFullscreenGame(bool hide);
    void setActiveStreamPid(qint64 pid);
    void toggleExpanded();
    void setExpanded(bool expanded);
    bool isExpanded() const { return m_expanded; }

    // 快捷把一张已截取的图片发给当前选中的设备
    void sendQuickImage(const QByteArray &pngData, const QString &name);

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    struct FileCardWidgets {
        QLabel *statusLabel = nullptr;
        QProgressBar *progress = nullptr;
        QPushButton *acceptBtn = nullptr;
        QPushButton *rejectBtn = nullptr;
        QPushButton *openBtn = nullptr;
        QString localPath;
    };

    void updateGeometryForState();
    void updateHandleStyle();
    void checkFullscreenGame();
    void appendMessageWidget(const ChatMessage &msg);
    void sendCurrentText();
    void pickAndSendImage();
    void pickAndSendFile();
    void sendLocalPaths(const QStringList &paths);
    QString currentPeerIp() const;
    QString currentPeerHost() const;
    void selectPeerByIp(const QString &ip);
    void scrollToBottom();

    PeerChat *m_chat = nullptr;
    QFrame *m_handle = nullptr;
    QLabel *m_handleDot = nullptr;
    QFrame *m_panel = nullptr;
    QComboBox *m_peerCombo = nullptr;
    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_msgLayout = nullptr;
    QPlainTextEdit *m_input = nullptr;
    QLabel *m_emptyHint = nullptr;

    QTimer *m_fsTimer = nullptr;
    QHash<QString, FileCardWidgets> m_fileCards;
    QVector<Device> m_devices;

    bool m_expanded = false;
    bool m_sessionActive = false;
    bool m_userEnabled = true;
    bool m_hideInFullscreen = true;
    bool m_hiddenByGame = false;
    bool m_hasUnread = false;
    qint64 m_activeStreamPid = 0;

    int m_anchorYRatio = 35; // 屏幕高度百分比 (10..80)
    bool m_draggingHandle = false;
    int m_dragStartGlobalY = 0;
    int m_dragStartWinY = 0;
    bool m_dragMoved = false;
};
