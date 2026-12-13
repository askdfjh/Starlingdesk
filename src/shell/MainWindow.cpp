#include "MainWindow.h"

#include "Pairing.h"
#include "SunshineHost.h"
#include "Tailnet.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSharedPointer>
#include <QStackedWidget>
#include <QStringList>
#include <QStyle>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>

namespace {

// 页序：设备列表是第 0 页，登录页是第 1 页（与 addWidget 顺序一致）
constexpr int kDevicePage = 0;
constexpr int kLoginPage = 1;

QLabel *makeLabel(const QString &text, const QString &name = QString(), int px = 0)
{
    auto *label = new QLabel(text);
    if (!name.isEmpty())
        label->setObjectName(name);
    if (px > 0) {
        QFont f = label->font();
        f.setPixelSize(px);
        label->setFont(f);
    }
    return label;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QWidget(parent)
{
    setWindowTitle(QStringLiteral("Starlingdesk"));
    resize(560, 660);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_pages = new QStackedWidget;
    outer->addWidget(m_pages);

    // ---------- 页 1：设备列表 ----------
    auto *page = new QWidget;
    auto *root = new QVBoxLayout(page);
    root->setContentsMargins(18, 16, 18, 14);
    root->setSpacing(12);

    auto *head = new QVBoxLayout;
    head->setSpacing(3);
    auto *title = makeLabel(QStringLiteral("Starlingdesk"), QStringLiteral("title"), 22);
    m_account = makeLabel(QStringLiteral("正在读取…"), QStringLiteral("dim"));
    m_local = makeLabel(QString(), QStringLiteral("dim"));
    auto *headRow = new QHBoxLayout;
    headRow->addWidget(title);
    headRow->addStretch(1);
    auto *relogin = new QPushButton(QStringLiteral("重新登录"));
    connect(relogin, &QPushButton::clicked, this, [this] {
        // 已入网但本机没有配对口令（例如旧版升级）时，用这个入口刷新一次
        m_manualLogin = true;
        m_loginBack->setVisible(true);
        m_loginHint->setStyleSheet(QStringLiteral("color: #8b93a1;"));
        m_loginHint->setText(QStringLiteral("输入当前账号密码，刷新本机配对口令"));
        showLoginPage();
    });
    headRow->addWidget(relogin);
    head->addLayout(headRow);
    head->addWidget(m_account);
    head->addWidget(m_local);
    root->addLayout(head);

    auto *bar = new QHBoxLayout;
    bar->addWidget(makeLabel(QStringLiteral("设备"), QStringLiteral("dim")));
    bar->addStretch(1);

    m_preset = new QComboBox;
    m_preset->addItem(QStringLiteral("1080p60 · 8M"), QStringLiteral("1080"));
    m_preset->addItem(QStringLiteral("2K60 · 20M"), QStringLiteral("1440"));
    m_preset->addItem(QStringLiteral("4K60 · 40M"), QStringLiteral("4k"));
    m_fullscreen = new QCheckBox(QStringLiteral("全屏"));
    {
        QSettings ui;
        const QString preset = ui.value(QStringLiteral("stream/preset"), QStringLiteral("1440")).toString();
        const int idx = m_preset->findData(preset);
        m_preset->setCurrentIndex(idx < 0 ? 1 : idx);
        m_fullscreen->setChecked(ui.value(QStringLiteral("stream/fullscreen"), true).toBool());
    }
    connect(m_preset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        QSettings ui;
        ui.setValue(QStringLiteral("stream/preset"), m_preset->currentData().toString());
    });
    connect(m_fullscreen, &QCheckBox::toggled, this, [](bool on) {
        QSettings ui;
        ui.setValue(QStringLiteral("stream/fullscreen"), on);
    });
    bar->addWidget(m_preset);
    bar->addWidget(m_fullscreen);

    auto *refreshBtn = new QPushButton(QStringLiteral("刷新"));
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refresh);
    bar->addWidget(refreshBtn);
    root->addLayout(bar);

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *host = new QWidget;
    m_list = new QVBoxLayout(host);
    m_list->setContentsMargins(0, 0, 0, 0);
    m_list->setSpacing(8);
    m_list->addStretch(1);
    scroll->setWidget(host);
    root->addWidget(scroll, 1);

    auto *foot = new QHBoxLayout;
    m_allow = new QCheckBox(QStringLiteral("允许本机被控"));
    connect(m_allow, &QCheckBox::toggled, this, &MainWindow::onAllowToggled);
    m_status = makeLabel(QString(), QStringLiteral("dim"));
    foot->addWidget(m_allow);
    foot->addStretch(1);
    foot->addWidget(m_status);
    root->addLayout(foot);

