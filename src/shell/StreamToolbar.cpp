#include "StreamToolbar.h"

#include "ChatPanel.h"
#include "Icons.h"
#include "PeerChat.h"
#include "ThemeManager.h"

#include <QBuffer>
#include <QClipboard>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFont>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QScreen>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr int kHandleW = 58;
constexpr int kHandleH = 6;
constexpr int kChatPanelW = 392;
constexpr int kChatPanelH = 530;

enum ToolIcon {
    IconShot = 0,
    IconMonitor1 = 1,
    IconMonitor2 = 2,
    IconFullscreen = 3,
    IconStats = 4,
    IconChat = 5,
    IconQuit = 6,
};

QIcon makeToolIcon(int kind, const QColor &color)
{
    return Icons::render(16, color, [kind](QPainter &p, qreal) {
        switch (kind) {
        case IconShot: // 相机取景框 + 镜头
            p.drawRoundedRect(QRectF(1.6, 3.0, 12.8, 10.0), 2.6, 2.6);
            p.drawEllipse(QPointF(8.0, 8.0), 2.6, 2.6);
            break;
        case IconMonitor1:
        case IconMonitor2: {
            p.drawRoundedRect(QRectF(1.6, 2.4, 12.8, 8.8), 1.8, 1.8);
            p.drawLine(QPointF(5.8, 13.8), QPointF(10.2, 13.8));
            p.drawLine(QPointF(8.0, 11.2), QPointF(8.0, 13.8));
            QFont f = p.font();
            f.setPixelSize(6);
            f.setBold(true);
            p.setFont(f);
            p.drawText(QRectF(1.6, 3.1, 12.8, 7.2), Qt::AlignCenter,
                       kind == IconMonitor1 ? QStringLiteral("1") : QStringLiteral("2"));
            break;
        }
        case IconFullscreen: // 四角取景
            p.drawLine(QPointF(2.4, 6.2), QPointF(2.4, 2.8));
            p.drawLine(QPointF(2.4, 2.8), QPointF(5.8, 2.8));
            p.drawLine(QPointF(10.2, 2.8), QPointF(13.6, 2.8));
            p.drawLine(QPointF(13.6, 2.8), QPointF(13.6, 6.2));
            p.drawLine(QPointF(13.6, 9.8), QPointF(13.6, 13.2));
            p.drawLine(QPointF(13.6, 13.2), QPointF(10.2, 13.2));
            p.drawLine(QPointF(5.8, 13.2), QPointF(2.4, 13.2));
            p.drawLine(QPointF(2.4, 13.2), QPointF(2.4, 9.8));
            break;
        case IconStats: // 性能心跳折线
            p.drawPolyline(QPolygonF({QPointF(1.5, 8.7), QPointF(4.6, 8.7), QPointF(6.2, 4.4),
                                      QPointF(8.5, 11.8), QPointF(10.1, 8.7), QPointF(14.5, 8.7)}));
            break;
        case IconChat: { // 聊天气泡
            QPainterPath path;
            path.addRoundedRect(QRectF(1.7, 2.3, 12.6, 9.4), 3.2, 3.2);
            p.drawPath(path);
            p.drawLine(QPointF(5.2, 11.5), QPointF(3.9, 14.2));
            p.drawLine(QPointF(3.9, 14.2), QPointF(7.8, 11.6));
            break;
        }
        case IconQuit: // 电源
            p.drawArc(QRectF(3.2, 3.8, 9.6, 9.4), 120 * 16, 300 * 16);
            p.drawLine(QPointF(8.0, 1.9), QPointF(8.0, 7.4));
            break;
        default:
            break;
        }
    });
}

#ifdef Q_OS_WIN
struct FindPidCtx {
    DWORD pid = 0;
    HWND hwnd = nullptr;
};

BOOL CALLBACK enumMoonlightWnd(HWND hwnd, LPARAM lParam)
{
    auto *ctx = reinterpret_cast<FindPidCtx *>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid && IsWindowVisible(hwnd)) {
        ctx->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

void focusAndSendCtrlAltShift(qint64 pid, WORD vk)
{
    if (pid > 0) {
        FindPidCtx ctx{DWORD(pid), nullptr};
        EnumWindows(enumMoonlightWnd, reinterpret_cast<LPARAM>(&ctx));
        if (ctx.hwnd)
            SetForegroundWindow(ctx.hwnd);
    }

    INPUT in[8] = {};
    auto setKey = [](INPUT &item, WORD key, bool up) {
        item.type = INPUT_KEYBOARD;
        item.ki.wVk = key;
        item.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    };
    setKey(in[0], VK_CONTROL, false);
    setKey(in[1], VK_MENU, false);
    setKey(in[2], VK_SHIFT, false);
    setKey(in[3], vk, false);
    setKey(in[4], vk, true);
    setKey(in[5], VK_SHIFT, true);
    setKey(in[6], VK_MENU, true);
    setKey(in[7], VK_CONTROL, true);
    SendInput(8, in, sizeof(INPUT));
}
#endif

} // namespace

