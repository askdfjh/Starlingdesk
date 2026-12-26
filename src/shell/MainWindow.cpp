#include "MainWindow.h"

#include "DeviceIdentity.h"
#include "Icons.h"
#include "Pages.h"
#include "PeerChat.h"
#include "ChatPanel.h"
#include "PlatformPermissions.h"
#include "ServerConfig.h"
#include "StreamToolbar.h"
#include "SunshineHost.h"
#include "Tailnet.h"
#include "ThemeManager.h"
#include "ToggleSwitch.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QEvent>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSharedPointer>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QSysInfo>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kDevicesIdx = 0;
constexpr int kHostIdx = 1;
constexpr int kSettingsIdx = 2;
constexpr int kAuthIdx = 3;

struct StreamProfile {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int bitrateKbps = 8000;
    QString summary;
};

int evenDim(double v)
{
    const int n = std::max(640, int(std::lround(v)));
    return n & ~1;
}

QSize fitWithin(int srcW, int srcH, int maxW, int maxH)
{
    if (srcW <= 0 || srcH <= 0)
        return {1920, 1080};
    const double scale = std::min({1.0, double(maxW) / srcW, double(maxH) / srcH});
    return {evenDim(srcW * scale), evenDim(srcH * scale)};
}

int estimateBitrateKbps(int w, int h, int fps, int minKbps, int maxKbps)
{
    // 以 1080p60 ≈ 10Mbps 为基准，高刷按亚线性系数放大（帧间差异小，不需要严格线性翻倍）
    const double areaRatio = (double(w) * double(h)) / (1920.0 * 1080.0);
    const double fpsRatio = std::pow(double(fps) / 60.0, 0.85);
    const int raw = int(std::lround(10000.0 * areaRatio * fpsRatio));
    const int rounded = ((raw + 1000) / 2000) * 2000; // 取 2M 步进，显示更整洁
    return std::clamp(rounded, minKbps, maxKbps);
}

StreamProfile resolveStreamProfile(const QString &preset, const Device *dev, const QScreen *screen)
{
    if (preset == QStringLiteral("1080")) {
        return {1920, 1080, 60, 8000, QStringLiteral("1080p · 60Hz · 8M")};
    }
    if (preset == QStringLiteral("1440")) {
        return {2560, 1440, 60, 20000, QStringLiteral("2K · 60Hz · 20M")};
    }
    if (preset == QStringLiteral("4k")) {
        return {3840, 2160, 60, 40000, QStringLiteral("4K · 60Hz · 40M")};
    }

    // 自动匹配：按当前所在屏幕物理分辨率/刷新率 + 网络路径（直连/中继与延迟）综合计算
    int nativeW = 1920;
    int nativeH = 1080;
    int nativeHz = 60;
    if (screen) {
        const qreal dpr = screen->devicePixelRatio();
        nativeW = evenDim(screen->size().width() * dpr);
        nativeH = evenDim(screen->size().height() * dpr);
        const int hz = int(std::lround(screen->refreshRate()));
        if (hz >= 30)
            nativeHz = std::clamp(hz, 30, 240);
    }

    const bool direct = dev ? dev->direct : true;
    const int latency = dev ? dev->latency : -1;

    QSize target;
    int fps = 60;
    int bitrate = 10000;
    QString netTag;

    if (!direct) {
        // DERP 中继：优先保流畅
        target = fitWithin(nativeW, nativeH, 1920, 1200);
        fps = (latency > 120) ? 30 : std::min(nativeHz, 60);
        bitrate = (latency > 120) ? 6000 : 8000;
        netTag = latency >= 0 ? QStringLiteral("中继 %1ms").arg(latency) : QStringLiteral("中继");
    } else if (latency >= 0 && latency <= 15) {
        // 局域网 / 同城极低延迟直连：放开原生分辨率（最高 4K）与原生高刷（最高 240Hz，如 2K 165Hz）
        target = fitWithin(nativeW, nativeH, 3840, 2400);
        fps = std::min(nativeHz, 240);
        bitrate = estimateBitrateKbps(target.width(), target.height(), fps, 10000, 80000);
        netTag = QStringLiteral("直连 %1ms").arg(latency);
    } else if (latency < 0 || latency <= 50) {
        // 普通跨网直连：最高 2K，低延迟可到 120Hz，避免打满家宽上行
        target = fitWithin(nativeW, nativeH, 2560, 1600);
        const int fpsCap = (latency >= 0 && latency <= 30) ? 120 : 60;
        fps = std::min(nativeHz, fpsCap);
        bitrate = estimateBitrateKbps(target.width(), target.height(), fps, 10000, 35000);
        netTag = latency >= 0 ? QStringLiteral("直连 %1ms").arg(latency) : QStringLiteral("直连");
    } else {
        // 高延迟直连：收敛到 1080p 60Hz 保稳
        target = fitWithin(nativeW, nativeH, 1920, 1200);
        fps = std::min(nativeHz, 60);
        bitrate = 10000;
        netTag = QStringLiteral("直连 %1ms").arg(latency);
    }

    const QString summary = QStringLiteral("自动 %1×%2 · %3Hz · %4M · %5")
                                .arg(target.width())
                                .arg(target.height())
                                .arg(fps)
                                .arg(bitrate / 1000)
                                .arg(netTag);
    return {target.width(), target.height(), fps, bitrate, summary};
}

} // namespace

// 侧边栏导航项：左侧线性图标 + 文字 + 右侧徽标/权限点，背景仍交给 QSS 绘制。
class NavButton : public QPushButton {
public:
    explicit NavButton(const QString &text, QWidget *parent = nullptr)
        : QPushButton(parent), m_text(text)
    {
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(32);
        setIconSize(QSize(16, 16));
        setFocusPolicy(Qt::NoFocus);
    }

    void setBadge(const QString &text)
    {
        if (m_badge == text)
            return;
        m_badge = text;
        update();
    }

    void setDotVisible(bool on)
    {
        if (m_dot == on)
            return;
        m_dot = on;
        update();
    }

    void setContentColor(const QColor &color)
    {
        if (m_color == color)
            return;
        m_color = color;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStylePainter p(this);
        QStyleOptionButton opt;
        initStyleOption(&opt);
        opt.text.clear();
        opt.icon = QIcon();
        p.drawControl(QStyle::CE_PushButton, opt);

        const QRect content = rect().adjusted(10, 0, -10, 0);
        const int iconSize = 16;
        const QPixmap pm = icon().pixmap(QSize(iconSize, iconSize));
        if (!pm.isNull())
            p.drawPixmap(content.left(), (height() - iconSize) / 2, pm);

        QColor fg = m_color;
        if (underMouse() && !property("active").toBool())
            fg = fg.darker(130);

        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(property("active").toBool() ? QFont::DemiBold : QFont::Medium);

        int badgeWidth = 0;
        if (!m_badge.isEmpty()) {
            QFont bf = font();
            bf.setPixelSize(11);
            badgeWidth = QFontMetrics(bf).horizontalAdvance(m_badge);
            QColor bc = fg;
            bc.setAlphaF(0.72);
            p.setFont(bf);
            p.setPen(bc);
            p.drawText(QRect(content.right() - badgeWidth, 0, badgeWidth, height()),
                       Qt::AlignRight | Qt::AlignVCenter, m_badge);
            badgeWidth += 8;
        } else if (m_dot) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(QStringLiteral("#d97706")));
            p.drawEllipse(QPointF(content.right() - 3.5, height() / 2.0), 3.5, 3.5);
            badgeWidth = 15;
        }

        const int textLeft = content.left() + iconSize + 8;
        const QRect textRect(textLeft, 0, content.right() - badgeWidth - textLeft, height());
        p.setFont(f);
        p.setPen(fg);
        const QString elided = QFontMetrics(f).elidedText(m_text, Qt::ElideRight, textRect.width());
        p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
    }

