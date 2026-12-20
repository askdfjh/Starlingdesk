#pragma once

#include <QPointer>
#include <QWidget>

class QEnterEvent;
class QEvent;
class QFrame;
class QLabel;
class QScreen;
class QTimer;

// 远控串流顶部快捷浮条：
// - 默认收起在屏幕顶部居中，只露出一小条细长拉手，不遮挡远端标题栏或游戏 HUD
// - 鼠标移入或点击展开一小排快捷按钮：截图、屏1/屏2、全屏、性能、聊天、退出远控
// - 按钮与 Moonlight / Sunshine 远程组合键一一匹配，不用记组合键也能一键退出远控
class StreamToolbar : public QWidget {
    Q_OBJECT

public:
    explicit StreamToolbar(QWidget *parent = nullptr);

    void attachToStream(qint64 moonlightPid, const QString &hostName, QScreen *screen);
    void detach();

signals:
    void disconnectRequested();
    void toggleChatRequested();
    void screenshotSaved(const QString &path, const QByteArray &pngData);

protected:
    void enterEvent(QEnterEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    void setExpanded(bool expanded);
    void updatePosition();
    void updateStyle();
    void takeScreenshot();
    void sendRemoteShortcut(int winVk);

    QFrame *m_handle = nullptr;
    QFrame *m_bar = nullptr;
    QLabel *m_toast = nullptr;
    QTimer *m_collapseTimer = nullptr;
    QTimer *m_toastTimer = nullptr;
    QPointer<QScreen> m_screen;
    qint64 m_streamPid = 0;
    bool m_expanded = false;
};