StreamToolbar::StreamToolbar(QWidget *parent)
    : QWidget(parent)
{
#ifdef Q_OS_MACOS
    // macOS 上 Qt::Tool 会在 Moonlight 获得焦点时自动隐藏，去掉 Qt::Tool 以保持远控顶栏常显
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
#else
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
#endif
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);

    // 四周留白给投影用；内容贴屏幕顶部居中
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(24, 8, 24, 24);
    root->setSpacing(8);
    root->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    // 1. 收起态：顶部小拉手
    m_handle = new QFrame(this);
    m_handle->setObjectName(QStringLiteral("streamHandle"));
    m_handle->setFixedSize(kHandleW, kHandleH);
    m_handle->setCursor(Qt::PointingHandCursor);
    m_handle->setToolTip(QStringLiteral("移入展开远控快捷栏（截图 / 切屏 / 聊天 / 退出远控）"));
    root->addWidget(m_handle, 0, Qt::AlignHCenter);

    // 2. 展开态：浮动圆角工具条
    m_bar = new QFrame(this);
    m_bar->setObjectName(QStringLiteral("streamBar"));
    m_bar->setVisible(false);
    auto *barShadow = new QGraphicsDropShadowEffect(m_bar);
    barShadow->setBlurRadius(26);
    barShadow->setOffset(0, 7);
    barShadow->setColor(QColor(0, 0, 0, 115));
    m_bar->setGraphicsEffect(barShadow);

    auto *bLay = new QHBoxLayout(m_bar);
    bLay->setContentsMargins(8, 6, 8, 6);
    bLay->setSpacing(2);

    auto addSep = [this, bLay]() -> QFrame * {
        auto *sep = new QFrame(m_bar);
        sep->setObjectName(QStringLiteral("streamSep"));
        sep->setFixedSize(1, 18);
        bLay->addWidget(sep);
        return sep;
    };

    m_hostLabel = new QLabel(QStringLiteral("● 远端设备"), m_bar);
    m_hostLabel->setObjectName(QStringLiteral("streamHost"));
    bLay->addWidget(m_hostLabel);
    addSep();

    auto makeBtn = [this, bLay](const QString &text, const QString &tip, const QString &objName) {
        auto *b = new QPushButton(text, m_bar);
        b->setObjectName(objName);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(30);
        b->setIconSize(QSize(14, 14));
        b->setToolTip(tip);
        bLay->addWidget(b);
        return b;
    };

#ifdef Q_OS_MACOS
    const QString modPrefix = QStringLiteral("Ctrl+Option+Shift");
#else
    const QString modPrefix = QStringLiteral("Ctrl+Alt+Shift");