private:
    QString m_text;
    QString m_badge;
    bool m_dot = false;
    QColor m_color;
};

namespace {

void setActiveProp(QPushButton *btn, bool active)
{
    btn->setProperty("active", active);
    if (QStyle *st = btn->style()) {
        st->unpolish(btn);
        st->polish(btn);
    }
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QWidget(parent)
{
    setWindowTitle(QStringLiteral("Starlingdesk"));
    resize(740, 540);
    setMinimumSize(620, 440);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ---------- 主窗口顶栏：品牌 + 互传入口（聊天面板从顶栏下方下拉展开） ----------
    m_topBar = new QFrame;
    m_topBar->setObjectName(QStringLiteral("topBar"));
    m_topBar->setFixedHeight(46);
    auto *tbLay = new QHBoxLayout(m_topBar);
    tbLay->setContentsMargins(18, 0, 12, 0);
    tbLay->setSpacing(8);
    auto *brand = new QLabel(QStringLiteral("Starlingdesk"));
    brand->setObjectName(QStringLiteral("brand"));
    tbLay->addWidget(brand);
    tbLay->addStretch(1);
    m_topChatBtn = new QPushButton(QStringLiteral("互传"));
    m_topChatBtn->setObjectName(QStringLiteral("topChatBtn"));
    m_topChatBtn->setCursor(Qt::PointingHandCursor);
    m_topChatBtn->setFixedHeight(30);
    m_topChatBtn->setIconSize(QSize(16, 16));
    m_topChatBtn->setFocusPolicy(Qt::NoFocus);
    m_topChatBtn->setToolTip(QStringLiteral("聊天与文件互传"));
    m_topChatBtn->setVisible(false);
    tbLay->addWidget(m_topChatBtn);
    outer->addWidget(m_topBar);

    auto *root = new QHBoxLayout;
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---------- 左侧纤细导航栏 ----------
    m_sidebar = new QFrame;
    m_sidebar->setObjectName(QStringLiteral("sidebar"));
    m_sidebar->setFixedWidth(192);

    auto *sideLay = new QVBoxLayout(m_sidebar);
    sideLay->setContentsMargins(10, 14, 10, 12);
    sideLay->setSpacing(4);

    m_navDevices = new NavButton(QStringLiteral("设备"));
    m_navHost = new NavButton(QStringLiteral("被控"));
    m_navSettings = new NavButton(QStringLiteral("设置"));
    for (auto *b : {m_navDevices, m_navHost, m_navSettings}) {
        b->setObjectName(QStringLiteral("navBtn"));
        b->setCursor(Qt::PointingHandCursor);
        sideLay->addWidget(b);
    }
    sideLay->addStretch(1);

    // 底部：允许被控开关 + 账号/IP 胶囊
    auto *hostRow = new QHBoxLayout;
    hostRow->setContentsMargins(6, 4, 4, 6);
    hostRow->addWidget(new QLabel(QStringLiteral("允许被控")));
    hostRow->addStretch(1);
    m_sideHostSwitch = new ToggleSwitch;
    hostRow->addWidget(m_sideHostSwitch);
    sideLay->addLayout(hostRow);

    auto *accCard = new QPushButton;
    accCard->setObjectName(QStringLiteral("accountCard"));
    accCard->setCursor(Qt::PointingHandCursor);
    // QPushButton 的 sizeHint 不包含子布局，必须给最小高度，否则账号/IP 会被裁成一条白条
    accCard->setMinimumHeight(48);
    accCard->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *accLay = new QVBoxLayout(accCard);
    accLay->setContentsMargins(10, 8, 10, 8);
    accLay->setSpacing(2);
    m_sideAccount = new QLabel(QStringLiteral("● 连接中…"));
    ThemeManager::setTone(m_sideAccount, "muted");
    QFont accFont = m_sideAccount->font();
    accFont.setPixelSize(12);
    m_sideAccount->setFont(accFont);
    m_sideIp = new QLabel(QStringLiteral("—"));
    m_sideIp->setObjectName(QStringLiteral("tag"));
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPixelSize(11);
    m_sideIp->setFont(mono);
    accLay->addWidget(m_sideAccount);
    accLay->addWidget(m_sideIp);
    sideLay->addWidget(accCard);

    root->addWidget(m_sidebar);

    // ---------- 右侧页面栈 ----------
    m_pages = new QStackedWidget;
    m_devicesPage = new DevicesPage;
    m_hostPage = new HostPage;
    m_settingsPage = new SettingsPage;
    m_authPage = new AuthPage;

    m_pages->addWidget(m_devicesPage);  // 0
    m_pages->addWidget(m_hostPage);     // 1
    m_pages->addWidget(m_settingsPage); // 2
    m_pages->addWidget(m_authPage);     // 3
    root->addWidget(m_pages, 1);
    outer->addLayout(root, 1);

    // 导航连接
    connect(m_navDevices, &QPushButton::clicked, this, [this] { switchPage(kDevicesIdx); });
    connect(m_navHost, &QPushButton::clicked, this, [this] { switchPage(kHostIdx); });
    connect(m_navSettings, &QPushButton::clicked, this, [this] { switchPage(kSettingsIdx); });
    connect(accCard, &QPushButton::clicked, this, [this] {
        m_manualLogin = true;
        m_authPage->setBackVisible(true);
        m_authPage->setHint(QString());
        switchPage(kAuthIdx);
    });

    // 页面事件
    connect(m_devicesPage, &DevicesPage::refreshRequested, this, &MainWindow::refresh);
    connect(m_devicesPage, &DevicesPage::connectRequested, this, &MainWindow::connectTo);
    connect(m_devicesPage, &DevicesPage::openPermissionsRequested, this, [this] {
        switchPage(kHostIdx);
    });
    connect(m_hostPage, &HostPage::allowToggled, this, &MainWindow::onAllowToggled);
    connect(m_hostPage, &HostPage::hostDisplayConfigChanged, this, [this] {
        if (m_host)
            m_host->applyDisplayConfig();
    });
    connect(m_sideHostSwitch, &QAbstractButton::toggled, this, &MainWindow::onAllowToggled);

    connect(m_authPage, &AuthPage::loginRequested, this, [this](const QString &u, const QString &p) {
        m_net->login(u, p);
    });
    connect(m_authPage, &AuthPage::registerRequested, this, [this](const QString &u, const QString &p) {
        m_net->registerAndLogin(u, p);
    });
    connect(m_authPage, &AuthPage::backRequested, this, [this] {
        m_manualLogin = false;
        m_authPage->setBackVisible(false);
        m_authPage->setHint(QString());
        const QString server = ServerConfig::loadConfiguredServerUrl();
        if (server.isEmpty()) {
            // 还没配置服务器时无处可回，留在连接页
            m_authPage->setServerState(false, QString());
            switchPage(kAuthIdx);
            return;
        }
        m_authPage->setServerState(true, ServerConfig::serverDisplay(server));
        switchPage(kDevicesIdx);
        refresh();
    });

    // 服务器配置：拖拽/选择文件、粘贴地址、切换服务器
    connect(m_authPage, &AuthPage::configFileDropped, this, &MainWindow::handleConfigFile);
    connect(m_authPage, &AuthPage::serverTextDropped, this, &MainWindow::handleServerText);
    connect(m_authPage, &AuthPage::serverConnectRequested, this, &MainWindow::connectServer);
    connect(m_authPage, &AuthPage::switchServerRequested, this, &MainWindow::showConnectServerPage);
    connect(m_settingsPage, &SettingsPage::switchServerRequested, this,
            &MainWindow::showConnectServerPage);

    // 后端服务
    m_net = new Tailnet(this);
    connect(m_net, &Tailnet::loginFinished, this, [this](bool ok, const QString &error) {
        m_authPage->setBusy(false);
        if (ok) {
            m_manualLogin = false;
            m_authPage->setBackVisible(false);
            switchPage(kDevicesIdx);
            // 登录后立刻同步设备公钥，点连接才能 0 秒直连
            if (m_identity) {
                const QSettings settings;
                m_identity->setToken(settings.value(QStringLiteral("account/token")).toString());
                m_identity->sync(true);
            }
            refresh();
        } else if (!error.isEmpty()) {
            m_authPage->setHint(error, "error");
        }
    });
    connect(m_net, &Tailnet::refreshed, this, &MainWindow::onTailnetRefreshed);

    m_identity = new DeviceIdentity(this);
    m_probe = privateNetworkManager(this);

    m_host = new SunshineHost(this);
    m_host->setIdentity(m_identity);
    connect(m_identity, &DeviceIdentity::devicesUpdated, this, [this] {
        if (m_host)
            m_host->applyTrustedDevices(m_identity->peers());
    });
    connect(m_host, &SunshineHost::changed, this, &MainWindow::refresh);

    // 同账号 P2P 聊天/文件互传服务 + 桌面顶栏聊天下拉 + 远控顶栏快捷条
    m_chat = new PeerChat(this);
    m_streamToolbar = new StreamToolbar;
    m_streamToolbar->setChat(m_chat);

    m_chatUserEnabled = QSettings().value(QStringLiteral("ui/chatDrawerEnabled"), true).toBool();
    m_chatPopup = new QWidget(this);
    m_chatPopup->setObjectName(QStringLiteral("topChatPopup"));
    m_chatPopup->setVisible(false);
    auto *popLay = new QVBoxLayout(m_chatPopup);
    popLay->setContentsMargins(0, 0, 0, 0);
    popLay->setSpacing(0);
    m_topChatPanel = new ChatPanel(m_chatPopup);
    m_topChatPanel->setChat(m_chat);
    m_topChatPanel->setCloseButtonVisible(true);
    popLay->addWidget(m_topChatPanel);
    connect(m_topChatBtn, &QPushButton::clicked, this, &MainWindow::toggleChatPopup);
    connect(m_topChatPanel, &ChatPanel::closeRequested, this, [this] { setChatPopupVisible(false); });
    connect(m_topChatPanel, &ChatPanel::unreadChanged, this, [this](bool unread) {
        m_topChatUnread = unread;
        updateTopChatButton();
    });
    connect(m_topChatPanel, &ChatPanel::attentionRequested, this, [this] {
        // 对方请求发送大文件时，把主窗口与顶栏聊天面板露出来提醒确认
        if (!m_chatAvailable || !m_chatUserEnabled)
            return;
        if (m_streamToolbar && m_streamToolbar->isAttached())
            return;
        showNormal();
        raise();
        activateWindow();
        setChatPopupVisible(true);
    });
    connect(m_settingsPage, &SettingsPage::chatDrawerEnabledChanged, this, [this](bool on) {
        m_chatUserEnabled = on;
        if (!on)
            setChatPopupVisible(false);
        updateTopChatButton();
    });
    connect(m_streamToolbar, &StreamToolbar::disconnectRequested, this, [this] {
        if (m_streamProc && m_streamProc->state() != QProcess::NotRunning) {
            m_userStoppingStream = true;
            m_streamProc->terminate();
            QTimer::singleShot(1500, this, [this] {
                if (m_streamProc && m_streamProc->state() != QProcess::NotRunning)
                    m_streamProc->kill();
            });
        }
    });
    connect(m_streamToolbar, &StreamToolbar::stopHostRequested, this, [this] {
        // 被控快捷条上的「停止被控」：停止 Sunshine 并断开当前远程控制
        onAllowToggled(false);
    });
    // 本机被远端观看/控制时，在屏幕顶部弹出「正在被控」快捷条
    connect(m_host, &SunshineHost::activeSessionChanged, this, [this](bool active) {
        if (!m_streamToolbar)
            return;
        if (active) {
            if (!m_streamToolbar->isAttached()) {
                QScreen *scr = (windowHandle() && windowHandle()->screen())
                    ? windowHandle()->screen()
                    : QGuiApplication::primaryScreen();
                m_streamToolbar->attachToHost(QSysInfo::machineHostName(), scr);
            }
        } else if (m_streamToolbar->isHostMode()) {
            m_streamToolbar->detach();
        }
    });

    // 托盘“退出”等非窗口关闭路径也要停掉被控端、聊天服务与随包网络层
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        if (m_streamToolbar) {
            m_streamToolbar->detach();
            m_streamToolbar->deleteLater();
        }
        if (m_chat)
            m_chat->stop();
        if (m_host)
            m_host->shutdown();
        if (m_net)
            m_net->shutdown();
    });
    connect(m_host, &SunshineHost::toggleFinished, this,
            [this](bool on, bool ok, const QString &error) {
        syncHostUi(on && ok, true);
        if (!on)
            m_devicesPage->setStatus(QStringLiteral("已关闭被控"));
        else if (ok)
            m_devicesPage->setStatus(QString());
        else
            m_devicesPage->setStatus(QStringLiteral("被控未能启动：%1")
                                         .arg(error.isEmpty() ? QStringLiteral("见日志") : error));
        refresh();
    });