    m_pages->addWidget(page);

    // ---------- 页 1：登录（账号不存在时，这一步即完成注册） ----------
    auto *loginPage = new QWidget;
    auto *loginLay = new QVBoxLayout(loginPage);
    loginLay->setContentsMargins(18, 16, 18, 14);
    loginLay->setSpacing(12);
    loginLay->addStretch(2);

    auto *loginBox = new QVBoxLayout;
    loginBox->setSpacing(10);
    loginBox->addWidget(makeLabel(QStringLiteral("Starlingdesk"), QStringLiteral("title"), 26));
    loginBox->addWidget(makeLabel(QStringLiteral("登录后，同账号的设备自动互相可见"),
                                  QStringLiteral("dim")));

    m_userEdit = new QLineEdit;
    m_userEdit->setPlaceholderText(QStringLiteral("账号"));
    m_passEdit = new QLineEdit;
    m_passEdit->setPlaceholderText(QStringLiteral("密码"));
    m_passEdit->setEchoMode(QLineEdit::Password);

    m_loginBtn = new QPushButton(QStringLiteral("登录"));
    m_loginBtn->setObjectName(QStringLiteral("primary"));

    m_registerBtn = new QPushButton(QStringLiteral("注册新账号"));

    m_loginHint = makeLabel(QStringLiteral("首次使用请点「注册新账号」"), QStringLiteral("dim"));
    m_loginHint->setWordWrap(true);

    m_loginBack = new QPushButton(QStringLiteral("返回设备列表"));
    m_loginBack->setVisible(false);
    connect(m_loginBack, &QPushButton::clicked, this, [this] {
        m_manualLogin = false;
        m_loginBack->setVisible(false);
        refresh();
    });

    loginBox->addWidget(m_userEdit);
    loginBox->addWidget(m_passEdit);
    loginBox->addWidget(m_loginBtn);
    loginBox->addWidget(m_registerBtn);
    loginBox->addWidget(m_loginHint);
    loginBox->addWidget(m_loginBack);
    loginLay->addLayout(loginBox);
    loginLay->addStretch(3);

    m_pages->addWidget(loginPage);
    m_pages->setCurrentWidget(loginPage);

    QSettings settings;
    m_userEdit->setText(settings.value(QStringLiteral("account/username")).toString());

    m_net = new Tailnet(this);
    connect(m_net, &Tailnet::loginFinished, this, [this](bool ok, const QString &error) {
        m_loginBtn->setEnabled(true);
        m_loginBtn->setText(QStringLiteral("登录"));
        m_registerBtn->setEnabled(true);
        m_registerBtn->setText(QStringLiteral("注册新账号"));
        if (ok) {
            m_loginHint->clear();
            m_manualLogin = false;
            m_loginBack->setVisible(false);
            refresh();
        } else if (!error.isEmpty()) {
            m_loginHint->setStyleSheet(QStringLiteral("color: #F87171;"));
            m_loginHint->setText(error);
        }
    });
    connect(m_net, &Tailnet::refreshed, this, &MainWindow::onTailnetRefreshed);
    connect(m_loginBtn, &QPushButton::clicked, this, &MainWindow::onLoginClicked);
    connect(m_registerBtn, &QPushButton::clicked, this, &MainWindow::onRegisterClicked);
    connect(m_passEdit, &QLineEdit::returnPressed, this, &MainWindow::onLoginClicked);

    m_pairing = new Pairing(this);
    connect(m_pairing, &Pairing::progress, this, &MainWindow::setStatus);
    connect(m_pairing, &Pairing::finished, this, [this](bool ok, const QString &detail) {
        setStatus(detail);
        if (!ok)
            qWarning().noquote() << "配对失败:" << detail;
    });

    m_host = new SunshineHost(this);
    connect(m_host, &SunshineHost::changed, this, &MainWindow::refresh);
    connect(m_host, &SunshineHost::toggleFinished, this,
            [this](bool on, bool ok, const QString &error) {
        m_allow->setEnabled(true);
        m_toggling = true;
        m_allow->setChecked(on && ok);
        m_toggling = false;
        if (m_trayAllow) {
            m_trayAllow->setEnabled(true);
            m_trayAllow->setChecked(on && ok);
        }
        if (!on) {
            setStatus(QStringLiteral("已关闭被控"));
        } else if (ok) {
            setStatus(QStringLiteral("已开启被控"));
        } else {
            setStatus(QStringLiteral("被控未能启动：%1")
                          .arg(error.isEmpty() ? QStringLiteral("见日志") : error));
        }
        refresh();
    });
    setupTray();