#endif
    m_shotBtn = makeBtn(QStringLiteral("截图"),
                        QStringLiteral("截取当前远控画面并复制到剪贴板、保存到下载目录"),
                        QStringLiteral("streamToolBtn"));
    m_mon1Btn = makeBtn(QStringLiteral("屏 1"),
                        QStringLiteral("切换被控端显示器 1（快捷键：%1+F1）").arg(modPrefix),
                        QStringLiteral("streamToolBtn"));
    m_mon2Btn = makeBtn(QStringLiteral("屏 2"),
                        QStringLiteral("切换被控端显示器 2（快捷键：%1+F2）").arg(modPrefix),
                        QStringLiteral("streamToolBtn"));
    QFrame *sep2 = addSep();
    m_fullBtn = makeBtn(QStringLiteral("全屏"),
                        QStringLiteral("切换全屏 / 窗口模式（快捷键：%1+X）").arg(modPrefix),
                        QStringLiteral("streamToolBtn"));
    m_statBtn = makeBtn(QStringLiteral("性能"),
                        QStringLiteral("开关帧率与延迟统计浮层（快捷键：%1+S）").arg(modPrefix),
                        QStringLiteral("streamToolBtn"));
    QFrame *sep3 = addSep();
    m_chatBtn = makeBtn(QStringLiteral("聊天"),
                        QStringLiteral("在顶栏下方展开 / 收起聊天与文件互传"),
                        QStringLiteral("streamChatBtn"));
    addSep();
    m_quitBtn = makeBtn(QStringLiteral("退出远控"),
                        QStringLiteral("直接结束本次远程控制（快捷键：%1+Q）").arg(modPrefix),
                        QStringLiteral("streamQuitBtn"));
    m_streamOnly = {m_shotBtn, m_mon1Btn, m_mon2Btn, sep2, m_fullBtn, m_statBtn, sep3};

    connect(m_shotBtn, &QPushButton::clicked, this, &StreamToolbar::takeScreenshot);
    connect(m_mon1Btn, &QPushButton::clicked, this, [this] { sendRemoteShortcut(0x70 /* VK_F1 */); });
    connect(m_mon2Btn, &QPushButton::clicked, this, [this] { sendRemoteShortcut(0x71 /* VK_F2 */); });
    connect(m_fullBtn, &QPushButton::clicked, this, [this] { sendRemoteShortcut('X'); });
    connect(m_statBtn, &QPushButton::clicked, this, [this] { sendRemoteShortcut('S'); });
    connect(m_chatBtn, &QPushButton::clicked, this, &StreamToolbar::toggleChat);
    connect(m_quitBtn, &QPushButton::clicked, this, [this] {
        if (m_hostMode)
            emit stopHostRequested();
        else
            emit disconnectRequested();
    });

    root->addWidget(m_bar, 0, Qt::AlignHCenter);

    // 3. 轻提示（截图成功 / 非 Windows 组合键提示）
    m_toast = new QLabel(this);
    m_toast->setObjectName(QStringLiteral("streamToast"));
    m_toast->setVisible(false);
    m_toast->setAlignment(Qt::AlignCenter);
    root->addWidget(m_toast, 0, Qt::AlignHCenter);

    // 4. 聊天面板下拉层（点击「聊天」后在工具条下方展开）
    m_chatWrap = new QFrame(this);
    m_chatWrap->setObjectName(QStringLiteral("streamChatWrap"));
    m_chatWrap->setVisible(false);
    auto *cLay = new QVBoxLayout(m_chatWrap);
    cLay->setContentsMargins(0, 0, 0, 0);
    cLay->setSpacing(0);

    m_chatPanel = new ChatPanel(m_chatWrap);
    m_chatPanel->setFixedSize(kChatPanelW, kChatPanelH);
    auto *chatShadow = new QGraphicsDropShadowEffect(m_chatPanel);
    chatShadow->setBlurRadius(30);
    chatShadow->setOffset(0, 10);
    chatShadow->setColor(QColor(0, 0, 0, 125));
    m_chatPanel->setGraphicsEffect(chatShadow);
    cLay->addWidget(m_chatPanel);

    root->addWidget(m_chatWrap, 0, Qt::AlignHCenter);

    m_collapseTimer = new QTimer(this);
    m_collapseTimer->setSingleShot(true);
    m_collapseTimer->setInterval(700);
    connect(m_collapseTimer, &QTimer::timeout, this, [this] {
        if (!m_chatOpen)
            setExpanded(false);
    });

    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    m_toastTimer->setInterval(1800);
    connect(m_toastTimer, &QTimer::timeout, this, [this] {
        if (!m_toast)
            return;
        m_toast->setVisible(false);
        adjustSize();
        updatePosition();
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &StreamToolbar::updateStyle);
    updateStyle();
}

void StreamToolbar::setChat(PeerChat *chat)
{
    if (!m_chatPanel)
        return;
    m_chatPanel->setChat(chat);
    connect(m_chatPanel, &ChatPanel::unreadChanged, this, [this](bool unread) {
        m_unread = unread;
        updateChatButton();
    });
    connect(m_chatPanel, &ChatPanel::closeRequested, this, [this] { setChatOpen(false); });
    connect(m_chatPanel, &ChatPanel::attentionRequested, this, [this] {
        // 收到对方文件确认请求时直接展开聊天，避免错过确认
        if (isAttached() && !m_chatOpen)
            setChatOpen(true);
    });
}

void StreamToolbar::setDevices(const QVector<Device> &devices)
{
    if (m_chatPanel)
        m_chatPanel->setDevices(devices);
}