    // 服务器初始状态：私有包或已导入过配置 → 直接注册登录；空包 → 先连接服务器
    const QString initialServer = ServerConfig::loadConfiguredServerUrl();
    m_authPage->setServerState(!initialServer.isEmpty(),
                               ServerConfig::serverDisplay(initialServer));
    m_settingsPage->setServerUrl(initialServer);

    setupTray();
    setupShortcuts();
#ifdef Q_OS_MACOS
    syncHostUi(false, false);
    m_sideHostSwitch->setToolTip(QStringLiteral("macOS 端当前仅支持控制其他设备，暂不支持被控"));
#endif
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        updateNavIcons();
        updateTopChatButton();
    });
    updateNavIcons();
    switchPage(kAuthIdx);

    QTimer::singleShot(0, this, &MainWindow::refresh);
    QTimer::singleShot(350, this, &MainWindow::checkClipboardShareToken);
    auto *timer = new QTimer(this);
    timer->setInterval(30000); // LocalAPI watch-ipn-bus 实时推送为主，30 秒低频兜底巡检
    connect(timer, &QTimer::timeout, this, &MainWindow::refresh);
    timer->start();
}

void MainWindow::switchPage(int index)
{
    m_pages->setCurrentIndex(index);
    m_sidebar->setVisible(index != kAuthIdx);
    if (index == kAuthIdx)
        setChatPopupVisible(false);
    setActiveProp(m_navDevices, index == kDevicesIdx);
    setActiveProp(m_navHost, index == kHostIdx);
    setActiveProp(m_navSettings, index == kSettingsIdx);
    updateNavIcons();
}

