#include "MainWindow.h"

#include "DeviceIdentity.h"
#include "Icons.h"
#include "Pages.h"
#include "PlatformPermissions.h"
#include "SunshineHost.h"
#include "Tailnet.h"
#include "ThemeManager.h"
#include "ToggleSwitch.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QSharedPointer>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace {

constexpr int kDevicesIdx = 0;
constexpr int kHostIdx = 1;
constexpr int kSettingsIdx = 2;
constexpr int kAuthIdx = 3;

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

    auto *root = new QHBoxLayout(this);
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
        switchPage(kDevicesIdx);
        refresh();
    });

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
    // 托盘“退出”等非窗口关闭路径也要停掉被控端与随包网络层
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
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

    setupTray();
    setupShortcuts();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        updateNavIcons();
    });
    updateNavIcons();
    switchPage(kAuthIdx);

    QTimer::singleShot(0, this, &MainWindow::refresh);
    auto *timer = new QTimer(this);
    timer->setInterval(4000);
    connect(timer, &QTimer::timeout, this, &MainWindow::refresh);
    timer->start();
}

void MainWindow::switchPage(int index)
{
    m_pages->setCurrentIndex(index);
    m_sidebar->setVisible(index != kAuthIdx);
    setActiveProp(m_navDevices, index == kDevicesIdx);
    setActiveProp(m_navHost, index == kHostIdx);
    setActiveProp(m_navSettings, index == kSettingsIdx);
    updateNavIcons();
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
}

void MainWindow::refresh()
{
    m_net->requestRefresh();
}

void MainWindow::onTailnetRefreshed(const TailnetState &st)
{
    m_lastNetOk = st.ok;
    if (PlatformPermissions::needsSystemPermissionCheck()) {
        const auto ps = PlatformPermissions::query();
        const bool missing = !ps.screenRecording || !ps.accessibility;
        m_devicesPage->setMissingPermissions(missing);
        m_hostPage->refreshPermissions(st.ok);
        m_navHost->setDotVisible(missing);
    }

    if (!st.ok) {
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
        m_manualLogin = false;
        m_authPage->setBackVisible(false);
        m_devicesPage->clearDevices();
        m_devices.clear();
        m_lastSignature.clear();
        m_navDevices->setBadge(QString());
        switchPage(kAuthIdx);
        return;
    }

    if (!m_manualLogin && m_pages->currentIndex() == kAuthIdx)
        switchPage(kDevicesIdx);

    QStringList sig{st.backend, st.login, st.selfHost, st.selfIp};
    for (const Device &d : st.devices)
        sig << d.host << d.os << d.ip << d.endpoint
            << (d.online ? QStringLiteral("1") : QStringLiteral("0"))
            << (d.direct ? QStringLiteral("1") : QStringLiteral("0"));
    const QString signature = sig.join(QChar(0x1f));

    const bool running = st.backend == QStringLiteral("Running");
    m_devices = st.devices;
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

    const bool hostOn = m_host->running();
    if (!m_host->busy() && m_sideHostSwitch->isChecked() != hostOn)
        syncHostUi(hostOn, true);

    if (running && !m_hostAuto && !hostOn && !m_host->busy()) {
        syncHostUi(true, true);
        onAllowToggled(true);
    }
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

    const QString preset = m_devicesPage->currentPreset();
    QString resolution = QStringLiteral("--1440");
    QString bitrate = QStringLiteral("20000");
    if (preset == QStringLiteral("1080")) {
        resolution = QStringLiteral("--1080");
        bitrate = QStringLiteral("8000");
    } else if (preset == QStringLiteral("4k")) {
        resolution = QStringLiteral("--4K");
        bitrate = QStringLiteral("40000");
    }

    m_devicesPage->setStatus(QStringLiteral("正在连接 %1 …").arg(ip));
    auto *proc = new QProcess(this);
    proc->setProgram(moonlight);
    // 便携模式：cwd 下有 portable.dat 时配置写到 cwd，绝不碰用户系统里的官方 Moonlight
    proc->setWorkingDirectory(m_identity->moonlightDir());
    proc->setArguments({QStringLiteral("stream"), ip, QStringLiteral("Desktop"), resolution,
                        QStringLiteral("--fps"), QStringLiteral("60"),
                        QStringLiteral("--bitrate"), bitrate,
                        QStringLiteral("--absolute-mouse"),
                        QStringLiteral("--display-mode"),
                        m_devicesPage->isFullscreen() ? QStringLiteral("fullscreen")
                                                      : QStringLiteral("windowed")});
    proc->setProcessChannelMode(QProcess::MergedChannels);

    auto output = QSharedPointer<QByteArray>::create();
    connect(proc, &QProcess::readyRead, this, [proc, output] {
        output->append(proc->readAll());
        if (output->size() > 8192)
            output->remove(0, output->size() - 4096);
    });
    connect(proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            m_devicesPage->setStatus(QStringLiteral("串流组件启动失败"));
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, output](int code, QProcess::ExitStatus) {
        proc->deleteLater();
        if (code == 0) {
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
    QAction *settingsAct = menu->addAction(QStringLiteral("设置"));
    connect(settingsAct, &QAction::triggered, this, [this] {
        showNormal();
        raise();
        activateWindow();
        switchPage(kSettingsIdx);
        ThemeManager::instance().applyToWindow(this);
    });
    m_trayAllow = menu->addAction(QStringLiteral("允许被控"));
    m_trayAllow->setCheckable(true);
    m_trayAllow->setChecked(m_sideHostSwitch->isChecked());
    connect(m_trayAllow, &QAction::triggered, this, &MainWindow::onAllowToggled);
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
    if (e->type() == QEvent::WindowActivate && PlatformPermissions::needsSystemPermissionCheck()) {
        const auto st = PlatformPermissions::query();
        m_devicesPage->setMissingPermissions(!st.screenRecording || !st.accessibility);
        m_hostPage->refreshPermissions(m_lastNetOk);
    }
    return QWidget::event(e);
}