void StreamToolbar::attachToStream(qint64 moonlightPid, const QString &hostName, QScreen *screen)
{
    m_streamPid = moonlightPid;
    m_hostMode = false;
    m_hostName = hostName.isEmpty() ? QStringLiteral("远端设备") : hostName;
    m_screen = screen ? screen : QGuiApplication::primaryScreen();
    applyModeUi();
    if (m_chatOpen)
        setChatOpen(false);
    if (m_chatPanel)
        m_chatPanel->clearUnread();
    m_unread = false;
    updateChatButton();
    setExpanded(true);
    show();
    raise();
    // 启动串流后展示 3 秒，让用户一眼看到顶部快捷条，随后自动收起成细条不挡画面
    m_collapseTimer->start(3000);
}

void StreamToolbar::attachToHost(const QString &hostName, QScreen *screen)
{
    m_streamPid = 0;
    m_hostMode = true;
    m_hostName = hostName;
    m_screen = screen ? screen : QGuiApplication::primaryScreen();
    applyModeUi();
    if (m_chatOpen)
        setChatOpen(false);
    if (m_chatPanel)
        m_chatPanel->clearUnread();
    m_unread = false;
    updateChatButton();
    m_collapseTimer->stop();
    setExpanded(true);
    show();
    raise();
}

void StreamToolbar::applyModeUi()
{
    if (!m_hostLabel || !m_quitBtn)
        return;
    if (m_hostMode) {
        m_hostLabel->setText(QStringLiteral("● 正在被控"));
        m_quitBtn->setText(QStringLiteral("停止被控"));
        m_quitBtn->setToolTip(QStringLiteral("断开远程控制并停止本机被控"));
        if (m_handle)
            m_handle->setToolTip(QStringLiteral("移入展开被控快捷栏（聊天 / 停止被控）"));
    } else {
        m_hostLabel->setText(QStringLiteral("● %1").arg(m_hostName));
        m_quitBtn->setText(QStringLiteral("退出远控"));
        m_quitBtn->setToolTip(QStringLiteral("直接结束本次远程控制"));
        if (m_handle)
            m_handle->setToolTip(QStringLiteral("移入展开远控快捷栏（截图 / 切屏 / 聊天 / 退出远控）"));
    }
    for (QWidget *w : m_streamOnly) {
        if (w)
            w->setVisible(!m_hostMode);
    }
}

void StreamToolbar::detach()
{
    m_collapseTimer->stop();
    m_chatOpen = false;
    if (m_chatWrap)
        m_chatWrap->setVisible(false);
    if (m_toast)
        m_toast->setVisible(false);
    m_streamPid = 0;
    m_hostMode = false;
    hide();
}

void StreamToolbar::toggleChat()
{
    if (!isAttached())
        return;
    setChatOpen(!m_chatOpen);
}

void StreamToolbar::enterEvent(QEnterEvent *e)
{
    m_collapseTimer->stop();
    setExpanded(true);
    QWidget::enterEvent(e);
}

void StreamToolbar::leaveEvent(QEvent *e)
{
    if (!m_chatOpen && !m_hostMode)
        m_collapseTimer->start(700);
    QWidget::leaveEvent(e);
}

void StreamToolbar::setExpanded(bool expanded)
{
    const bool showBar = expanded || m_chatOpen;
    m_expanded = showBar;
    m_handle->setVisible(!showBar);
    m_bar->setVisible(showBar);
    if (m_chatWrap)
        m_chatWrap->setVisible(showBar && m_chatOpen);
    adjustSize();
    updatePosition();
}

void StreamToolbar::setChatOpen(bool open)
{
    if (m_chatOpen == open)
        return;
    m_chatOpen = open;
    if (open) {
        m_collapseTimer->stop();
        if (m_chatPanel)
            m_chatPanel->clearUnread();
    }
    m_expanded = open || m_expanded;
    m_handle->setVisible(!m_expanded);
    m_bar->setVisible(m_expanded);
    m_chatWrap->setVisible(open);
    updateChatButton();
    adjustSize();
    updatePosition();
    if (open) {
        raise();
        activateWindow();
        if (m_chatPanel)
            m_chatPanel->focusInput();
    } else if (isAttached() && !m_hostMode && !underMouse()) {
        m_collapseTimer->start(1400);
    }
}