    // 首次探测放事件循环里跑：窗口先显示，起守护进程/被控不会把启动拖成白屏
    QTimer::singleShot(0, this, &MainWindow::refresh);

    auto *timer = new QTimer(this);
    timer->setInterval(4000);
    connect(timer, &QTimer::timeout, this, &MainWindow::refresh);
    timer->start();
}

void MainWindow::onLoginClicked()
{
    const QString user = m_userEdit->text().trimmed();
    const QString pass = m_passEdit->text();
    if (user.isEmpty() || pass.isEmpty()) {
        m_loginHint->setStyleSheet(QStringLiteral("color: #F87171;"));
        m_loginHint->setText(QStringLiteral("请输入账号和密码"));
        return;
    }
    m_loginBtn->setEnabled(false);
    m_loginBtn->setText(QStringLiteral("接入中…"));
    m_registerBtn->setEnabled(false);
    m_loginHint->setStyleSheet(QStringLiteral("color: %1;").arg(QStringLiteral("#8b93a1")));
    m_loginHint->setText(QStringLiteral("正在接入…"));
    m_net->login(user, pass);
}

void MainWindow::onRegisterClicked()
{
    const QString user = m_userEdit->text().trimmed();
    const QString pass = m_passEdit->text();
    if (user.isEmpty() || pass.isEmpty()) {
        m_loginHint->setStyleSheet(QStringLiteral("color: #F87171;"));
        m_loginHint->setText(QStringLiteral("请输入账号和密码"));
        return;
    }
    m_loginBtn->setEnabled(false);
    m_registerBtn->setEnabled(false);
    m_registerBtn->setText(QStringLiteral("注册中…"));
    m_loginHint->setStyleSheet(QStringLiteral("color: %1;").arg(QStringLiteral("#8b93a1")));
    m_loginHint->setText(QStringLiteral("正在创建账号…"));
    m_net->registerAndLogin(user, pass);
}

void MainWindow::showDevicePage()
{
    if (m_pages->currentIndex() != kDevicePage)
        m_pages->setCurrentIndex(kDevicePage);
}

void MainWindow::showLoginPage()
{
    // 节点身份失效/被移除时要能回到登录页，否则界面永远停在旧设备列表
    if (m_pages->currentIndex() != kLoginPage)
        m_pages->setCurrentIndex(kLoginPage);
}

void MainWindow::setStatus(const QString &text)
{
    if (m_status)
        m_status->setText(text);
}

void MainWindow::clearDevices()
{
    while (m_list->count() > 1) {
        QLayoutItem *item = m_list->takeAt(0);
        if (auto *w = item->widget())
            w->deleteLater();
        delete item;
    }
}

void MainWindow::addCard(const QString &hostName, const QString &os, const QString &ip,
                         bool online, bool direct, const QString &endpoint)
{
    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("card"));

    auto *lay = new QVBoxLayout(card);
    lay->setContentsMargins(16, 12, 12, 12);
    lay->setSpacing(6);

    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *name = makeLabel(hostName, QString(), 15);
    QFont f = name->font();
    f.setBold(true);
    name->setFont(f);
    top->addWidget(name);
    if (!os.isEmpty())
        top->addWidget(makeLabel(os.toUpper(), QStringLiteral("tag")));
    top->addStretch(1);

    auto *pair = new QPushButton(QStringLiteral("配对"));
    pair->setEnabled(online);
    connect(pair, &QPushButton::clicked, this, [this, ip] { pairWith(ip); });
    top->addWidget(pair);

    auto *link = new QPushButton(QStringLiteral("连接"));
    link->setObjectName(QStringLiteral("primary"));
    link->setEnabled(online);
    connect(link, &QPushButton::clicked, this, [this, ip] { connectTo(ip); });
    top->addWidget(link);

    lay->addLayout(top);

    QString text;
    const char *color = "#6B7280";
    if (!online) {
        text = QStringLiteral("%1    离线").arg(ip);
    } else if (direct) {
        text = QStringLiteral("%1    在线 · 直连 %2").arg(ip, endpoint);
        color = "#34D399";
    } else {
        text = QStringLiteral("%1    在线 · 中继 %2").arg(ip, endpoint);
        color = "#F59E0B";
    }
    auto *addr = makeLabel(text, QStringLiteral("dim"));
    addr->setStyleSheet(QStringLiteral("color: %1;").arg(QString::fromLatin1(color)));
    lay->addWidget(addr);

    m_list->insertWidget(m_list->count() - 1, card);
}

