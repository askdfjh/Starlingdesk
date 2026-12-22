#include "ChatDrawer.h"

#include "ChatPanel.h"
#include "ThemeManager.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

constexpr int kHandleWidth = 14;
constexpr int kHandleHeight = 96;
constexpr int kPanelWidth = 372;
constexpr int kPanelHeight = 540;

bool isFullscreenGameRunning(qint64 ignorePid)
{
#ifdef Q_OS_WIN
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (FAILED(SHQueryUserNotificationState(&state)))
        return false;
    if (state != QUNS_RUNNING_D3D_FULL_SCREEN && state != QUNS_BUSY)
        return false;

    HWND fg = GetForegroundWindow();
    if (!fg)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId())
        return false;
    if (ignorePid > 0 && qint64(pid) == ignorePid)
        return false;
    return true;
#else
    Q_UNUSED(ignorePid);
    return false;
#endif
}

} // namespace

ChatDrawer::ChatDrawer(PeerChat *chat, QWidget *parent)
    : QWidget(parent)
    , m_chat(chat)
{
#ifdef Q_OS_MACOS
    // macOS 上 Qt::Tool 会在应用失焦（切到 Moonlight）时自动隐藏，改用无边框置顶窗保持可见
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
#else
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
#endif
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAcceptDrops(true);

    m_userEnabled = QSettings().value(QStringLiteral("ui/chatDrawerEnabled"), true).toBool();
    m_hideInFullscreen = QSettings().value(QStringLiteral("ui/hideDrawerInFullscreen"), true).toBool();
    m_anchorYRatio = QSettings().value(QStringLiteral("ui/chatDrawerYRatio"), 35).toInt();

    auto *root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // 1. 靠边细长拉手
    m_handle = new QFrame;
    m_handle->setFixedSize(kHandleWidth, kHandleHeight);
    m_handle->setCursor(Qt::PointingHandCursor);
    m_handle->setToolTip(QStringLiteral("点击拉出 Starlingdesk 聊天与文件传输（可上下拖动）"));
    m_handle->installEventFilter(this);
    auto *hLay = new QVBoxLayout(m_handle);
    hLay->setContentsMargins(0, 0, 0, 0);
    hLay->setAlignment(Qt::AlignCenter);
    m_handleDot = new QLabel;
    m_handleDot->setFixedSize(5, 30);
    hLay->addWidget(m_handleDot);
    root->addWidget(m_handle, 0, Qt::AlignVCenter);

    // 2. 展开后的聊天面板（复用 ChatPanel）
    m_panel = new ChatPanel(this);
    m_panel->setFixedSize(kPanelWidth, kPanelHeight);
    m_panel->setVisible(false);
    m_panel->setChat(chat);
    m_panel->setCloseButtonVisible(true);
    connect(m_panel, &ChatPanel::closeRequested, this, [this] { setExpanded(false); });
    connect(m_panel, &ChatPanel::unreadChanged, this, [this](bool unread) {
        m_hasUnread = unread;
        updateHandleStyle();
    });
    connect(m_panel, &ChatPanel::attentionRequested, this, [this] {
        // 收到大文件确认请求时，若未处于全屏游戏 / 远控中则自动弹开提醒对方确认
        if (!m_hiddenByGame && m_userEnabled && !m_streamActive)
            setExpanded(true);
    });
    root->addWidget(m_panel);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &ChatDrawer::updateHandleStyle);
    updateHandleStyle();

    // 每秒检测全屏游戏状态：全屏游戏时自动隐藏，退出后恢复
    m_fsTimer = new QTimer(this);
    m_fsTimer->setInterval(1000);
    connect(m_fsTimer, &QTimer::timeout, this, &ChatDrawer::checkFullscreenGame);
    m_fsTimer->start();

    updateGeometryForState();
    // 登录后由 MainWindow::setSessionActive(true) 唤醒，未登录/未配置服务器时不打扰桌面
}

bool ChatDrawer::canShow() const
{
    return m_sessionActive && m_userEnabled && !m_hiddenByGame && !m_streamActive;
}

void ChatDrawer::setDevices(const QVector<Device> &devices)
{
    m_devices = devices;
    if (m_panel)
        m_panel->setDevices(devices);
}

void ChatDrawer::setSessionActive(bool active)
{
    if (m_sessionActive == active)
        return;
    m_sessionActive = active;
    if (!active) {
        m_expanded = false;
        m_panel->setVisible(false);
        hide();
    } else if (canShow()) {
        // Wayland 禁止普通窗口自定位贴边，避免把细条拉手摆到屏幕中央；用户可从托盘按需展开
        if (QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive))
            return;
        updateGeometryForState();
        show();
    }
}

void ChatDrawer::setEnabledByUser(bool enabled)
{
    m_userEnabled = enabled;
    if (!enabled) {
        hide();
    } else if (canShow()) {
        updateGeometryForState();
        show();
    }
}

void ChatDrawer::setHideInFullscreenGame(bool hide)
{
    m_hideInFullscreen = hide;
    if (!hide && m_hiddenByGame) {
        m_hiddenByGame = false;
        if (canShow()) {
            updateGeometryForState();
            show();
        }
    }
}

