#include "StreamToolbar.h"

#include "PeerChat.h"
#include "ThemeManager.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

constexpr int kHandleW = 84;
constexpr int kHandleH = 10;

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
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                   | Qt::WindowDoesNotAcceptFocus);
#else
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                   | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
#endif
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    // 1. 顶部收起态细条拉手
    m_handle = new QFrame;
    m_handle->setFixedSize(kHandleW, kHandleH);
    m_handle->setCursor(Qt::PointingHandCursor);
    m_handle->setToolTip(QStringLiteral("移入展开远控快捷栏（截图 / 切屏 / 退出远控）"));
    root->addWidget(m_handle, 0, Qt::AlignHCenter);

    // 2. 展开态快捷按钮条
    m_bar = new QFrame;
    m_bar->setVisible(false);
    auto *bLay = new QHBoxLayout(m_bar);
    bLay->setContentsMargins(10, 5, 10, 5);
    bLay->setSpacing(6);

    auto makeBtn = [&](const QString &text, const QString &tip, bool danger = false) {
        auto *b = new QPushButton(text);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(26);
        b->setToolTip(tip);
        if (danger) {
            b->setStyleSheet(QStringLiteral(
                "QPushButton { background: #dc2626; color: #ffffff; border: none;"
                " border-radius: 6px; padding: 0 10px; font-weight: 600; }"
                "QPushButton:hover { background: #b91c1c; }"));
        }
        bLay->addWidget(b);
        return b;
    };

#ifdef Q_OS_MACOS
    const QString modPrefix = QStringLiteral("Ctrl+Option+Shift");
#else
    const QString modPrefix = QStringLiteral("Ctrl+Alt+Shift");
#endif
    auto *shotBtn = makeBtn(QStringLiteral("截图"),
                            QStringLiteral("截取当前远控画面并复制到剪贴板、保存到下载目录"));
    auto *mon1Btn = makeBtn(QStringLiteral("屏1"),
                            QStringLiteral("切换被控端显示器 1（快捷键：%1+F1）").arg(modPrefix));
    auto *mon2Btn = makeBtn(QStringLiteral("屏2"),
                            QStringLiteral("切换被控端显示器 2（快捷键：%1+F2）").arg(modPrefix));
    auto *fullBtn = makeBtn(QStringLiteral("全屏"),
                            QStringLiteral("切换全屏 / 窗口模式（快捷键：%1+X）").arg(modPrefix));
    auto *statBtn = makeBtn(QStringLiteral("性能"),
                            QStringLiteral("开关帧率与延迟统计浮层（快捷键：%1+S）").arg(modPrefix));
    auto *chatBtn = makeBtn(QStringLiteral("聊天"),
                            QStringLiteral("拉出 / 收起侧边聊天与文件互传抽屉"));
    auto *quitBtn = makeBtn(QStringLiteral("退出远控"),
                            QStringLiteral("直接结束本次远程控制（快捷键：%1+Q）").arg(modPrefix), true);

    m_toast = new QLabel;
    m_toast->setVisible(false);
    bLay->addWidget(m_toast);

    connect(shotBtn, &QPushButton::clicked, this, &StreamToolbar::takeScreenshot);
    connect(mon1Btn, &QPushButton::clicked, this, [this] { sendRemoteShortcut(0x70 /* VK_F1 */); });
    connect(mon2Btn, &QPushButton::clicked, this, [this] { sendRemoteShortcut(0x71 /* VK_F2 */); });
    connect(fullBtn, &QPushButton::clicked, this, [this] { sendRemoteShortcut('X'); });
    connect(statBtn, &QPushButton::clicked, this, [this] { sendRemoteShortcut('S'); });
    connect(chatBtn, &QPushButton::clicked, this, &StreamToolbar::toggleChatRequested);
    connect(quitBtn, &QPushButton::clicked, this, &StreamToolbar::disconnectRequested);

    root->addWidget(m_bar, 0, Qt::AlignHCenter);

    m_collapseTimer = new QTimer(this);
    m_collapseTimer->setSingleShot(true);
    m_collapseTimer->setInterval(700);
    connect(m_collapseTimer, &QTimer::timeout, this, [this] { setExpanded(false); });

    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    m_toastTimer->setInterval(1800);
    connect(m_toastTimer, &QTimer::timeout, this, [this] {
        m_toast->setVisible(false);
        adjustSize();
        updatePosition();
    });

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &StreamToolbar::updateStyle);
    updateStyle();
}

void StreamToolbar::attachToStream(qint64 moonlightPid, const QString &hostName, QScreen *screen)
{
    Q_UNUSED(hostName);
    m_streamPid = moonlightPid;
    m_screen = screen ? screen : QGuiApplication::primaryScreen();
    setExpanded(true);
    show();
    raise();
    // 启动串流后展示 3 秒，让用户一眼看到顶部快捷条，随后自动收起成细条不挡画面
    m_collapseTimer->start(3000);
}

void StreamToolbar::detach()
{
    m_collapseTimer->stop();
    m_streamPid = 0;
    hide();
}

void StreamToolbar::enterEvent(QEnterEvent *e)
{
    m_collapseTimer->stop();
    setExpanded(true);
    QWidget::enterEvent(e);
}

void StreamToolbar::leaveEvent(QEvent *e)
{
    m_collapseTimer->start(700);
    QWidget::leaveEvent(e);
}

void StreamToolbar::setExpanded(bool expanded)
{
    m_expanded = expanded;
    m_handle->setVisible(!expanded);
    m_bar->setVisible(expanded);
    adjustSize();
    updatePosition();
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
    const QString bg = dark ? QStringLiteral("rgba(24, 27, 33, 232)")
                            : QStringLiteral("rgba(255, 255, 255, 238)");
    const QString border = dark ? QStringLiteral("#3a4150") : QStringLiteral("#c5ccd9");
    const QString handleBg = dark ? QStringLiteral("rgba(122, 163, 255, 195)")
                                  : QStringLiteral("rgba(37, 99, 235, 190)");
    m_handle->setStyleSheet(QStringLiteral(
        "QFrame { background: %1; border-bottom-left-radius: 6px; border-bottom-right-radius: 6px; }")
        .arg(handleBg));
    m_bar->setStyleSheet(QStringLiteral(
        "QFrame { background: %1; border: 1px solid %2; border-top: none;"
        " border-bottom-left-radius: 10px; border-bottom-right-radius: 10px; }")
        .arg(bg, border));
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
            m_toast->setText(QStringLiteral("当前桌面环境不支持直接截屏"));
            ThemeManager::setTone(m_toast, "error");
            m_toast->setVisible(true);
            adjustSize();
            updatePosition();
            m_toastTimer->start();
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

        m_toast->setText(QStringLiteral("已截图并复制"));
        ThemeManager::setTone(m_toast, "online");
        m_toast->setVisible(true);
        adjustSize();
        updatePosition();
        m_toastTimer->start();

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
    m_toast->setText(keyName.isEmpty()
                         ? QStringLiteral("请按 %1 组合键").arg(modPrefix)
                         : QStringLiteral("请按 %1+%2").arg(modPrefix, keyName));
    ThemeManager::setTone(m_toast, "muted");
    m_toast->setVisible(true);
    adjustSize();
    updatePosition();
    m_toastTimer->start();
#endif
}