void MainWindow::refresh()
{
    m_net->requestRefresh();
}

void MainWindow::onTailnetRefreshed(const TailnetState &st)
{
    if (!st.ok) {
        clearDevices();
        m_lastSignature.clear();
        const QString err = st.error.isEmpty() ? QStringLiteral("网络层未就绪") : st.error;
        m_account->setText(QStringLiteral("● %1").arg(err));
        m_account->setStyleSheet(QStringLiteral("color: #F87171;"));
        m_local->clear();
        // 首次启动就失败时还停在登录页，错误要显示在这里，不能藏进隐藏的设备页
        if (m_pages->currentIndex() == kLoginPage && m_loginBtn->isEnabled()) {
            m_loginHint->setStyleSheet(QStringLiteral("color: #F87171;"));
            m_loginHint->setText(err);
        }
        return;
    }

    // 未注册过节点（或身份失效）就停在登录页；已注册（Running/Starting）直接进设备列表
    const bool needsLogin = st.backend == QStringLiteral("NeedsLogin")
        || st.backend == QStringLiteral("Stopped");
    if (needsLogin) {
        m_hostAuto = false;
        m_manualLogin = false;
        m_loginBack->setVisible(false);
        clearDevices();
        m_lastSignature.clear();
        showLoginPage();
        m_loginHint->setStyleSheet(QStringLiteral("color: %1;").arg(QStringLiteral("#8b93a1")));
        if (m_loginBtn->isEnabled() && m_loginHint->text().isEmpty())
            m_loginHint->setText(QStringLiteral("首次使用请点「注册新账号」"));
        return;
    }
    if (!m_manualLogin)
        showDevicePage();

    // 设备列表签名：内容没变就不重建卡片，4 秒轮询不再闪烁、丢焦点
    QStringList sig{st.backend, st.login, st.selfHost, st.selfIp};
    for (const Device &d : st.devices)
        sig << d.host << d.os << d.ip << d.endpoint
            << (d.online ? QStringLiteral("1") : QStringLiteral("0"))
            << (d.direct ? QStringLiteral("1") : QStringLiteral("0"));
    const QString signature = sig.join(QChar(0x1f));

    const bool running = st.backend == QStringLiteral("Running");
    if (signature != m_lastSignature) {
        m_lastSignature = signature;
        clearDevices();

        m_account->setText(running ? QStringLiteral("● 已接入 %1").arg(st.login)
                                   : QStringLiteral("● 正在接入…"));
        m_account->setStyleSheet(running ? QStringLiteral("color: #34D399;")
                                         : QStringLiteral("color: #F59E0B;"));
        m_local->setText(QStringLiteral("本机 %1 · %2").arg(st.selfHost, st.selfIp));

        for (const Device &d : st.devices)
            addCard(d.host, d.os, d.ip, d.online, d.direct, d.endpoint);
        if (st.devices.isEmpty()) {
            auto *empty = makeLabel(QStringLiteral("当前账号下暂无其他设备\n在另一台电脑登录同一账号后会自动出现"),
                                    QStringLiteral("dim"));
            empty->setAlignment(Qt::AlignCenter);
            empty->setWordWrap(true);
            m_list->insertWidget(m_list->count() - 1, empty);
        }
    }

    // 被控进程状态可能独立变化（崩溃/手动停），同步勾选框；切换过程中不要来回改
    const bool hostOn = m_host->running();
    if (!m_host->busy() && m_allow->isChecked() != hostOn) {
        m_toggling = true;
        m_allow->setChecked(hostOn);
        m_toggling = false;
        if (m_trayAllow)
            m_trayAllow->setChecked(hostOn);
    }

    // 接入成功后自动开启被控，装完打开就能被别人连
    if (running && !m_hostAuto && !hostOn && !m_host->busy()) {
        m_toggling = true;
        m_allow->setChecked(true);
        m_toggling = false;
        onAllowToggled(true);
    }
}

