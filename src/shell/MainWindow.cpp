#include "MainWindow.h"

#include "Pairing.h"
#include "SunshineHost.h"
#include "Tailnet.h"

#include <QCheckBox>
#include <QCoreApplication>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace {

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
    setWindowTitle(QStringLiteral("RemoteDesk"));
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
    auto *title = makeLabel(QStringLiteral("RemoteDesk"), QStringLiteral("title"), 22);
    m_account = makeLabel(QStringLiteral("正在读取…"), QStringLiteral("dim"));
    m_local = makeLabel(QString(), QStringLiteral("dim"));
    head->addWidget(title);
    head->addWidget(m_account);
    head->addWidget(m_local);
    root->addLayout(head);

    auto *bar = new QHBoxLayout;
    bar->addWidget(makeLabel(QStringLiteral("设备"), QStringLiteral("dim")));
    bar->addStretch(1);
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

    // ---------- 页 0：登录（账号不存在时，这一步即完成注册） ----------
    auto *loginPage = new QWidget;
    auto *loginLay = new QVBoxLayout(loginPage);
    loginLay->setContentsMargins(18, 16, 18, 14);
    loginLay->setSpacing(12);
    loginLay->addStretch(2);

    auto *loginBox = new QVBoxLayout;
    loginBox->setSpacing(10);
    loginBox->addWidget(makeLabel(QStringLiteral("RemoteDesk"), QStringLiteral("title"), 26));
    loginBox->addWidget(makeLabel(QStringLiteral("登录后，同账号的设备自动互相可见"),
                                  QStringLiteral("dim")));

    m_userEdit = new QLineEdit;
    m_userEdit->setPlaceholderText(QStringLiteral("账号"));
    m_passEdit = new QLineEdit;
    m_passEdit->setPlaceholderText(QStringLiteral("密码"));
    m_passEdit->setEchoMode(QLineEdit::Password);

    m_loginBtn = new QPushButton(QStringLiteral("登录"));
    m_loginBtn->setObjectName(QStringLiteral("primary"));

    m_loginHint = makeLabel(QStringLiteral("首次输入的账号密码将直接创建账号"), QStringLiteral("dim"));
    m_loginHint->setWordWrap(true);

    loginBox->addWidget(m_userEdit);
    loginBox->addWidget(m_passEdit);
    loginBox->addWidget(m_loginBtn);
    loginBox->addWidget(m_loginHint);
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
        if (ok) {
            m_loginHint->clear();
            refresh();
        } else if (!error.isEmpty()) {
            m_loginHint->setStyleSheet(QStringLiteral("color: #F87171;"));
            m_loginHint->setText(error);
        }
    });
    connect(m_loginBtn, &QPushButton::clicked, this, &MainWindow::onLoginClicked);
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

    refresh();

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
    m_loginHint->setStyleSheet(QStringLiteral("color: %1;").arg(QStringLiteral("#8b93a1")));
    m_loginHint->setText(QStringLiteral("正在接入…"));
    m_net->login(user, pass);
}

void MainWindow::showDevicePage()
{
    // 页 0 是设备列表，页 1 是登录页
    if (m_pages->currentIndex() != 0)
        m_pages->setCurrentIndex(0);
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

    auto *link = new QPushButton(QStringLiteral("连接 2K60"));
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
    clearDevices();

    const TailnetState st = m_net->refresh();
    if (!st.ok) {
        m_account->setText(
            QStringLiteral("● %1")
                .arg(st.error.isEmpty() ? QStringLiteral("网络层未就绪") : st.error));
        m_account->setStyleSheet(QStringLiteral("color: #F87171;"));
        m_local->clear();
        return;
    }

    // 未注册过节点就停在登录页；已注册（Running/Starting）直接进设备列表
    const bool needsLogin = st.backend == QStringLiteral("NeedsLogin")
        || st.backend == QStringLiteral("Stopped");
    if (needsLogin) {
        m_loginHint->setStyleSheet(QStringLiteral("color: %1;").arg(QStringLiteral("#8b93a1")));
        if (m_loginBtn->isEnabled() && m_loginHint->text().isEmpty())
            m_loginHint->setText(QStringLiteral("首次输入的账号密码将直接创建账号"));
        return;
    }
    showDevicePage();

    const bool running = st.backend == QStringLiteral("Running");
    m_account->setText(running ? QStringLiteral("● 已接入 %1").arg(st.login)
                               : QStringLiteral("● 正在接入…"));
    m_account->setStyleSheet(running ? QStringLiteral("color: #34D399;")
                                     : QStringLiteral("color: #F59E0B;"));
    m_local->setText(QStringLiteral("本机 %1 · %2").arg(st.selfHost, st.selfIp));

    for (const Device &d : st.devices)
        addCard(d.host, d.os, d.ip, d.online, d.direct, d.endpoint);

    const bool hostOn = m_host->running();
    m_toggling = true;
    m_allow->setChecked(hostOn);
    m_toggling = false;

    // 接入成功后自动开启被控，装完打开就能被别人连
    if (running && !m_hostAuto && !hostOn) {
        m_hostAuto = true;
        m_allow->setChecked(true);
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
    setStatus(QStringLiteral("正在连接 %1 …").arg(ip));
    QProcess::startDetached(moonlight, {QStringLiteral("stream"), ip, QStringLiteral("Desktop"),
                                        QStringLiteral("--1440"), QStringLiteral("--fps"),
                                        QStringLiteral("60"), QStringLiteral("--bitrate"),
                                        QStringLiteral("20000"), QStringLiteral("--absolute-mouse"),
                                        QStringLiteral("--display-mode"), QStringLiteral("fullscreen")});
}

void MainWindow::pairWith(const QString &ip)
{
    m_pairing->start(ip);
}

void MainWindow::onAllowToggled(bool on)
{
    if (m_toggling)
        return;

    setStatus(on ? QStringLiteral("正在启动被控…") : QStringLiteral("正在停止被控…"));
    QCoreApplication::processEvents();

    m_host->setEnabled(on);

    const bool now = m_host->running();
    m_toggling = true;
    m_allow->setChecked(now);
    m_toggling = false;
    setStatus(now ? QStringLiteral("已开启被控") : QStringLiteral("已关闭被控"));
}
