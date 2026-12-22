#pragma once

#include "PeerChat.h"
#include "Tailnet.h"

#include <QVector>
#include <QWidget>

class ChatPanel;
class QDragEnterEvent;
class QDropEvent;
class QEvent;
class QFrame;
class QLabel;
class QMouseEvent;
class QTimer;

// 桌面靠边悬浮聊天抽屉（非远控串流时使用；远控期间聊天改由顶部快捷栏承载）：
// - 默认收起为贴在屏幕右边缘的细长拉手（带未读红点，可上下拖动）
// - 点击拉出聊天面板（复用 ChatPanel：日期分组、+ 按钮、拖拽传文件）
// - 全屏游戏或进入远控串流时自动隐藏，结束后自动恢复
class ChatDrawer : public QWidget {
    Q_OBJECT

public:
    explicit ChatDrawer(PeerChat *chat, QWidget *parent = nullptr);

    void setDevices(const QVector<Device> &devices);
    void setSessionActive(bool active);
    void setEnabledByUser(bool enabled);
    void setHideInFullscreenGame(bool hide);
    void setActiveStreamPid(qint64 pid);
    void setStreamActive(bool active);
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
    void updateGeometryForState();
    void updateHandleStyle();
    void checkFullscreenGame();
    bool canShow() const;

    PeerChat *m_chat = nullptr;
    ChatPanel *m_panel = nullptr;
    QFrame *m_handle = nullptr;
    QLabel *m_handleDot = nullptr;
    QTimer *m_fsTimer = nullptr;

    QVector<Device> m_devices;
    bool m_expanded = false;
    bool m_sessionActive = false;
    bool m_userEnabled = true;
    bool m_hideInFullscreen = true;
    bool m_hiddenByGame = false;
    bool m_streamActive = false;
    bool m_hasUnread = false;
    qint64 m_activeStreamPid = 0;

    int m_anchorYRatio = 35; // 屏幕高度百分比 (10..80)
    bool m_draggingHandle = false;
    int m_dragStartGlobalY = 0;
    int m_dragStartWinY = 0;
    bool m_dragMoved = false;
};
