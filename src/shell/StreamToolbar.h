#pragma once

#include "Tailnet.h"

#include <QPointer>
#include <QVector>
#include <QWidget>

class ChatPanel;
class PeerChat;
class QEnterEvent;
class QEvent;
class QFrame;
class QLabel;
class QPushButton;
class QScreen;
class QTimer;

// 远控串流顶部快捷浮条：
// - 收起态：屏幕顶部居中的细长拉手，不遮挡远端标题栏或游戏 HUD
// - 展开态：圆角悬浮工具条，图标 + 文字按钮：截图、屏1/屏2、全屏、性能、聊天、退出远控
// - 「聊天」直接在工具条下方展开聊天面板（与桌面侧边抽屉复用同一个 ChatPanel）
// - 鼠标移入展开，移出自动收起；聊天面板打开期间保持展开并接管键盘焦点
class StreamToolbar : public QWidget {
    Q_OBJECT

public:
    explicit StreamToolbar(QWidget *parent = nullptr);

    void setChat(PeerChat *chat);
    void setDevices(const QVector<Device> &devices);
    void attachToStream(qint64 moonlightPid, const QString &hostName, QScreen *screen);
    // 本机被控且有远端正在观看时，在本机屏幕顶部显示「正在被控」快捷条（聊天 / 停止被控）
    void attachToHost(const QString &hostName, QScreen *screen);
    void detach();
    bool isAttached() const { return m_streamPid != 0 || m_hostMode; }
    bool isHostMode() const { return m_hostMode; }
    void toggleChat();

signals:
    void disconnectRequested();
    void stopHostRequested();
    void screenshotSaved(const QString &path, const QByteArray &pngData);

protected:
    void enterEvent(QEnterEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    void setExpanded(bool expanded);
    void setChatOpen(bool open);
    void updatePosition();
    void updateStyle();
    void updateChatButton();
    void rebuildIcons();
    void showToast(const QString &text, const char *tone);
    void takeScreenshot();
    void sendRemoteShortcut(int winVk);
    void applyModeUi();

    QFrame *m_handle = nullptr;
    QFrame *m_bar = nullptr;
    QFrame *m_chatWrap = nullptr;
    QPushButton *m_shotBtn = nullptr;
    QPushButton *m_mon1Btn = nullptr;
    QPushButton *m_mon2Btn = nullptr;
    QPushButton *m_fullBtn = nullptr;
    QPushButton *m_statBtn = nullptr;
    QPushButton *m_chatBtn = nullptr;
    QPushButton *m_quitBtn = nullptr;
    QLabel *m_hostLabel = nullptr;
    QLabel *m_toast = nullptr;
    ChatPanel *m_chatPanel = nullptr;
    QTimer *m_collapseTimer = nullptr;
    QTimer *m_toastTimer = nullptr;
    QVector<QWidget *> m_streamOnly;
    QPointer<QScreen> m_screen;
    QString m_hostName;
    qint64 m_streamPid = 0;
    bool m_hostMode = false;
    bool m_expanded = false;
    bool m_chatOpen = false;
    bool m_unread = false;
};