void MainWindow::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    positionChatPopup();
}

void MainWindow::setChatAvailable(bool available)
{
    if (m_chatAvailable == available)
        return;
    m_chatAvailable = available;
    if (!available)
        setChatPopupVisible(false);
    updateTopChatButton();
}

void MainWindow::updateTopChatButton()
{
    if (!m_topChatBtn)
        return;
    const bool show = m_chatAvailable && m_chatUserEnabled;
    m_topChatBtn->setVisible(show);
    const bool open = m_chatPopup && m_chatPopup->isVisible();
    setActiveProp(m_topChatBtn, open);

    const bool dark = ThemeManager::instance().isDark();
    const QColor accent = dark ? QColor(QStringLiteral("#7aa3ff"))
                               : QColor(QStringLiteral("#2563eb"));
    const QColor muted = dark ? QColor(QStringLiteral("#8b93a1"))
                              : QColor(QStringLiteral("#666e7d"));
    const QColor color = open ? accent : muted;
    const bool unread = m_topChatUnread && !open;
    m_topChatBtn->setIcon(Icons::render(16, color, [unread, dark](QPainter &p, qreal) {
        QPainterPath path;
        path.addRoundedRect(QRectF(1.7, 2.3, 12.6, 9.4), 3.2, 3.2);
        p.drawPath(path);
        p.drawLine(QPointF(5.2, 11.5), QPointF(3.9, 14.2));
        p.drawLine(QPointF(3.9, 14.2), QPointF(7.8, 11.6));
        if (unread) {
            p.setPen(Qt::NoPen);
            p.setBrush(dark ? QColor(QStringLiteral("#f87171"))
                            : QColor(QStringLiteral("#dc2626")));
            p.drawEllipse(QPointF(12.9, 3.0), 2.3, 2.3);
        }
    }));
    m_topChatBtn->setIconSize(QSize(16, 16));
}

void MainWindow::toggleChatPopup()
{
    if (!m_chatPopup)
        return;
    setChatPopupVisible(!m_chatPopup->isVisible());
}

void MainWindow::setChatPopupVisible(bool visible)
{
    if (!m_chatPopup || !m_topChatPanel)
        return;
    if (visible) {
        if (!m_chatAvailable || !m_chatUserEnabled)
            return;
        positionChatPopup();
        m_chatPopup->show();
        m_chatPopup->raise();
        m_topChatPanel->clearUnread();
        m_topChatUnread = false;
        m_topChatPanel->scrollToLatest();
        m_topChatPanel->focusInput();
    } else if (m_chatPopup->isVisible()) {
        m_chatPopup->hide();
    }
    updateTopChatButton();
}

void MainWindow::positionChatPopup()
{
    if (!m_chatPopup || !m_topBar)
        return;
    const int margin = 12;
    const int gap = 6;
    const int w = qMin(392, qMax(300, width() - margin * 2));
    const int top = m_topBar->geometry().bottom() + gap;
    const int h = qMax(280, height() - top - margin);
    const int x = qMax(margin, width() - margin - w);
    m_chatPopup->setGeometry(x, top, w, h);
}

void MainWindow::updateNavIcons()
{
    const bool dark = ThemeManager::instance().isDark();
    const QColor accent = dark ? QColor(QStringLiteral("#7aa3ff"))
                               : QColor(QStringLiteral("#2563eb"));
    const QColor muted = dark ? QColor(QStringLiteral("#8b93a1"))
                              : QColor(QStringLiteral("#666e7d"));

    const int idx = m_pages->currentIndex();
    m_navDevices->setIcon(Icons::navDevices(idx == kDevicesIdx ? accent : muted));
    m_navHost->setIcon(Icons::navHost(idx == kHostIdx ? accent : muted));
    m_navSettings->setIcon(Icons::navSettings(idx == kSettingsIdx ? accent : muted));
    m_navDevices->setContentColor(idx == kDevicesIdx ? accent : muted);
    m_navHost->setContentColor(idx == kHostIdx ? accent : muted);
    m_navSettings->setContentColor(idx == kSettingsIdx ? accent : muted);
    for (auto *b : {m_navDevices, m_navHost, m_navSettings})
        b->setIconSize(QSize(16, 16));
}

void MainWindow::setupShortcuts()
{
    const QKeySequence refreshKey(QKeySequence::Refresh);
    connect(new QShortcut(refreshKey, this), &QShortcut::activated,
            this, &MainWindow::refresh);
    const QKeySequence ctrlR(Qt::CTRL | Qt::Key_R);
    if (refreshKey != ctrlR) {
        connect(new QShortcut(ctrlR, this), &QShortcut::activated,
                this, &MainWindow::refresh);
    }

    const QKeySequence prefsKey(QKeySequence::Preferences);
    if (!prefsKey.isEmpty()) {
        connect(new QShortcut(prefsKey, this), &QShortcut::activated, this, [this] {
            if (m_pages->currentIndex() != kAuthIdx)
                switchPage(kSettingsIdx);
        });
    }

    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_1), this), &QShortcut::activated,
            this, [this] { if (m_pages->currentIndex() != kAuthIdx) switchPage(kDevicesIdx); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_2), this), &QShortcut::activated,
            this, [this] { if (m_pages->currentIndex() != kAuthIdx) switchPage(kHostIdx); });
    connect(new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_3), this), &QShortcut::activated,
            this, [this] { if (m_pages->currentIndex() != kAuthIdx) switchPage(kSettingsIdx); });

    const QKeySequence closeKey(QKeySequence::Close);
    if (!closeKey.isEmpty()) {
        connect(new QShortcut(closeKey, this), &QShortcut::activated,
                this, &QWidget::close);
    }

    const QKeySequence quitKey(QKeySequence::Quit);
    if (!quitKey.isEmpty()) {
        connect(new QShortcut(quitKey, this), &QShortcut::activated, this, [this] {
            m_quitting = true;
            if (m_tray)
                m_tray->hide();
            qApp->quit();
        });
    }
}

void MainWindow::syncHostUi(bool on, bool enabled)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(on);
    Q_UNUSED(enabled);
    m_toggling = true;
    m_sideHostSwitch->setEnabled(false);
    m_sideHostSwitch->setChecked(false);
    m_hostPage->setSwitchEnabled(false);
    m_hostPage->setHostRunning(false);
    if (m_trayAllow) {
        m_trayAllow->setEnabled(false);
        m_trayAllow->setChecked(false);
    }
    m_toggling = false;