void StreamToolbar::updateChatButton()
{
    if (!m_chatBtn)
        return;
    const bool badge = m_unread && !m_chatOpen;
    m_chatBtn->setText(badge ? QStringLiteral("聊天 ●") : QStringLiteral("聊天"));
    m_chatBtn->setProperty("active", m_chatOpen);
    if (QStyle *st = m_chatBtn->style()) {
        st->unpolish(m_chatBtn);
        st->polish(m_chatBtn);
    }
    const bool dark = ThemeManager::instance().isDark();
    const QColor normal(dark ? QStringLiteral("#c9d0dc") : QStringLiteral("#3a4152"));
    const QColor active(dark ? QStringLiteral("#8fb0ff") : QStringLiteral("#2563eb"));
    m_chatBtn->setIcon(makeToolIcon(IconChat, m_chatOpen ? active : normal));
}

void StreamToolbar::rebuildIcons()
{
    const bool dark = ThemeManager::instance().isDark();
    const QColor normal(dark ? QStringLiteral("#c9d0dc") : QStringLiteral("#3a4152"));
    const QColor danger(dark ? QStringLiteral("#f87171") : QStringLiteral("#dc2626"));
    m_shotBtn->setIcon(makeToolIcon(IconShot, normal));
    m_mon1Btn->setIcon(makeToolIcon(IconMonitor1, normal));
    m_mon2Btn->setIcon(makeToolIcon(IconMonitor2, normal));
    m_fullBtn->setIcon(makeToolIcon(IconFullscreen, normal));
    m_statBtn->setIcon(makeToolIcon(IconStats, normal));
    m_quitBtn->setIcon(makeToolIcon(IconQuit, danger));
    updateChatButton();
}

void StreamToolbar::updatePosition()
{
    QScreen *scr = m_screen ? m_screen.data() : QGuiApplication::primaryScreen();
    if (!scr)
        return;
#ifdef Q_OS_MACOS
    // macOS 避开顶部菜单栏与刘海区域，防止拉手被遮挡
    const QRect geom = scr->availableGeometry();
#else
    const QRect geom = scr->geometry();
#endif
    const int x = geom.left() + (geom.width() - width()) / 2;
    const int y = geom.top();
    move(x, y);
}

void StreamToolbar::updateStyle()
{
    const bool dark = ThemeManager::instance().isDark();
    const QString barBg = dark ? QStringLiteral("rgba(24, 27, 33, 238)") : QStringLiteral("rgba(255, 255, 255, 246)");
    const QString barBorder = dark ? QStringLiteral("#3a4150") : QStringLiteral("#d5dae5");
    const QString text = dark ? QStringLiteral("#e6e8eb") : QStringLiteral("#1c2028");
    const QString muted = dark ? QStringLiteral("#aeb6c5") : QStringLiteral("#4d5565");
    const QString hover = dark ? QStringLiteral("rgba(255, 255, 255, 0.09)") : QStringLiteral("rgba(20, 30, 60, 0.07)");
    const QString accentSoft = dark ? QStringLiteral("rgba(47, 107, 255, 0.28)") : QStringLiteral("rgba(37, 99, 235, 0.12)");
    const QString accentText = dark ? QStringLiteral("#8fb0ff") : QStringLiteral("#2563eb");
    const QString quitSoft = dark ? QStringLiteral("rgba(248, 113, 113, 0.15)") : QStringLiteral("rgba(220, 38, 38, 0.09)");
    const QString quitText = dark ? QStringLiteral("#f87171") : QStringLiteral("#dc2626");
    const QString sep = dark ? QStringLiteral("#343b49") : QStringLiteral("#e2e6ee");
    const QString handle = dark ? QStringLiteral("rgba(122, 163, 255, 0.85)") : QStringLiteral("rgba(37, 99, 235, 0.8)");
    const QString handleHover = dark ? QStringLiteral("#9bb8ff") : QStringLiteral("#1d4ed8");
    const QString toastBg = dark ? QStringLiteral("rgba(24, 27, 33, 244)") : QStringLiteral("rgba(255, 255, 255, 250)");
    const QString online = dark ? QStringLiteral("#34d399") : QStringLiteral("#059669");
    const QString error = dark ? QStringLiteral("#f87171") : QStringLiteral("#dc2626");

    QString qss = QString::fromUtf8(R"QSS(
QFrame#streamBar {
    background-color: @barBg@;
    border: 1px solid @barBorder@;
    border-radius: 14px;
}
QPushButton#streamToolBtn, QPushButton#streamChatBtn {
    background: transparent;
    color: @muted@;
    border: none;
    border-radius: 9px;
    padding: 0 9px;
    font-size: 12px;
    font-weight: 500;
}
QPushButton#streamToolBtn:hover, QPushButton#streamChatBtn:hover {
    background-color: @hover@;
    color: @text@;
}
QPushButton#streamChatBtn[active="true"] {
    background-color: @accentSoft@;
    color: @accentText@;
}
QPushButton#streamQuitBtn {
    background-color: @quitSoft@;
    color: @quitText@;
    border: none;
    border-radius: 9px;
    padding: 0 11px 0 9px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#streamQuitBtn:hover {
    background-color: #dc2626;
    color: #ffffff;
}
QLabel#streamHost {
    color: @muted@;
    font-size: 12px;
    font-weight: 600;
    padding: 0 2px 0 4px;
}
QFrame#streamSep {
    background-color: @sep@;
    border: none;
}
QFrame#streamHandle {
    background-color: @handle@;
    border-radius: 3px;
}
QFrame#streamHandle:hover {
    background-color: @handleHover@;
}
QFrame#streamChatWrap {
    background: transparent;
    border: none;
}
QLabel#streamToast {
    background-color: @toastBg@;
    color: @text@;
    border: 1px solid @barBorder@;
    border-radius: 10px;
    padding: 4px 12px;
    font-size: 12px;
}
QLabel#streamToast[tone="online"] { color: @online@; }
QLabel#streamToast[tone="error"] { color: @error@; }
QLabel#streamToast[tone="muted"] { color: @muted@; }
)QSS");

    auto sub = [&qss](const char *key, const QString &val) {
        qss.replace(QString::fromLatin1(key), val);
    };
    sub("@barBg@", barBg);
    sub("@barBorder@", barBorder);
    sub("@text@", text);
    sub("@muted@", muted);
    sub("@hover@", hover);
    sub("@accentSoft@", accentSoft);
    sub("@accentText@", accentText);
    sub("@quitSoft@", quitSoft);
    sub("@quitText@", quitText);
    sub("@sep@", sep);
    sub("@handle@", handle);
    sub("@handleHover@", handleHover);
    sub("@toastBg@", toastBg);
    sub("@online@", online);
    sub("@error@", error);

    setStyleSheet(qss);
    rebuildIcons();
}