void MainWindow::connectTo(const QString &ip)
{
    const QString moonlight = findTool(QStringLiteral("moonlight"));
    if (moonlight.isEmpty()) {
        setStatus(QStringLiteral("缺少 moonlight 组件"));
        return;
    }

    QSettings ui;
    const QString preset = ui.value(QStringLiteral("stream/preset"), QStringLiteral("1440")).toString();
    QString resolution = QStringLiteral("--1440");
    QString bitrate = QStringLiteral("20000");
    if (preset == QStringLiteral("1080")) {
        resolution = QStringLiteral("--1080");
        bitrate = QStringLiteral("8000");
    } else if (preset == QStringLiteral("4k")) {
        resolution = QStringLiteral("--4K");
        bitrate = QStringLiteral("40000");
    }
    const bool fullscreen = ui.value(QStringLiteral("stream/fullscreen"), true).toBool();

    setStatus(QStringLiteral("正在连接 %1 …").arg(ip));
    auto *proc = new QProcess(this);
    proc->setProgram(moonlight);
    proc->setArguments({QStringLiteral("stream"), ip, QStringLiteral("Desktop"), resolution,
                        QStringLiteral("--fps"), QStringLiteral("60"),
                        QStringLiteral("--bitrate"), bitrate,
                        QStringLiteral("--absolute-mouse"),
                        QStringLiteral("--display-mode"),
                        fullscreen ? QStringLiteral("fullscreen") : QStringLiteral("windowed")});
    proc->setProcessChannelMode(QProcess::MergedChannels);

    auto output = QSharedPointer<QByteArray>::create();
    connect(proc, &QProcess::readyRead, this, [proc, output] {
        output->append(proc->readAll());
        if (output->size() > 8192)
            output->remove(0, output->size() - 4096);
    });
    connect(proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            setStatus(QStringLiteral("串流组件启动失败"));
    });
    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, proc, output, ip](int code, QProcess::ExitStatus) {
        proc->deleteLater();
        if (code != 0) {
            const QStringList lines =
                QString::fromUtf8(*output).trimmed().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            const QString last = lines.isEmpty() ? QString() : lines.last().trimmed();
            qWarning().noquote() << "串流退出" << code << last;
            setStatus(QStringLiteral("串流失败：%1")
                          .arg(last.isEmpty() ? QStringLiteral("见日志") : last));
        } else {
            setStatus(QStringLiteral("已断开 %1").arg(ip));
        }
    });
    proc->start();
}

void MainWindow::pairWith(const QString &ip)
{
    m_pairing->start(ip);
}

void MainWindow::onAllowToggled(bool on)
{
    if (m_toggling)
        return;
    // 用户（或自动流程）已经做过选择，别在定时刷新里反复自动纠回去/重试
    m_hostAuto = true;
    if (m_trayAllow)
        m_trayAllow->setChecked(on);

    if (m_host->busy()) {
        m_toggling = true;
        m_allow->setChecked(m_host->running());
        m_toggling = false;
        if (m_trayAllow)
            m_trayAllow->setChecked(m_allow->isChecked());
        return;
    }

    m_allow->setEnabled(false);
    if (m_trayAllow)
        m_trayAllow->setEnabled(false);
    setStatus(on ? QStringLiteral("正在启动被控…") : QStringLiteral("正在停止被控…"));
    m_host->setEnabled(on);
}

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return;

    QIcon icon;
#ifdef Q_OS_WIN
    icon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.ico"));
#else
    icon = QIcon::fromTheme(QStringLiteral("starlingdesk"));
#endif
    if (icon.isNull())
        icon = QIcon(QCoreApplication::applicationDirPath() + QStringLiteral("/starlingdesk.ico"));
    if (icon.isNull())
        icon = style()->standardIcon(QStyle::SP_ComputerIcon);

    m_tray = new QSystemTrayIcon(icon, this);
    m_tray->setToolTip(QStringLiteral("Starlingdesk"));
    auto *menu = new QMenu(this);
    QAction *show = menu->addAction(QStringLiteral("显示主窗口"));
    connect(show, &QAction::triggered, this, [this] {
        showNormal();
        raise();
        activateWindow();
    });
    m_trayAllow = menu->addAction(QStringLiteral("允许本机被控"));
    m_trayAllow->setCheckable(true);
    m_trayAllow->setChecked(m_allow->isChecked());
    connect(m_trayAllow, &QAction::triggered, this, [this](bool on) {
        if (m_allow->isChecked() != on)
            m_allow->setChecked(on); // 统一走 onAllowToggled
    });
    QAction *quit = menu->addAction(QStringLiteral("退出 Starlingdesk"));
    connect(quit, &QAction::triggered, this, [this] {
        m_quitting = true;
        qApp->quit();
    });
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
            showNormal();
            raise();
            activateWindow();
        }
    });
    m_tray->show();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    // 关窗口只是收进托盘；被控端要继续跑，随时还能被远程连
    if (!m_quitting && m_tray && m_tray->isVisible()) {
        hide();
        e->ignore();
        return;
    }
    QWidget::closeEvent(e);
}