#else
    m_toggling = true;
    m_sideHostSwitch->setEnabled(enabled);
    m_sideHostSwitch->setChecked(on);
    m_hostPage->setSwitchEnabled(enabled);
    m_hostPage->setHostRunning(on);
    if (m_trayAllow) {
        m_trayAllow->setEnabled(enabled);
        m_trayAllow->setChecked(on);
    }
    m_toggling = false;
#endif
}

void MainWindow::refresh()
{
    if (!ServerConfig::isServerConfigured()) {
        // 没配服务器时不去启动网络层，避免空包一开局就报“网络层未就绪”
        m_sideAccount->setText(QStringLiteral("● 未配置服务器"));
        ThemeManager::setTone(m_sideAccount, "muted");
        m_sideIp->setText(QStringLiteral("—"));
        return;
    }
    m_net->requestRefresh();
}

void MainWindow::onTailnetRefreshed(const TailnetState &st)
{
    m_lastNetOk = st.ok;
    if (PlatformPermissions::needsSystemPermissionCheck()) {
        m_hostPage->refreshPermissions(st.ok);
#ifndef Q_OS_MACOS
        const auto ps = PlatformPermissions::query();
        const bool missing = !ps.screenRecording || !ps.accessibility;
        m_devicesPage->setMissingPermissions(missing);
        m_navHost->setDotVisible(missing);
#else
        // macOS 当前仅作为控制端，不需要为了被控端权限在设备页持续弹窗提醒
        m_devicesPage->setMissingPermissions(false);
        m_navHost->setDotVisible(false);
#endif
    }

    if (!st.ok) {
        setChatAvailable(false);
        m_devicesPage->clearDevices();
        m_devices.clear();
        m_lastSignature.clear();
        m_navDevices->setBadge(QString());
        const QString err = st.error.isEmpty() ? QStringLiteral("网络层未就绪") : st.error;
        m_sideAccount->setText(QStringLiteral("● %1").arg(err));
        ThemeManager::setTone(m_sideAccount, "error");
        m_sideIp->setText(QStringLiteral("—"));
        if (m_pages->currentIndex() == kAuthIdx && !m_authPage->isBusy())
            m_authPage->setHint(err, "error");
        return;
    }

    const bool needsLogin = st.backend == QStringLiteral("NeedsLogin")
        || st.backend == QStringLiteral("Stopped")
        || st.backend == QStringLiteral("NoState")
        || st.backend.isEmpty();
    if (needsLogin) {
        m_hostAuto = false;
        m_devicesPage->clearDevices();
        m_devices.clear();
        m_lastSignature.clear();
        m_navDevices->setBadge(QString());
        if (m_chat)
            m_chat->stop();
        setChatAvailable(false);
        switchPage(kAuthIdx);
        return;
    }

    if (!m_manualLogin && m_pages->currentIndex() == kAuthIdx)
        switchPage(kDevicesIdx);

    QStringList sig{st.backend, st.login, st.selfHost, st.selfIp};
    // 不带 endpoint：直连/中继地址会随网络抖动，会把整页设备卡反复重建
    for (const Device &d : st.devices)
        sig << d.host << d.os << d.ip
            << (d.online ? QStringLiteral("1") : QStringLiteral("0"))
            << (d.direct ? QStringLiteral("1") : QStringLiteral("0"));
    const QString signature = sig.join(QChar(0x1f));

    const bool running = st.backend == QStringLiteral("Running");
    m_devices = st.devices;
    if (running && m_chat) {
        m_chat->setSelfInfo(st.selfHost, st.selfIp);
        m_chat->start();
    }
    if (m_topChatPanel)
        m_topChatPanel->setDevices(st.devices);
    setChatAvailable(running);
    if (m_streamToolbar)
        m_streamToolbar->setDevices(st.devices);
    if (running && m_identity)
        m_identity->sync(); // 内部按 60 秒节流，顺带把新设备公钥同步到被控端
    if (signature != m_lastSignature) {
        m_lastSignature = signature;
        m_sideAccount->setText(running ? QStringLiteral("● %1").arg(st.login)
                                       : QStringLiteral("● 接入中…"));
        ThemeManager::setTone(m_sideAccount, running ? "online" : "relay");
        m_sideIp->setText(st.selfIp.isEmpty() ? QStringLiteral("—") : st.selfIp);
        m_hostPage->setSelfIp(st.selfIp);
        m_devicesPage->setDevices(st.devices);
        int online = 0;
        for (const Device &d : st.devices) {
            if (d.online)
                ++online;
        }
        m_navDevices->setBadge(online > 0 ? QString::number(online) : QString());
    }

#ifndef Q_OS_MACOS
    const bool hostOn = m_host->running();
    if (!m_host->busy() && m_sideHostSwitch->isChecked() != hostOn)
        syncHostUi(hostOn, true);

    if (running && !m_hostAuto && !hostOn && !m_host->busy()) {
        syncHostUi(true, true);
        onAllowToggled(true);
    }
#endif
}

void MainWindow::connectTo(const QString &ip)
{
    if (m_awaitingPeer)
        return;
    // 零配对：客户端证书与被控端证书都已通过账号服务同步，点连接直接串流
    QString hostname;
    for (const Device &d : m_devices) {
        if (d.ip == ip) {
            hostname = d.host;
            break;
        }
    }

    const PeerDevice *peer = m_identity->peerFor(ip, hostname);
    // 对端之前是纯主控端（有主机名但没主机公钥）时不能走快速分支，
    // 否则 prepareMoonlight 会直接失败；落到下面等一次公钥同步再续连
    if (peer && !peer->hostCert.isEmpty() && !peer->hostUniqueId.isEmpty()) {
        QString error;
        if (!m_identity->prepareMoonlight(*peer, ip, &error)) {
            m_devicesPage->setStatus(QStringLiteral("无法准备串流：%1").arg(error));
            m_identity->sync(true);
            return;
        }
        launchStream(ip);
        return;
    }

    // 主机名重复或还没对上：用 serverinfo 的 uniqueid 精确匹配一次
    m_devicesPage->setStatus(QStringLiteral("正在同步 %1 的设备公钥…").arg(hostname.isEmpty() ? ip : hostname));
    m_identity->sync(true);
    connectResolved(ip, QString());
}