void ChatDrawer::setActiveStreamPid(qint64 pid)
{
    m_activeStreamPid = pid;
}

void ChatDrawer::setStreamActive(bool active)
{
    if (m_streamActive == active)
        return;
    m_streamActive = active;
    if (active) {
        if (m_expanded)
            setExpanded(false);
        hide();
    } else if (canShow()) {
        updateGeometryForState();
        show();
    }
}

void ChatDrawer::toggleExpanded()
{
    setExpanded(!m_expanded);
}

void ChatDrawer::setExpanded(bool expanded)
{
    if (m_expanded == expanded)
        return;
    m_expanded = expanded;
    if (expanded && m_panel) {
        m_panel->clearUnread();
        m_hasUnread = false;
        updateHandleStyle();
    }
    m_panel->setVisible(expanded);
    updateGeometryForState();
    if (canShow()) {
        show();
        if (expanded) {
            raise();
            activateWindow();
            m_panel->focusInput();
            m_panel->scrollToLatest();
        }
    }
}

void ChatDrawer::sendQuickImage(const QByteArray &pngData, const QString &name)
{
    if (m_panel)
        m_panel->sendQuickImage(pngData, name);
}

void ChatDrawer::updateGeometryForState()
{
    const QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr)
        return;
    const QRect avail = scr->availableGeometry();
    const int w = m_expanded ? (kHandleWidth + kPanelWidth) : kHandleWidth;
    const int h = m_expanded ? kPanelHeight : kHandleHeight;
    const int x = avail.right() - w + 1;
    int y = avail.top() + (avail.height() * std::clamp(m_anchorYRatio, 10, 80)) / 100;
    if (y + h > avail.bottom())
        y = std::max(avail.top() + 8, avail.bottom() - h - 8);
    setFixedSize(w, h);
    move(x, y);
}

void ChatDrawer::updateHandleStyle()
{
    const bool dark = ThemeManager::instance().isDark();
    const QString bg = dark ? QStringLiteral("rgba(28, 31, 37, 228)")
                            : QStringLiteral("rgba(255, 255, 255, 236)");
    const QString border = dark ? QStringLiteral("#3a4150") : QStringLiteral("#c5ccd9");
    m_handle->setStyleSheet(QStringLiteral(
        "QFrame { background: %1; border: 1px solid %2; border-right: none;"
        " border-top-left-radius: 8px; border-bottom-left-radius: 8px; }").arg(bg, border));

    const QString dotColor = m_hasUnread
        ? QStringLiteral("#f59e0b")
        : (dark ? QStringLiteral("#7aa3ff") : QStringLiteral("#2563eb"));
    m_handleDot->setStyleSheet(QStringLiteral(
        "QLabel { background: %1; border-radius: 2px; border: none; }").arg(dotColor));
}

void ChatDrawer::checkFullscreenGame()
{
    if (!m_sessionActive || !m_userEnabled || m_streamActive)
        return;
    const bool inGame = m_hideInFullscreen && isFullscreenGameRunning(m_activeStreamPid);
    if (inGame == m_hiddenByGame)
        return;
    m_hiddenByGame = inGame;
    if (m_hiddenByGame) {
        if (m_expanded) {
            m_expanded = false;
            m_panel->setVisible(false);
        }
        hide();
    } else if (canShow()) {
        updateGeometryForState();
        show();
    }
}

bool ChatDrawer::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == m_handle) {
        if (ev->type() == QEvent::MouseButtonPress) {
            auto *me = static_cast<QMouseEvent *>(ev);
            if (me->button() == Qt::LeftButton) {
                m_draggingHandle = true;
                m_dragMoved = false;
                m_dragStartGlobalY = int(me->globalPosition().y());
                m_dragStartWinY = y();
                return true;
            }
        } else if (ev->type() == QEvent::MouseMove && m_draggingHandle) {
            auto *me = static_cast<QMouseEvent *>(ev);
            const int dy = int(me->globalPosition().y()) - m_dragStartGlobalY;
            if (std::abs(dy) > 4)
                m_dragMoved = true;
            if (m_dragMoved) {
                if (const QScreen *scr = QGuiApplication::primaryScreen()) {
                    const QRect avail = scr->availableGeometry();
                    const int newY = std::clamp(m_dragStartWinY + dy, avail.top() + 8,
                                                avail.bottom() - height() - 8);
                    move(x(), newY);
                    m_anchorYRatio = std::clamp(((newY - avail.top()) * 100) / std::max(1, avail.height()), 10, 80);
                }
            }
            return true;
        } else if (ev->type() == QEvent::MouseButtonRelease && m_draggingHandle) {
            m_draggingHandle = false;
            if (m_dragMoved) {
                QSettings().setValue(QStringLiteral("ui/chatDrawerYRatio"), m_anchorYRatio);
            } else {
                toggleExpanded();
            }
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

void ChatDrawer::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData() && e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void ChatDrawer::dropEvent(QDropEvent *e)
{
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls()) {
        if (u.isLocalFile())
            paths << u.toLocalFile();
    }
    if (!paths.isEmpty()) {
        if (!m_expanded)
            setExpanded(true);
        if (m_panel)
            m_panel->sendLocalPaths(paths);
    }
}
