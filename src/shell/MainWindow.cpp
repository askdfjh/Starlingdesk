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
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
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

    auto *root = new QVBoxLayout(this);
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

    m_net = new Tailnet(this);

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