void MainWindow::connectResolved(const QString &ip, const QString &uniqueId)
{
    if (!uniqueId.isEmpty()) {
        const PeerDevice *peer = m_identity->peerByUniqueId(uniqueId);
        if (!peer || peer->hostCert.isEmpty() || peer->hostUniqueId.isEmpty()) {
            if (m_identity->token().isEmpty()) {
                m_devicesPage->setStatus(QStringLiteral("请先登录账号"));
                return;
            }
            // 内网 serverinfo 通常比公网公钥同步先返回；等本次同步结束再判断一次，
            // 否则刚登录/刚新增设备/对端刚开启被控时第一次点击必然失败
            m_awaitingPeer = true;
            m_devicesPage->setStatus(QStringLiteral("正在同步对端公钥…"));
            connect(m_identity, &DeviceIdentity::syncFinished, this,
                    [this, ip, uniqueId](bool ok, const QString &error) {
                m_awaitingPeer = false;
                const PeerDevice *found = m_identity->peerByUniqueId(uniqueId);
                if (!found || found->hostCert.isEmpty() || found->hostUniqueId.isEmpty()) {
                    m_devicesPage->setStatus(
                        ok ? QStringLiteral("对端尚未开启被控")
                           : QStringLiteral("公钥同步失败：%1").arg(error));
                    return;
                }
                QString prepareError;
                if (!m_identity->prepareMoonlight(*found, ip, &prepareError)) {
                    m_devicesPage->setStatus(QStringLiteral("无法准备串流：%1").arg(prepareError));
                    return;
                }
                launchStream(ip);
            }, Qt::SingleShotConnection);
            m_identity->sync(true);
            return;
        }
        QString error;
        if (!m_identity->prepareMoonlight(*peer, ip, &error)) {
            m_devicesPage->setStatus(QStringLiteral("无法准备串流：%1").arg(error));
            return;
        }
        launchStream(ip);
        return;
    }

    // 用 serverinfo 拿到对端真实主体标识（Sunshine root.uniqueid），再匹配公钥
    QNetworkRequest req(QUrl(QStringLiteral("http://%1:47989/serverinfo").arg(ip)));
    req.setTransferTimeout(5000);
    QNetworkReply *reply = m_probe->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, ip] {
        reply->deleteLater();
        const QString body = QString::fromUtf8(reply->readAll());
        const QRegularExpression re(QStringLiteral("<uniqueid>([^<]+)</uniqueid>"));
        const QRegularExpressionMatch match = re.match(body);
        if (!match.hasMatch()) {
            m_devicesPage->setStatus(QStringLiteral("对端尚未就绪，稍后重试"));
            return;
        }
        connectResolved(ip, match.captured(1).trimmed());
    });
}

void MainWindow::launchStream(const QString &ip)
{
    const QString moonlight = findTool(QStringLiteral("moonlight"));
    if (moonlight.isEmpty()) {
        m_devicesPage->setStatus(QStringLiteral("缺少 moonlight 组件"));
        return;
    }

    const Device *targetDev = nullptr;
    for (const Device &d : m_devices) {
        if (d.ip == ip) {
            targetDev = &d;
            break;
        }
    }
    QScreen *screen = (windowHandle() && windowHandle()->screen())
        ? windowHandle()->screen()
        : QGuiApplication::primaryScreen();
    const StreamProfile prof = resolveStreamProfile(m_devicesPage->currentPreset(), targetDev, screen);

    const QString targetName = (targetDev && !targetDev->host.isEmpty()) ? targetDev->host : ip;
    m_devicesPage->setStatus(QStringLiteral("正在连接 %1（%2）…").arg(targetName, prof.summary));
    auto *proc = new QProcess(this);
    m_streamProc = proc;
    m_userStoppingStream = false;
    proc->setProgram(moonlight);
    // 便携模式：cwd 下有 portable.dat 时配置写到 cwd，绝不碰用户系统里的官方 Moonlight
    proc->setWorkingDirectory(m_identity->moonlightDir());
    // 全屏改用 borderless（无边框全屏），保证远控顶栏快捷条与顶栏聊天面板不被独占全屏遮挡
    QStringList args{QStringLiteral("stream"), ip, QStringLiteral("Desktop"),
                     QStringLiteral("--resolution"),
                     QStringLiteral("%1x%2").arg(prof.width).arg(prof.height),
                     QStringLiteral("--fps"), QString::number(prof.fps),
                     QStringLiteral("--bitrate"), QString::number(prof.bitrateKbps),
                     QStringLiteral("--absolute-mouse"),
                     QStringLiteral("--display-mode"),
                     m_devicesPage->isFullscreen() ? QStringLiteral("borderless")
                                                   : QStringLiteral("windowed")};
    if (prof.fps > 60)
        args << QStringLiteral("--frame-pacing");
    proc->setArguments(args);
    proc->setProcessChannelMode(QProcess::MergedChannels);

    auto output = QSharedPointer<QByteArray>::create();
    connect(proc, &QProcess::readyRead, this, [proc, output] {
        output->append(proc->readAll());
        if (output->size() > 8192)
            output->remove(0, output->size() - 4096);
    });
    connect(proc, &QProcess::started, this, [this, proc, targetName, screen] {
        setChatPopupVisible(false);
        if (m_streamToolbar)
            m_streamToolbar->attachToStream(proc->processId(), targetName, screen);
    });
    connect(proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            if (m_streamToolbar)
                m_streamToolbar->detach();
            m_devicesPage->setStatus(QStringLiteral("串流组件启动失败"));
        }
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, output](int code, QProcess::ExitStatus status) {
        const bool userStopped = m_userStoppingStream;
        m_userStoppingStream = false;
        if (m_streamProc == proc)
            m_streamProc = nullptr;
        if (m_streamToolbar)
            m_streamToolbar->detach();
        // 若本机恰好正在被控，串流结束后恢复被控端快捷条
        if (m_host && m_host->activeSession() && m_streamToolbar) {
            QScreen *scr = (windowHandle() && windowHandle()->screen())
                ? windowHandle()->screen()
                : QGuiApplication::primaryScreen();
            m_streamToolbar->attachToHost(QSysInfo::machineHostName(), scr);
        }
        proc->deleteLater();
        if (userStopped || code == 0 || status == QProcess::CrashExit) {
            m_devicesPage->setStatus(QString());
            return;
        }
        const QStringList lines =
            QString::fromUtf8(*output).trimmed().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
        qWarning().noquote() << "串流退出" << code << last;
        m_devicesPage->setStatus(QStringLiteral("串流失败：%1")
                                     .arg(last.isEmpty() ? QStringLiteral("见日志") : last));
    });
    proc->start();
}

void MainWindow::onAllowToggled(bool on)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(on);
    syncHostUi(false, false);
    m_devicesPage->setStatus(QStringLiteral("macOS 端当前仅支持控制其他设备，暂不支持被控"));
    return;
#else
    if (m_toggling)
        return;
    m_hostAuto = true;

    if (m_host->busy()) {
        syncHostUi(m_host->running(), true);
        return;
    }

    syncHostUi(on, false);
    m_devicesPage->setStatus(on ? QStringLiteral("正在启动被控…") : QStringLiteral("正在停止被控…"));
    m_host->setEnabled(on);
#endif
}

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;

    QIcon icon;
#ifdef Q_OS_MACOS
    icon = Icons::trayTemplate();
#elif defined(Q_OS_WIN)
    icon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.ico"));
#else
    icon = QIcon::fromTheme(QStringLiteral("starlingdesk"));