void StreamToolbar::showToast(const QString &text, const char *tone)
{
    if (!m_toast)
        return;
    m_toast->setText(text);
    ThemeManager::setTone(m_toast, tone);
    m_toast->setVisible(true);
    adjustSize();
    updatePosition();
    m_toastTimer->start();
}

void StreamToolbar::takeScreenshot()
{
    QPointer<QScreen> scr = m_screen ? m_screen.data() : QGuiApplication::primaryScreen();
    if (!scr)
        return;
    // 先短暂隐藏快捷条再截图，避免把工具栏自己截进画面
    hide();
    QTimer::singleShot(80, this, [this, scr] {
        if (m_streamPid == 0 || !scr)
            return;
        const QPixmap pm = scr->grabWindow(0);
        show();
        raise();
        if (pm.isNull()) {
            showToast(QStringLiteral("当前桌面环境不支持直接截屏"), "error");
            return;
        }

        QGuiApplication::clipboard()->setPixmap(pm);

        const QString dir = QDir(PeerChat::defaultDownloadDir()).filePath(QStringLiteral("screenshots"));
        QDir().mkpath(dir);
        const QString path = QDir(dir).filePath(
            QStringLiteral("shot_%1.png")
                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));

        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        pm.save(&buf, "PNG");

        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(png);
            f.close();
        }

        showToast(QStringLiteral("已截图并复制到剪贴板"), "online");
        emit screenshotSaved(path, png);
    });
}

void StreamToolbar::sendRemoteShortcut(int winVk)
{
#ifdef Q_OS_WIN
    focusAndSendCtrlAltShift(m_streamPid, WORD(winVk));
#else
    QString keyName;
    if (winVk == 0x70) keyName = QStringLiteral("F1");
    else if (winVk == 0x71) keyName = QStringLiteral("F2");
    else if (winVk >= 'A' && winVk <= 'Z') keyName = QString(QChar(winVk));
#ifdef Q_OS_MACOS
    const QString modPrefix = QStringLiteral("Ctrl+Option+Shift");
#else
    const QString modPrefix = QStringLiteral("Ctrl+Alt+Shift");
#endif
    showToast(keyName.isEmpty()
                  ? QStringLiteral("请按 %1 组合键").arg(modPrefix)
                  : QStringLiteral("请按 %1+%2").arg(modPrefix, keyName),
              "muted");
#endif
}