#endif
    if (icon.isNull())
        icon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.png"));
    if (icon.isNull())
        icon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.ico"));
    if (icon.isNull())
        icon = qApp->windowIcon();
    if (icon.isNull())
        icon = style()->standardIcon(QStyle::SP_ComputerIcon);

    m_tray = new QSystemTrayIcon(icon, this);
    m_tray->setToolTip(QStringLiteral("Starlingdesk"));
    auto *menu = new QMenu(this);
    QAction *showAct = menu->addAction(QStringLiteral("显示主窗口"));
    connect(showAct, &QAction::triggered, this, [this] {
        showNormal();
        raise();
        activateWindow();
        ThemeManager::instance().applyToWindow(this);
    });
    QAction *chatAct = menu->addAction(QStringLiteral("聊天与文件互传"));
    connect(chatAct, &QAction::triggered, this, [this] {
        if (m_streamToolbar && m_streamToolbar->isAttached()) {
            m_streamToolbar->toggleChat();
            return;
        }
        if (!m_chatAvailable || !m_chatUserEnabled)
            return;
        showNormal();
        raise();
        activateWindow();
        ThemeManager::instance().applyToWindow(this);
        toggleChatPopup();
    });
    QAction *settingsAct = menu->addAction(QStringLiteral("设置"));
    connect(settingsAct, &QAction::triggered, this, [this] {
        showNormal();
        raise();
        activateWindow();
        switchPage(kSettingsIdx);
        ThemeManager::instance().applyToWindow(this);
    });
#ifdef Q_OS_MACOS
    m_trayAllow = menu->addAction(QStringLiteral("允许被控（macOS 暂不支持）"));
    m_trayAllow->setCheckable(true);
    m_trayAllow->setChecked(false);
    m_trayAllow->setEnabled(false);
#else
    m_trayAllow = menu->addAction(QStringLiteral("允许被控"));
    m_trayAllow->setCheckable(true);
    m_trayAllow->setChecked(m_sideHostSwitch->isChecked());
    connect(m_trayAllow, &QAction::triggered, this, &MainWindow::onAllowToggled);
#endif
    QAction *quitAct = menu->addAction(QStringLiteral("退出 Starlingdesk"));
    connect(quitAct, &QAction::triggered, this, [this] {
        m_quitting = true;
        m_tray->hide();
        qApp->quit();
    });
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            showNormal();
            raise();
            activateWindow();
            ThemeManager::instance().applyToWindow(this);
        }
    });
    m_tray->show();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    // 默认收进托盘，被控端保持在线；托盘“退出”或 Ctrl+Q 才是真正的退出
    const bool trayOnClose = QSettings().value(QStringLiteral("ui/trayOnClose"), true).toBool();
    if (!m_quitting && trayOnClose && m_tray && QSystemTrayIcon::isSystemTrayAvailable()) {
        setChatPopupVisible(false);
        hide();
        e->ignore();
        return;
    }

    m_quitting = true;
    if (m_tray)
        m_tray->hide();
    if (m_host)
        m_host->shutdown();
    if (m_net)
        m_net->shutdown();
    qApp->quit();
    e->accept();
}

bool MainWindow::event(QEvent *e)
{
    if (e->type() == QEvent::WindowActivate) {
        if (PlatformPermissions::needsSystemPermissionCheck()) {
            m_hostPage->refreshPermissions(m_lastNetOk);
#ifndef Q_OS_MACOS
            const auto st = PlatformPermissions::query();
            m_devicesPage->setMissingPermissions(!st.screenRecording || !st.accessibility);
#endif
        }
        if (!ServerConfig::isServerConfigured() || m_pages->currentIndex() == kAuthIdx)
            QTimer::singleShot(120, this, &MainWindow::checkClipboardShareToken);
    }
    return QWidget::event(e);
}

// ==================== 服务器配置 ====================

void MainWindow::showConnectServerPage()
{
    m_manualLogin = true;
    m_authPage->setBackVisible(ServerConfig::isServerConfigured());
    m_authPage->setServerState(false, QString());
    m_authPage->setServerAddress(ServerConfig::loadConfiguredServerUrl());
    m_authPage->setHint(QStringLiteral("输入新服务器地址，或拖入配置文件"), "muted");
    switchPage(kAuthIdx);
}

void MainWindow::handleConfigFile(const QString &path)
{
    QByteArray raw;
    bool encrypted = false;
    QString error;
    if (!ServerConfig::inspectConfigFile(path, &raw, &encrypted, &error)) {
        m_authPage->setHint(error, "error");
        return;
    }

    ParsedServerConfig cfg;
    if (encrypted) {
        bool ok = false;
        const QString pass = QInputDialog::getText(
            this, QStringLiteral("导入配置"), QStringLiteral("请输入配置文件的提取密码"),
            QLineEdit::Password, QString(), &ok);
        if (!ok)
            return;
        if (!ServerConfig::decryptConfig(raw, pass, &cfg, &error)) {
            m_authPage->setHint(error, "error");
            return;
        }
    } else if (!ServerConfig::parsePlainConfig(raw, &cfg, &error)) {
        m_authPage->setHint(error, "error");
        return;
    }

    // 先展示解析出的地址让用户确认，点“连接服务器”才真正落盘
    m_manualLogin = true;
    m_authPage->setBackVisible(ServerConfig::isServerConfigured());
    m_authPage->setServerState(false, QString());
    m_authPage->setServerAddress(cfg.server);
    m_authPage->setHint(QStringLiteral("已读取配置：%1，点“连接服务器”继续")
                            .arg(ServerConfig::serverDisplay(cfg.server)),
                        "muted");
    switchPage(kAuthIdx);
}

void MainWindow::handleOpenTarget(const QString &target)
{
    const QString trimmed = target.trimmed();
    if (trimmed.isEmpty())
        return;

    showNormal();
    raise();
    activateWindow();
    ThemeManager::instance().applyToWindow(this);

    if (!ServerConfig::extractShareToken(trimmed).isEmpty()) {
        handleShareToken(trimmed, true);
        return;
    }

    const QUrl url(trimmed);
    if (url.isLocalFile()) {
        handleConfigFile(url.toLocalFile());
        return;
    }

    const QFileInfo info(trimmed);
    if (info.isFile()) {
        handleConfigFile(info.absoluteFilePath());
        return;
    }

    handleServerText(trimmed);
}

void MainWindow::handleShareToken(const QString &text, bool autoConnect)
{
    QString token;
    bool encrypted = false;
    QString error;
    if (!ServerConfig::inspectShareToken(text, &token, &encrypted, &error)) {
        m_authPage->setHint(error, "error");
        return;
    }

    ParsedServerConfig cfg;
    if (encrypted) {
        bool ok = false;
        const QString pass = QInputDialog::getText(
            this, QStringLiteral("导入分享口令"), QStringLiteral("请输入分享口令的提取密码"),
            QLineEdit::Password, QString(), &ok);
        if (!ok)
            return;
        if (!ServerConfig::decodeShareToken(token, pass, &cfg, &error)) {
            m_authPage->setHint(error, "error");
            switchPage(kAuthIdx);
            return;
        }
    } else if (!ServerConfig::decodeShareToken(token, QString(), &cfg, &error)) {
        m_authPage->setHint(error, "error");
        switchPage(kAuthIdx);
        return;
    }

    m_manualLogin = true;
    m_authPage->setBackVisible(ServerConfig::isServerConfigured());
    m_authPage->setServerState(false, QString());
    m_authPage->setServerAddress(cfg.server);
    m_authPage->setHint(QStringLiteral("已解析分享口令：%1，正在连接…")
                            .arg(ServerConfig::serverDisplay(cfg.server)),
                        "muted");
    switchPage(kAuthIdx);
    if (autoConnect)
        connectServer(cfg.server);
}

void MainWindow::checkClipboardShareToken()
{
    const QClipboard *cb = QApplication::clipboard();
    if (!cb)
        return;
    const QString token = ServerConfig::extractShareToken(cb->text());
    if (token.isEmpty() || token == m_lastClipboardToken)
        return;

    bool encrypted = false;
    if (!ServerConfig::inspectShareToken(token, nullptr, &encrypted, nullptr))
        return;

    QString serverHint;
    if (!encrypted) {
        ParsedServerConfig cfg;
        if (ServerConfig::decodeShareToken(token, QString(), &cfg, nullptr)) {
            if (cfg.server == ServerConfig::loadConfiguredServerUrl()
                && ServerConfig::isServerConfigured()) {
                m_lastClipboardToken = token;
                return;
            }
            serverHint = ServerConfig::serverDisplay(cfg.server);
        }
    }

    m_lastClipboardToken = token;
    const QString msg = encrypted
        ? QStringLiteral("检测到剪贴板中的加密 Starlingdesk 分享口令，是否一键导入并连接服务器？")
        : QStringLiteral("检测到剪贴板中的 Starlingdesk 分享口令（%1），是否一键连接？")
              .arg(serverHint.isEmpty() ? QStringLiteral("服务器配置") : serverHint);
    if (QMessageBox::question(this, QStringLiteral("导入分享口令"), msg,
                              QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::Yes) == QMessageBox::Yes) {
        handleShareToken(token, true);
    }
}

void MainWindow::handleServerText(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return;
    if (!ServerConfig::extractShareToken(trimmed).isEmpty()) {
        handleShareToken(trimmed, false);
        return;
    }
    const QFileInfo info(trimmed);
    if (info.isFile()) {
        handleConfigFile(info.absoluteFilePath());
        return;
    }

    m_manualLogin = true;
    m_authPage->setBackVisible(ServerConfig::isServerConfigured());
    m_authPage->setServerState(false, QString());
    m_authPage->setServerAddress(trimmed);
    m_authPage->setHint(QStringLiteral("点“连接服务器”继续"), "muted");
    switchPage(kAuthIdx);
}

void MainWindow::connectServer(const QString &rawUrl)
{
    if (!ServerConfig::extractShareToken(rawUrl).isEmpty()) {
        handleShareToken(rawUrl, true);
        return;
    }
    QString error;
    const QString server = ServerConfig::normalizeServerUrl(rawUrl, &error);
    if (server.isEmpty()) {
        m_authPage->setHint(error, "error");
        return;
    }

    if (server == ServerConfig::loadConfiguredServerUrl() && ServerConfig::isServerConfigured()) {
        // 地址没变：直接回到注册/登录，不必重复探测
        m_manualLogin = false;
        m_authPage->setBackVisible(false);
        m_authPage->setServerState(true, ServerConfig::serverDisplay(server));
        m_authPage->setHint(QString());
        switchPage(kAuthIdx);
        refresh();
        return;
    }

    if (!m_health)
        m_health = new QNetworkAccessManager(this); // 沿用系统代理，和登录请求一致
    QNetworkRequest req(QUrl(server + QStringLiteral("/authd/v1/health")));
    req.setTransferTimeout(5000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);

    m_authPage->setBusy(true, QStringLiteral("连接中…"));
    QNetworkReply *reply = m_health->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, server] {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto err = reply->error();
        m_authPage->setBusy(false);
        if (code == 200) {
            applyServerConfig(server);
            return;
        }

        QString msg;
        if (code > 0) {
            msg = QStringLiteral("服务器返回 HTTP %1，请确认地址是否正确").arg(code);
        } else if (err == QNetworkReply::HostNotFoundError) {
            msg = QStringLiteral("域名解析失败，请检查地址是否拼错");
        } else if (err == QNetworkReply::SslHandshakeFailedError) {
            msg = QStringLiteral("证书校验失败，请确认服务器证书可信");
        } else if (err == QNetworkReply::OperationCanceledError
                   || err == QNetworkReply::TimeoutError) {
            msg = QStringLiteral("连接超时，服务器无响应");
        } else {
            msg = QStringLiteral("无法连接：%1").arg(reply->errorString());
        }
        m_authPage->setHint(msg, "error");
    });
}

bool MainWindow::hasAccountSession() const
{
    const QSettings settings;
    if (!settings.value(QStringLiteral("account/token")).toString().isEmpty())
        return true;
    if (!settings.value(QStringLiteral("account/pairkey")).toString().isEmpty())
        return true;
    return !settings.value(QStringLiteral("identity/devices")).toByteArray().isEmpty();
}

void MainWindow::clearAccountSession()
{
    // 信任名单依赖配对口令，必须在清掉 pairkey 之前落盘
    if (m_host)
        m_host->applyTrustedDevices({});
    if (m_identity)
        m_identity->setToken(QString());

    QSettings settings;
    for (const char *key : {"account/token", "account/token_user", "account/pairkey",
                            "account/pairkey_user", "identity/devices", "identity/devices_user"}) {
        settings.remove(QString::fromLatin1(key));
    }
    settings.sync();

    m_devices.clear();
    m_lastSignature.clear();
    m_devicesPage->clearDevices();
}

void MainWindow::applyServerConfig(const QString &server)
{
    const QString previous = ServerConfig::loadConfiguredServerUrl();
    const bool switching = !previous.isEmpty() && previous != server;
    if (switching) {
        if (hasAccountSession()) {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("切换服务器"),
                QStringLiteral("切换到 %1 将退出当前账号并清理本机信任名单，是否继续？")
                    .arg(ServerConfig::serverDisplay(server)),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes) {
                m_authPage->setHint(QStringLiteral("已取消切换"), "muted");
                return;
            }
        }
        clearAccountSession();
    }

    QPointer<MainWindow> self(this);
    auto finish = [self, server] {
        if (!self)
            return;
        ParsedServerConfig cfg;
        cfg.server = server;
        QString error;
        if (!ServerConfig::saveLocalServerConfig(cfg, &error)) {
            self->m_authPage->setHint(error, "error");
            return;
        }

        self->m_settingsPage->setServerUrl(server);
        self->m_manualLogin = false;
        self->m_authPage->setBackVisible(false);
        self->m_authPage->setServerState(true, ServerConfig::serverDisplay(server));
        self->m_authPage->setHint(QStringLiteral("已连接 %1，请登录或注册")
                                      .arg(ServerConfig::serverDisplay(server)),
                                  "muted");
        self->switchPage(kAuthIdx);
        self->refresh();
    };

    if (switching && m_net) {
        // 网络层可能还挂着旧服务器的节点身份：等 logout 真正跑完再落盘和刷新，
        // 否则 refresh 会在这一拍读到旧的 Running 状态，界面闪一下
        m_authPage->setHint(QStringLiteral("正在切换服务器…"), "muted");
        m_net->logout(finish);
        return;
    }
    finish();
}
