#include "Pages.h"

#include "Icons.h"
#include "PlatformPermissions.h"
#include "ServerConfig.h"
#include "qrcodegen.hpp"
#include "ThemeManager.h"
#include "ToggleSwitch.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QTimer>
#include <QEventLoop>
#include <QJsonObject>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QNetworkAccessManager>
#include <QImage>
#include <QDialog>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>
#include <QFileDialog>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMenu>
#include <QHash>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {

void setProp(QWidget *w, const char *name, bool val)
{
    w->setProperty(name, val);
    if (QStyle *st = w->style()) {
        st->unpolish(w);
        st->polish(w);
    }
}

QFont monoFont(int px = 12)
{
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPixelSize(px);
    return f;
}

QString platformEncoderLabel()
{
#ifdef Q_OS_MACOS
    return QStringLiteral("VideoToolbox");
#elif defined(Q_OS_WIN)
    return QStringLiteral("DXVA2 / NVENC");
#else
    return QStringLiteral("VAAPI");
#endif
}

} // namespace

// ==================== DevicesPage ====================

DevicesPage::DevicesPage(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 14);
    root->setSpacing(12);

    // 顶部工具条
    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    auto *heading = new QLabel(QStringLiteral("设备"));
    heading->setObjectName(QStringLiteral("title"));
    top->addWidget(heading);
    top->addStretch(1);

    m_preset = new QComboBox;
    m_preset->addItem(QStringLiteral("1080p 60 · 8M"), QStringLiteral("1080"));
    m_preset->addItem(QStringLiteral("2K 60 · 20M"), QStringLiteral("1440"));
    m_preset->addItem(QStringLiteral("4K 60 · 40M"), QStringLiteral("4k"));
    m_preset->addItem(QStringLiteral("自动匹配"), QStringLiteral("auto"));
#ifdef Q_OS_MACOS
    m_preset->setToolTip(QStringLiteral(
        "「自动匹配」会按当前屏幕分辨率、刷新率与网络延迟自动选择规格（低延迟直连支持 2K 165Hz 等高刷）\n"
        "多屏串流中可按 Ctrl+Option+Shift+F1 / F2 随时切换被控端显示器"));
#else
    m_preset->setToolTip(QStringLiteral(
        "「自动匹配」会按当前屏幕分辨率、刷新率与网络延迟自动选择规格（低延迟直连支持 2K 165Hz 等高刷）\n"
        "多屏串流中可按 Ctrl+Alt+Shift+F1 / F2 随时切换被控端显示器"));
#endif

    auto *segWrap = new QFrame;
    segWrap->setObjectName(QStringLiteral("segWrap"));
    auto *segLay = new QHBoxLayout(segWrap);
    segLay->setContentsMargins(2, 2, 2, 2);
    segLay->setSpacing(2);
    m_winBtn = new QPushButton(QStringLiteral("窗口"));
    m_fullBtn = new QPushButton(QStringLiteral("全屏"));
    m_winBtn->setObjectName(QStringLiteral("segBtn"));
    m_fullBtn->setObjectName(QStringLiteral("segBtn"));
    m_winBtn->setFocusPolicy(Qt::NoFocus);
    m_fullBtn->setFocusPolicy(Qt::NoFocus);
    segLay->addWidget(m_winBtn);
    segLay->addWidget(m_fullBtn);

    m_refreshBtn = new QPushButton;
    m_refreshBtn->setToolTip(QStringLiteral("刷新 (⌘R / Ctrl+R)"));
    m_refreshBtn->setFixedSize(30, 30);
    m_refreshBtn->setIconSize(QSize(15, 15));
    connect(m_refreshBtn, &QPushButton::clicked, this, &DevicesPage::refreshRequested);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &DevicesPage::updateIcons);
    updateIcons();

    top->addWidget(m_preset);
    top->addWidget(segWrap);
    top->addWidget(m_refreshBtn);
    root->addLayout(top);

    // macOS 权限提示条（仅在缺屏幕录制/辅助功能权限时显示）
    m_permStrip = new QFrame;
    m_permStrip->setObjectName(QStringLiteral("permStrip"));
    auto *pLay = new QHBoxLayout(m_permStrip);
    pLay->setContentsMargins(12, 8, 12, 8);
    auto *pTxt = new QLabel(QStringLiteral("macOS 缺少被控权限"));
    ThemeManager::setTone(pTxt, "relay");
    auto *pBtn = new QPushButton(QStringLiteral("去授权 →"));
    pBtn->setObjectName(QStringLiteral("permLink"));
    pBtn->setCursor(Qt::PointingHandCursor);
    connect(pBtn, &QPushButton::clicked, this, &DevicesPage::openPermissionsRequested);
    pLay->addWidget(pTxt);
    pLay->addStretch(1);
    pLay->addWidget(pBtn);
    m_permStrip->setVisible(false);
    root->addWidget(m_permStrip);

    // 读取画质与窗口偏好（默认 1080p 60Hz）
    {
        QSettings ui;
        const QString preset = ui.value(QStringLiteral("stream/preset"), QStringLiteral("1080")).toString();
        const int idx = m_preset->findData(preset);
        m_preset->setCurrentIndex(idx < 0 ? 0 : idx);
        m_fullscreen = ui.value(QStringLiteral("stream/fullscreen"), true).toBool();
        setDisplayMode(m_fullscreen);
    }
    connect(m_preset, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        QSettings ui;
        ui.setValue(QStringLiteral("stream/preset"), m_preset->currentData().toString());
    });
    connect(m_winBtn, &QPushButton::clicked, this, [this] { setDisplayMode(false); });
    connect(m_fullBtn, &QPushButton::clicked, this, [this] { setDisplayMode(true); });

    // 设备列表滚动区
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *container = new QWidget;
    m_list = new QVBoxLayout(container);
    m_list->setContentsMargins(0, 0, 0, 0);
    m_list->setSpacing(8);
    m_list->addStretch(1);
    scroll->setWidget(container);
    root->addWidget(scroll, 1);

    // 底部极简状态条（仅在配对/连接进行时显示）
    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("dim"));
    m_status->setVisible(false);
    root->addWidget(m_status);
}

void DevicesPage::setDisplayMode(bool fullscreen)
{
    m_fullscreen = fullscreen;
    setProp(m_winBtn, "active", !fullscreen);
    setProp(m_fullBtn, "active", fullscreen);
    QSettings ui;
    ui.setValue(QStringLiteral("stream/fullscreen"), fullscreen);
}

void DevicesPage::updateIcons()
{
    const bool dark = ThemeManager::instance().isDark();
    const QColor c = dark ? QColor(QStringLiteral("#e6e8eb"))
                          : QColor(QStringLiteral("#14161a"));
    m_refreshBtn->setIcon(Icons::refresh(c));
}

QString DevicesPage::currentPreset() const
{
    return m_preset->currentData().toString();
}

bool DevicesPage::isFullscreen() const
{
    return m_fullscreen;
}

void DevicesPage::setStatus(const QString &text)
{
    m_status->setText(text);
    m_status->setVisible(!text.isEmpty());
}

void DevicesPage::setMissingPermissions(bool missing)
{
    m_permStrip->setVisible(missing);
}

void DevicesPage::clearDevices()
{
    while (m_list->count() > 1) {
        QLayoutItem *item = m_list->takeAt(0);
        if (auto *w = item->widget())
            w->deleteLater();
        delete item;
    }
}

void DevicesPage::setDevices(const QList<Device> &devices)
{
    // 原位复用按 IP 匹配的现有卡片：每轮刷新只改文字/按钮状态，不重建 widget，消除闪烁
    QHash<QString, QFrame *> pool;
    for (int i = m_list->count() - 1; i >= 0; --i) {
        QLayoutItem *item = m_list->itemAt(i);
        if (!item || !item->widget())
            continue; // 末尾 stretch
        QWidget *w = item->widget();
        const QString ip = w->objectName() == QLatin1String("card")
            ? w->property("peerIp").toString() : QString();
        m_list->takeAt(i);
        delete item;
        if (!ip.isEmpty() && !pool.contains(ip))
            pool.insert(ip, qobject_cast<QFrame *>(w));
        else
            w->deleteLater();
    }

    for (int i = 0; i < devices.size(); ++i) {
        QFrame *card = pool.take(devices[i].ip);
        if (!card)
            card = createCard(devices[i]);
        const Device &d = devices[i];
        card->setProperty("cardOnline", d.online);
        card->setCursor(d.online ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (auto *stLbl = card->findChild<QLabel *>(QStringLiteral("cardStatus"))) {
            // 统一副标题模板：状态 · IP，所有在线/离线卡片结构一致
            QString stText;
            const char *tone = "offline";
            if (!d.online) {
                stText = QStringLiteral("离线 · %1").arg(d.ip);
            } else if (d.direct) {
                if (d.latency >= 0)
                    stText = QStringLiteral("● 直连 · %1ms · %2").arg(d.latency).arg(d.ip);
                else
                    stText = QStringLiteral("● 直连 · %1").arg(d.ip);
                tone = "online";
            } else {
                stText = QStringLiteral("● 中继 · %1").arg(d.ip);
                tone = "relay";
            }
            if (stLbl->text() != stText)
                stLbl->setText(stText);
            ThemeManager::setTone(stLbl, tone);
        }
        if (auto *connBtn = card->findChild<QPushButton *>(QStringLiteral("primary"))) {
            if (connBtn->isEnabled() != d.online)
                connBtn->setEnabled(d.online);
        }
        m_list->insertWidget(i, card);
    }
    for (QFrame *leftover : pool)
        leftover->deleteLater();

    if (devices.isEmpty()) {
        auto *empty = new QLabel(QStringLiteral("暂无其他设备"));
        empty->setObjectName(QStringLiteral("dim"));
        empty->setAlignment(Qt::AlignCenter);
        m_list->insertWidget(0, empty, 0, Qt::AlignHCenter);
    }
}

QFrame *DevicesPage::createCard(const Device &d)
{
    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("card"));
    card->setProperty("peerIp", d.ip);
    card->setProperty("cardHost", d.host);
    card->setProperty("cardOs", d.os);
    card->setProperty("cardEndpoint", d.endpoint);
    card->setCursor(d.online ? Qt::PointingHandCursor : Qt::ArrowCursor);

    auto *row = new QHBoxLayout(card);
    row->setContentsMargins(14, 12, 12, 12);
    row->setSpacing(12);

    // 左侧电脑/显示器图标圆角块
    auto *iconWrap = new QLabel(card);
    iconWrap->setObjectName(QStringLiteral("cardAvatar"));
    iconWrap->setFixedSize(40, 40);
    iconWrap->setAlignment(Qt::AlignCenter);
    const bool dark = ThemeManager::instance().isDark();
    iconWrap->setPixmap(Icons::render(22, dark ? QColor(QStringLiteral("#7db0ff"))
                                             : QColor(QStringLiteral("#2563eb")),
                                     [](QPainter &p, qreal) {
        p.setPen(Qt::NoPen);
        QPainterPath scr;
        scr.addRoundedRect(QRectF(3.5, 5.0, 17, 11.5), 2.2, 2.2);
        p.drawPath(scr);
        p.drawRect(QRectF(10.2, 16.5, 3.6, 2.2));
        p.drawRoundedRect(QRectF(7.0, 18.2, 10.0, 1.8), 0.9, 0.9);
    }).pixmap(22, 22));
    iconWrap->installEventFilter(this);
    row->addWidget(iconWrap, 0, Qt::AlignVCenter);

    auto *info = new QVBoxLayout;
    info->setSpacing(5);

    auto *topLine = new QHBoxLayout;
    topLine->setSpacing(8);
    auto *name = new QLabel(d.host, card);
    name->setObjectName(QStringLiteral("cardHostName"));
    QFont nf = name->font();
    nf.setBold(true);
    nf.setPixelSize(14);
    name->setFont(nf);
    name->installEventFilter(this);
    topLine->addWidget(name);

    if (!d.os.isEmpty()) {
        auto *osBadge = new QLabel(d.os.toUpper(), card);
        osBadge->setObjectName(QStringLiteral("osBadge"));
        osBadge->setFont(monoFont(10));
        osBadge->installEventFilter(this);
        topLine->addWidget(osBadge);
    }
    topLine->addStretch(1);
    info->addLayout(topLine);

    auto *stLbl = new QLabel(card);
    stLbl->setObjectName(QStringLiteral("cardStatus"));
    stLbl->setFont(monoFont(11));
    stLbl->installEventFilter(this);
    info->addWidget(stLbl);

    row->addLayout(info, 1);

    auto *connBtn = new QPushButton(QStringLiteral("连接"), card);
    connBtn->setObjectName(QStringLiteral("primary"));
connBtn->setEnabled(d.online);
    connBtn->setFixedHeight(32);
    connect(connBtn, &QPushButton::clicked, this, [this, ip = d.ip] { emit connectRequested(ip); });
    row->addWidget(connBtn, 0, Qt::AlignVCenter);

    // 去裸 ×：改为低调的 ⋯ 菜单入口，长按/右键也可呼出同一菜单
    auto *moreBtn = new QPushButton(QStringLiteral("⋯"), card);
    moreBtn->setObjectName(QStringLiteral("cardMoreBtn"));
    moreBtn->setFixedSize(28, 32);
    moreBtn->setCursor(Qt::PointingHandCursor);
    moreBtn->setToolTip(QStringLiteral("更多操作"));
    connect(moreBtn, &QPushButton::clicked, this, [this, card, moreBtn] {
        showCardMenu(card, moreBtn->mapToGlobal(QPoint(0, moreBtn->height())));
    });
    row->addWidget(moreBtn, 0, Qt::AlignVCenter);

    card->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(card, &QWidget::customContextMenuRequested, card,
            [this, card](const QPoint &pos) { showCardMenu(card, card->mapToGlobal(pos)); });

    // 整卡可点连接（避开按钮子控件）
    card->installEventFilter(this);
    card->setProperty("cardOnline", d.online);
    return card;
}

void DevicesPage::showCardMenu(QFrame *card, const QPoint &globalPos)
{
    if (!card)
        return;
    const QString ip = card->property("peerIp").toString();
    const QString host = card->property("cardHost").toString();
    const QString os = card->property("cardOs").toString();
    const QString endpoint = card->property("cardEndpoint").toString();
    const bool online = card->property("cardOnline").toBool();

    QMenu menu(card);
    QAction *actConnect = menu.addAction(QStringLiteral("连接到此设备"));
    actConnect->setEnabled(online);
    menu.addSeparator();
    QAction *actDetail = menu.addAction(QStringLiteral("查看详情"));

    QAction *chosen = menu.exec(globalPos);
    if (!chosen)
        return;
    if (chosen == actConnect && online) {
        emit connectRequested(ip);
    } else if (chosen == actDetail) {
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("设备详情"));
        box.setIcon(QMessageBox::Information);
        box.setText(host.isEmpty() ? ip : host);
        QStringList lines;
        if (!os.isEmpty()) lines << QStringLiteral("系统：%1").arg(os);
        lines << QStringLiteral("地址：%1").arg(ip);
        lines << QStringLiteral("状态：%1").arg(online ? (endpoint.isEmpty() ? QStringLiteral("在线")
                                                                            : QStringLiteral("可连接")) : QStringLiteral("离线"));
        box.setInformativeText(lines.join(QLatin1Char('\n')));
        box.exec();
    }
}

bool DevicesPage::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton) {
            QWidget *w = qobject_cast<QWidget *>(watched);
            QFrame *card = nullptr;
            for (QWidget *p = w; p; p = p->parentWidget()) {
                if (p->objectName() == QLatin1String("card")) {
                    card = qobject_cast<QFrame *>(p);
                    break;
                }
            }
            if (card && card->property("cardOnline").toBool()) {
                emit connectRequested(card->property("peerIp").toString());
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

// ==================== HostPage ====================

HostPage::HostPage(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 14);
    root->setSpacing(14);

    auto *top = new QHBoxLayout;
    auto *heading = new QLabel(QStringLiteral("本机被控"));
    heading->setObjectName(QStringLiteral("title"));
    m_switch = new ToggleSwitch;
    connect(m_switch, &QAbstractButton::toggled, this, [this](bool on) {
        if (!m_syncing)
            emit allowToggled(on);
    });
    top->addWidget(heading);
    top->addStretch(1);
    top->addWidget(m_switch);
    root->addLayout(top);

    // 3 格紧凑状态卡片
    auto *stats = new QHBoxLayout;
    stats->setSpacing(10);

    auto makeStat = [](const QString &k, QLabel *&valOut, bool mono) {
        auto *card = new QFrame;
        card->setObjectName(QStringLiteral("card"));
        auto *lay = new QVBoxLayout(card);
        lay->setContentsMargins(14, 12, 14, 12);
        lay->setSpacing(4);
        auto *kl = new QLabel(k);
        kl->setObjectName(QStringLiteral("tag"));
        valOut = new QLabel(QStringLiteral("—"));
        if (mono)
            valOut->setFont(monoFont(12));
        QFont vf = valOut->font();
        vf.setBold(true);
        valOut->setFont(vf);
        lay->addWidget(kl);
        lay->addWidget(valOut);
        return card;
    };

    QLabel *encLbl = nullptr;
    stats->addWidget(makeStat(QStringLiteral("服务"), m_serviceState, false), 1);
    stats->addWidget(makeStat(QStringLiteral("本机 IP"), m_selfIp, true), 1);
    stats->addWidget(makeStat(QStringLiteral("编码器"), encLbl, true), 1);
    encLbl->setText(platformEncoderLabel());
    root->addLayout(stats);

#ifdef Q_OS_MACOS
    m_switch->setChecked(false);
    m_switch->setEnabled(false);
    m_switch->setToolTip(QStringLiteral("macOS 端当前仅支持控制其他设备，暂不支持被控"));
    m_serviceState->setText(QStringLiteral("仅控制端"));
    ThemeManager::setTone(m_serviceState, "muted");

    auto *macNotice = new QFrame;
    macNotice->setObjectName(QStringLiteral("card"));
    auto *mnLay = new QVBoxLayout(macNotice);
    mnLay->setContentsMargins(14, 12, 14, 12);
    mnLay->setSpacing(4);
    auto *mnTitle = new QLabel(QStringLiteral("macOS 端当前为控制端模式"));
    mnTitle->setObjectName(QStringLiteral("tag"));
    auto *mnDesc = new QLabel(QStringLiteral(
        "你可以直接远程控制同账号下的 Windows / Linux 设备，并使用聊天与大文件互传、远控顶栏快捷条；"
        "macOS 本机被控功能暂未开放。"));
    mnDesc->setObjectName(QStringLiteral("dim"));
    mnDesc->setWordWrap(true);
    mnLay->addWidget(mnTitle);
    mnLay->addWidget(mnDesc);
    root->addWidget(macNotice);
#endif

    // 显示与双屏设置卡片（驱动 Sunshine dd_* 双端同步与 output_name）
    auto *dispCard = new QFrame;
    dispCard->setObjectName(QStringLiteral("card"));
    auto *dcLay = new QVBoxLayout(dispCard);
    dcLay->setContentsMargins(14, 12, 14, 12);
    dcLay->setSpacing(10);

    auto *dcTitle = new QLabel(QStringLiteral("显示与多屏"));
    dcTitle->setObjectName(QStringLiteral("tag"));
    dcLay->addWidget(dcTitle);

    auto *syncRow = new QHBoxLayout;
    syncRow->setSpacing(8);
    auto *syncTxt = new QVBoxLayout;
    syncTxt->setSpacing(2);
    syncTxt->addWidget(new QLabel(QStringLiteral("双端自动同步分辨率与帧率")));
    auto *syncSub = new QLabel(QStringLiteral("连接时自动切换本机分辨率和刷新率（支持 2K 165Hz 等原生模式），断开自动恢复"));
    syncSub->setObjectName(QStringLiteral("dim"));
    syncSub->setWordWrap(true);
    syncTxt->addWidget(syncSub);
    syncRow->addLayout(syncTxt, 1);
    m_autoMatchDisplay = new ToggleSwitch;
    m_autoMatchDisplay->setChecked(QSettings().value(QStringLiteral("host/autoMatchDisplay"), true).toBool());
    connect(m_autoMatchDisplay, &QAbstractButton::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("host/autoMatchDisplay"), on);
        emit hostDisplayConfigChanged();
    });
    syncRow->addWidget(m_autoMatchDisplay);
    dcLay->addLayout(syncRow);

    auto *monRow = new QHBoxLayout;
    monRow->setSpacing(8);
    monRow->addWidget(new QLabel(QStringLiteral("默认采集显示器")));
    monRow->addStretch(1);
    m_displayCombo = new QComboBox;
    m_displayCombo->setMinimumWidth(220);
    connect(m_displayCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_syncingDisplays)
            return;
        QSettings().setValue(QStringLiteral("host/outputName"), m_displayCombo->currentData().toString());
        emit hostDisplayConfigChanged();
    });
    monRow->addWidget(m_displayCombo);
    dcLay->addLayout(monRow);

    auto *monHint = new QLabel(QStringLiteral("提示：双屏串流中可按 Ctrl + Alt + Shift + F1 / F2 随时切换画面"));
    monHint->setObjectName(QStringLiteral("dim"));
    dcLay->addWidget(monHint);

#ifdef Q_OS_MACOS
    dispCard->setVisible(false);
#endif
    root->addWidget(dispCard);
    refreshDisplays();
    connect(qApp, &QGuiApplication::screenAdded, this, [this](QScreen *) { refreshDisplays(); });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) { refreshDisplays(); });

    // macOS 权限卡片（Linux/Windows 不显示）
    m_permCard = new QFrame;
    m_permCard->setObjectName(QStringLiteral("card"));
    auto *pcLay = new QVBoxLayout(m_permCard);
    pcLay->setContentsMargins(14, 10, 14, 10);
    pcLay->setSpacing(6);
    auto *pcTitle = new QLabel(QStringLiteral("macOS 权限"));
    pcTitle->setObjectName(QStringLiteral("tag"));
    pcLay->addWidget(pcTitle);

    auto addPerm = [&](const QString &name, QLabel *&state, QPushButton *&btn,
                       void (*open)()) {
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        row->addWidget(new QLabel(name));
        row->addStretch(1);
        state = new QLabel(QStringLiteral("—"));
        state->setObjectName(QStringLiteral("dim"));
        row->addWidget(state);
        btn = new QPushButton(QStringLiteral("授权"));
        btn->setObjectName(QStringLiteral("primary"));
        connect(btn, &QPushButton::clicked, this, open);
        row->addWidget(btn);
        pcLay->addLayout(row);
    };
    addPerm(QStringLiteral("屏幕录制"), m_screenState, m_screenBtn,
            &PlatformPermissions::requestScreenRecording);
    addPerm(QStringLiteral("辅助功能"), m_accessState, m_accessBtn,
            &PlatformPermissions::openAccessibilitySettings);
    addPerm(QStringLiteral("网络扩展 (VPN)"), m_netState, m_netBtn,
            &PlatformPermissions::openNetworkSettings);
    m_permCard->setVisible(false);
    root->addWidget(m_permCard);

    root->addStretch(1);
}

void HostPage::setHostRunning(bool on)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(on);
    m_syncing = true;
    m_switch->setChecked(false);
    m_syncing = false;
    m_serviceState->setText(QStringLiteral("仅控制端"));
    ThemeManager::setTone(m_serviceState, "muted");
#else
    m_syncing = true;
    m_switch->setChecked(on);
    m_syncing = false;
    m_serviceState->setText(on ? QStringLiteral("运行中") : QStringLiteral("已暂停"));
    ThemeManager::setTone(m_serviceState, on ? "online" : "muted");
#endif
}

void HostPage::setSwitchEnabled(bool enabled)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(enabled);
    m_switch->setEnabled(false);
#else
    m_switch->setEnabled(enabled);
#endif
}

void HostPage::setSelfIp(const QString &ip)
{
    m_selfIp->setText(ip.isEmpty() ? QStringLiteral("—") : ip);
}

void HostPage::refreshDisplays()
{
    if (!m_displayCombo)
        return;
    m_syncingDisplays = true;
    const QString saved = QSettings().value(QStringLiteral("host/outputName")).toString();
    m_displayCombo->clear();
    m_displayCombo->addItem(QStringLiteral("跟随主屏（自动）"), QString());

    const QList<QScreen *> screens = QGuiApplication::screens();
    const QScreen *primary = QGuiApplication::primaryScreen();
    int index = 1;
    for (QScreen *s : screens) {
        const int w = qRound(s->size().width() * s->devicePixelRatio());
        const int h = qRound(s->size().height() * s->devicePixelRatio());
        const int hz = qRound(s->refreshRate());
        QString label = QStringLiteral("显示器 %1 · %2×%3").arg(index).arg(w).arg(h);
        if (hz > 0)
            label += QStringLiteral(" @ %1Hz").arg(hz);
        if (s == primary)
            label += QStringLiteral("（主屏）");
        m_displayCombo->addItem(label, s->name());
        ++index;
    }

    int found = m_displayCombo->findData(saved);
    if (found < 0 && !saved.isEmpty()) {
        m_displayCombo->addItem(QStringLiteral("已保存：%1").arg(saved), saved);
        found = m_displayCombo->count() - 1;
    }
    m_displayCombo->setCurrentIndex(found < 0 ? 0 : found);
    m_syncingDisplays = false;
}

void HostPage::refreshPermissions(bool networkReady)
{
    if (!PlatformPermissions::needsSystemPermissionCheck()) {
        m_permCard->setVisible(false);
        return;
    }

    const auto st = PlatformPermissions::query();
    auto apply = [](QLabel *state, QPushButton *btn, bool ok) {
        state->setText(ok ? QStringLiteral("已授权") : QStringLiteral("未授权"));
        ThemeManager::setTone(state, ok ? "online" : "relay");
        btn->setText(ok ? QStringLiteral("已授权") : QStringLiteral("授权"));
        btn->setEnabled(!ok);
    };
    apply(m_screenState, m_screenBtn, st.screenRecording);
    apply(m_accessState, m_accessBtn, st.accessibility);
    apply(m_netState, m_netBtn, networkReady);
    m_permCard->setVisible(true);
}

// ==================== SettingsPage ====================

SettingsPage::SettingsPage(QWidget *parent)
    : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 14);
    root->setSpacing(14);

    auto *heading = new QLabel(QStringLiteral("设置"));
    heading->setObjectName(QStringLiteral("title"));
    root->addWidget(heading);

    // 服务器：当前地址 + 导出/复制/切换
    auto *serverGroup = new QFrame;
    serverGroup->setObjectName(QStringLiteral("card"));
    auto *sLay = new QVBoxLayout(serverGroup);
    sLay->setContentsMargins(14, 12, 14, 12);
    sLay->setSpacing(10);

    auto *serverTop = new QHBoxLayout;
    serverTop->addWidget(new QLabel(QStringLiteral("服务器")));
    serverTop->addStretch(1);
    m_serverValue = new QLabel(QStringLiteral("未配置"));
    m_serverValue->setObjectName(QStringLiteral("dim"));
    m_serverValue->setFont(monoFont(11));
    m_serverValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
    serverTop->addWidget(m_serverValue);
    sLay->addLayout(serverTop);

    auto *serverBtns = new QHBoxLayout;
    serverBtns->setSpacing(6);
    auto *shareBtn = new QPushButton(QStringLiteral("分享口令"));
    shareBtn->setObjectName(QStringLiteral("primary"));
    shareBtn->setToolTip(QStringLiteral("生成 starlingdesk:// 分享口令，对方复制后打开软件即可一键导入"));
    auto *qrBtn = new QPushButton(QStringLiteral("二维码分享"));
    qrBtn->setToolTip(QStringLiteral("展示加密分享二维码（可选一次性自动登录），手机端「扫码导入」即可使用"));
    auto *exportBtn = new QPushButton(QStringLiteral("导出配置"));
    exportBtn->setToolTip(QStringLiteral("导出 .starling 配置文件，对方双击即可导入"));
    auto *copyBtn = new QPushButton(QStringLiteral("复制地址"));
    auto *switchBtn = new QPushButton(QStringLiteral("切换服务器"));
    for (auto *b : {shareBtn, qrBtn, exportBtn, copyBtn, switchBtn})
        serverBtns->addWidget(b);
    serverBtns->addStretch(1);
    connect(shareBtn, &QPushButton::clicked, this, &SettingsPage::shareToken);
    connect(qrBtn, &QPushButton::clicked, this, &SettingsPage::shareQrCode);
    connect(exportBtn, &QPushButton::clicked, this, &SettingsPage::exportConfig);
    connect(copyBtn, &QPushButton::clicked, this, &SettingsPage::copyServerUrl);
    connect(switchBtn, &QPushButton::clicked, this, &SettingsPage::switchServerRequested);
    sLay->addLayout(serverBtns);

    root->addWidget(serverGroup);

    auto *group = new QFrame;
    group->setObjectName(QStringLiteral("card"));
    auto *gLay = new QVBoxLayout(group);
    gLay->setContentsMargins(14, 6, 14, 6);
    gLay->setSpacing(0);

    auto addRow = [&](const QString &label, QWidget *right, bool divider) {
        auto *row = new QHBoxLayout;
        row->setContentsMargins(0, 10, 0, 10);
        row->addWidget(new QLabel(label));
        row->addStretch(1);
        row->addWidget(right);
        gLay->addLayout(row);
        if (divider) {
            auto *line = new QFrame;
            line->setObjectName(QStringLiteral("divider"));
            line->setFixedHeight(1);
            gLay->addWidget(line);
        }
    };

    // 外观皮肤：自动 / 白天 / 黑夜
    auto *segWrap = new QFrame;
    segWrap->setObjectName(QStringLiteral("segWrap"));
    auto *segLay = new QHBoxLayout(segWrap);
    segLay->setContentsMargins(2, 2, 2, 2);
    segLay->setSpacing(2);
    m_autoBtn = new QPushButton(QStringLiteral("自动"));
    m_lightBtn = new QPushButton(QStringLiteral("白天"));
    m_darkBtn = new QPushButton(QStringLiteral("黑夜"));
    for (auto *b : {m_autoBtn, m_lightBtn, m_darkBtn}) {
        b->setObjectName(QStringLiteral("segBtn"));
        b->setFocusPolicy(Qt::NoFocus);
        segLay->addWidget(b);
    }
    connect(m_autoBtn, &QPushButton::clicked, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::Auto); });
    connect(m_lightBtn, &QPushButton::clicked, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::Light); });
    connect(m_darkBtn, &QPushButton::clicked, this, [] { ThemeManager::instance().setMode(ThemeManager::Mode::Dark); });
    connect(&ThemeManager::instance(), &ThemeManager::modeChanged, this, [this] { syncThemeButtons(); });
    syncThemeButtons();
    addRow(QStringLiteral("外观皮肤"), segWrap, true);

    // 关闭窗口默认收进托盘：被控端继续在线，避免“关窗即失联”
    m_tray = new ToggleSwitch;
    m_tray->setChecked(QSettings().value(QStringLiteral("ui/trayOnClose"), true).toBool());
    connect(m_tray, &QAbstractButton::toggled, this, [](bool on) {
        QSettings().setValue(QStringLiteral("ui/trayOnClose"), on);
    });
    addRow(QStringLiteral("关闭窗口最小化到托盘"), m_tray, true);

    // 主窗口顶栏的「互传」入口（沿用旧的 chatDrawerEnabled 键，升级后保持原开关状态）
    m_chatDrawer = new ToggleSwitch;
    m_chatDrawer->setChecked(QSettings().value(QStringLiteral("ui/chatDrawerEnabled"), true).toBool());
    connect(m_chatDrawer, &QAbstractButton::toggled, this, [this](bool on) {
        QSettings().setValue(QStringLiteral("ui/chatDrawerEnabled"), on);
        emit chatDrawerEnabledChanged(on);
    });
    addRow(QStringLiteral("桌面顶栏互传入口（非远控时）"), m_chatDrawer, true);

    // 硬件解码
    auto *dec = new QLabel(QStringLiteral("%1 · 自动").arg(platformEncoderLabel()));
    dec->setObjectName(QStringLiteral("dim"));
    dec->setFont(monoFont(11));
    addRow(QStringLiteral("硬件解码"), dec, false);

    root->addWidget(group);
    root->addStretch(1);
}

void SettingsPage::syncThemeButtons()
{
    const auto m = ThemeManager::instance().mode();
    setProp(m_autoBtn, "active", m == ThemeManager::Mode::Auto);
    setProp(m_lightBtn, "active", m == ThemeManager::Mode::Light);
    setProp(m_darkBtn, "active", m == ThemeManager::Mode::Dark);
}

void SettingsPage::setServerUrl(const QString &url)
{
    m_serverUrl = url;
    const QString display = ServerConfig::serverDisplay(url);
    m_serverValue->setText(display.isEmpty() ? QStringLiteral("未配置") : display);
    m_serverValue->setToolTip(url);
}

void SettingsPage::copyServerUrl()
{
    if (m_serverUrl.isEmpty()) {
        QToolTip::showText(QCursor::pos(), QStringLiteral("尚未配置服务器"), this);
        return;
    }
    QApplication::clipboard()->setText(m_serverUrl);
    QToolTip::showText(QCursor::pos(), QStringLiteral("已复制"), this);
}

void SettingsPage::shareToken()
{
    if (m_serverUrl.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("分享口令"),
                                 QStringLiteral("尚未配置服务器"));
        return;
    }

    bool ok = false;
    const QString pass = QInputDialog::getText(
        this, QStringLiteral("生成分享口令"),
        QStringLiteral("提取密码（留空则免密直连；发给他人建议设 4–8 位提取码）"),
        QLineEdit::Password, QString(), &ok);
    if (!ok)
        return;

    ParsedServerConfig cfg;
    cfg.server = m_serverUrl;
    QString error;
    const QString token = ServerConfig::encodeShareToken(cfg, pass, &error);
    if (token.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("生成分享口令"),
                             error.isEmpty() ? QStringLiteral("生成失败") : error);
        return;
    }

    QApplication::clipboard()->setText(token);
    QMessageBox::information(
        this, QStringLiteral("分享口令已复制"),
        pass.isEmpty()
            ? QStringLiteral("已复制免密分享口令到剪贴板。\n\n直接发给对方，对方复制后打开 Starlingdesk 即可一键连接服务器。")
            : QStringLiteral("已复制加密分享口令到剪贴板。\n\n发给对方并告知提取密码，对方复制后打开 Starlingdesk 即可一键导入。"));
}

void SettingsPage::shareQrCode()
{
    if (m_serverUrl.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("二维码分享"), QStringLiteral("尚未配置服务器"));
        return;
    }

    QSettings settings;
    const QString sessToken = settings.value(QStringLiteral("account/token")).toString().trimmed();
    const QString username = settings.value(QStringLiteral("account/username")).toString().trimmed();
    const bool canAutoLogin = !sessToken.isEmpty();

    // 1) 弹窗：默认附带一次性自动登录（须输入当前账号登录密码确认身份），也可只分享服务器地址
    QDialog optDlg(this);
    optDlg.setWindowTitle(QStringLiteral("生成二维码分享"));
    auto *optLay = new QVBoxLayout(&optDlg);
    optLay->setContentsMargins(24, 20, 24, 18);
    optLay->setSpacing(10);

    auto *autoBox = new QCheckBox(QStringLiteral("附带一次性自动登录（10 分钟内有效，仅可用 1 次，扫码后免登账号）"), &optDlg);
    autoBox->setChecked(canAutoLogin);
    autoBox->setEnabled(canAutoLogin);
    optLay->addWidget(autoBox);
    if (!canAutoLogin) {
        auto *warn = new QLabel(QStringLiteral("当前本机未登录账号，仅可分享服务器地址（对方扫码后手动登录）。"), &optDlg);
        warn->setWordWrap(true);
        warn->setObjectName(QStringLiteral("dim"));
        optLay->addWidget(warn);
    } else {
        auto *acctLbl = new QLabel(QStringLiteral("确认当前账号登录密码（账号：%1）").arg(username), &optDlg);
        optLay->addWidget(acctLbl);
        auto *passLabel = new QLabel(QStringLiteral("输入登录该账号的密码以确认本人身份（密码仅用于本次验证，不会写进二维码）"), &optDlg);
        passLabel->setObjectName(QStringLiteral("dim"));
        passLabel->setWordWrap(true);
        optLay->addWidget(passLabel);
    }

    auto *passEdit = new QLineEdit(&optDlg);
    passEdit->setEchoMode(QLineEdit::Password);
    passEdit->setPlaceholderText(QStringLiteral("当前账号登录密码"));
    optLay->addWidget(passEdit);

    auto *btnRow = new QHBoxLayout;
    btnRow->addStretch(1);
    auto *cancelBtn = new QPushButton(QStringLiteral("取消"), &optDlg);
    auto *okBtn = new QPushButton(QStringLiteral("生成二维码"), &optDlg);
    okBtn->setObjectName(QStringLiteral("primary"));
    btnRow->addWidget(cancelBtn);
    btnRow->addWidget(okBtn);
    optLay->addLayout(btnRow);
    connect(cancelBtn, &QPushButton::clicked, &optDlg, &QDialog::reject);
    QString accountPass;
    bool withTicket = false;
    connect(okBtn, &QPushButton::clicked, &optDlg, [&]() {
        withTicket = canAutoLogin && autoBox->isChecked();
        accountPass = passEdit->text();
        if (withTicket && accountPass.isEmpty()) {
            QMessageBox::warning(&optDlg, QStringLiteral("需要账号密码"),
                                 QStringLiteral("附带自动登录需要先输入当前账号的登录密码。"));
            passEdit->setFocus();
            return;
        }
        optDlg.accept();
    });
    if (optDlg.exec() != QDialog::Accepted)
        return;

    ParsedServerConfig cfg;
    cfg.server = m_serverUrl;
    if (withTicket) {
        // 2) 携带当前会话凭证 + 账号登录密码向 authd 申请一次性票据
        QJsonObject bodyObj;
        bodyObj.insert(QStringLiteral("password"), accountPass);
        accountPass.clear();

        QNetworkAccessManager nam;
        QNetworkRequest req(QUrl(m_serverUrl + QStringLiteral("/authd/v1/share-tickets")));
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + sessToken.toUtf8());
        req.setTransferTimeout(15000);
        QNetworkReply *reply = nam.post(req, QJsonDocument(bodyObj).toJson(QJsonDocument::Compact));
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        timer.start(16000);
        loop.exec();
        if (timer.isActive())
            timer.stop();
        const int httpCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        reply->deleteLater();
        if (httpCode != 200) {
            const QString msg = QJsonDocument::fromJson(data).object().value(QStringLiteral("error")).toString();
            QMessageBox::warning(
                this, QStringLiteral("二维码分享"),
                msg.isEmpty()
                    ? QStringLiteral("生成失败（请确认本机已登录账号，或重启软件重新登录后再试）")
                    : msg);
            return;
        }
        cfg.ticket = QJsonDocument::fromJson(data).object().value(QStringLiteral("ticket")).toString();
        if (cfg.ticket.isEmpty()) {
            QMessageBox::warning(this, QStringLiteral("二维码分享"), QStringLiteral("票据服务返回为空，请重试"));
            return;
        }
    }

    // 口令内容含一次性短效票据（10 分钟/单次），使用免密 p_ 格式，扫码即用；旧版本自动忽略 ticket 字段
    QString error;
    const QString token = ServerConfig::encodeShareToken(cfg, QString(), &error);
    if (token.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("二维码分享"), error.isEmpty() ? QStringLiteral("生成失败") : error);
        return;
    }

    const QByteArray tokenBytes = token.toUtf8();
    const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(tokenBytes.constData(), qrcodegen::QrCode::Ecc::MEDIUM);
    const int border = 4;
    const int scale = 6;
    const int dim = (qr.getSize() + border * 2) * scale;
    QImage img(dim, dim, QImage::Format_RGB32);
    img.fill(Qt::white);
    const QColor dark(24, 28, 38);
    for (int y = 0; y < qr.getSize(); ++y) {
        for (int x = 0; x < qr.getSize(); ++x) {
            if (!qr.getModule(x, y))
                continue;
            const int px = (x + border) * scale;
            const int py = (y + border) * scale;
            for (int dy = 0; dy < scale; ++dy)
                for (int dx = 0; dx < scale; ++dx)
                    img.setPixelColor(px + dx, py + dy, dark);
        }
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("服务器分享二维码"));
    auto *lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(22, 20, 22, 18);
    lay->setSpacing(10);

    auto *qrLbl = new QLabel(&dlg);
    qrLbl->setAlignment(Qt::AlignCenter);
    qrLbl->setPixmap(QPixmap::fromImage(img));
    qrLbl->setStyleSheet(QStringLiteral("background:#ffffff; border:1px solid #e2e6ef; border-radius:10px; padding:10px;"));
    lay->addWidget(qrLbl, 0, Qt::AlignCenter);

    auto *srvLbl = new QLabel(m_serverUrl, &dlg);
    srvLbl->setTextInteractionFlags(Qt::TextSelectableByMouse);
    srvLbl->setAlignment(Qt::AlignCenter);
    srvLbl->setObjectName(QStringLiteral("dim"));
    lay->addWidget(srvLbl);

    QString hint = QStringLiteral("手机打开 Starlingdesk → 扫码导入");
    if (cfg.ticket.isEmpty())
        hint += QStringLiteral("\n仅导入服务器地址（对方扫码后手动登录账号）");
    else
        hint += QStringLiteral("\n含一次性自动登录票据：10 分钟内有效、只能用 1 次\n扫码后直接登录当前账号进入设备列表，请尽快让本人扫描");
    auto *tipLbl = new QLabel(hint, &dlg);
    tipLbl->setAlignment(Qt::AlignCenter);
    lay->addWidget(tipLbl);

    auto *bottomRow = new QHBoxLayout;
    bottomRow->addStretch(1);
    auto *copyBtn = new QPushButton(QStringLiteral("复制分享口令"), &dlg);
    auto *closeBtn = new QPushButton(QStringLiteral("关闭"), &dlg);
    closeBtn->setObjectName(QStringLiteral("primary"));
    bottomRow->addWidget(copyBtn);
    bottomRow->addWidget(closeBtn);
    lay->addLayout(bottomRow);

    connect(copyBtn, &QPushButton::clicked, &dlg, [this, token]() {
        QApplication::clipboard()->setText(token);
        QMessageBox::information(this, QStringLiteral("分享口令"), QStringLiteral("已复制分享口令到剪贴板"));
    });
    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    dlg.exec();
}

void SettingsPage::exportConfig()
{
    if (m_serverUrl.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("导出配置"),
                                 QStringLiteral("尚未配置服务器"));
        return;
    }

    bool ok = false;
    const QString pass = QInputDialog::getText(
        this, QStringLiteral("导出配置"),
        QStringLiteral("提取密码（留空则明文导出；发给他人建议设 4–8 位提取码）"),
        QLineEdit::Password, QString(), &ok);
    if (!ok)
        return;

    QString desktop = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (desktop.isEmpty())
        desktop = QDir::homePath();
    QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存配置文件"),
        QDir(desktop).absoluteFilePath(QStringLiteral("starlingdesk.starling")),
        QStringLiteral("Starlingdesk 配置 (*.starling *.conf)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QStringLiteral(".starling"), Qt::CaseInsensitive)
        && !path.endsWith(QStringLiteral(".conf"), Qt::CaseInsensitive))
        path += QStringLiteral(".starling");

    ParsedServerConfig cfg;
    cfg.server = m_serverUrl;
    QString error;
    const QByteArray data = ServerConfig::encryptConfig(cfg, pass, &error);
    if (data.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("导出配置"),
                             error.isEmpty() ? QStringLiteral("导出失败") : error);
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, QStringLiteral("导出配置"),
                             QStringLiteral("无法写入文件：%1").arg(file.errorString()));
        return;
    }
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const bool written = file.write(data) == data.size();
    file.close();
    if (!written) {
        QMessageBox::warning(this, QStringLiteral("导出配置"),
                             QStringLiteral("写入文件失败：%1").arg(file.errorString()));
        return;
    }
    QMessageBox::information(
        this, QStringLiteral("导出配置"),
        QStringLiteral("已导出到：\n%1").arg(path));
}

// ==================== AuthPage ====================

AuthPage::AuthPage(QWidget *parent)
    : QWidget(parent)
{
    setAcceptDrops(true);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 20, 20, 20);
    outer->addStretch(2);

    auto *center = new QHBoxLayout;
    center->addStretch(1);

    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("card"));
    card->setFixedWidth(300);

    auto *lay = new QVBoxLayout(card);
    lay->setContentsMargins(20, 20, 20, 20);
    lay->setSpacing(10);

    auto *title = new QLabel(QStringLiteral("Starlingdesk"));
    title->setObjectName(QStringLiteral("title"));
    title->setAlignment(Qt::AlignCenter);
    lay->addWidget(title);

    // ---------- 未配置态：拖拽导入 / 填地址 ----------
    m_dropZone = new QFrame;
    m_dropZone->setObjectName(QStringLiteral("dropZone"));
    m_dropZone->setMinimumHeight(76);
    auto *dzLay = new QVBoxLayout(m_dropZone);
    dzLay->setContentsMargins(12, 12, 12, 12);
    dzLay->setSpacing(4);
    auto *dzText = new QLabel(QStringLiteral("把 .starling / .conf 从微信拖到这里"));
    dzText->setAlignment(Qt::AlignCenter);
    dzText->setWordWrap(true);
    auto *dzSub = new QLabel(QStringLiteral("也支持直接粘贴 starlingdesk:// 分享口令或服务器地址"));
    dzSub->setObjectName(QStringLiteral("dim"));
    dzSub->setAlignment(Qt::AlignCenter);
    dzSub->setWordWrap(true);
    QFont dzFont = dzSub->font();
    dzFont.setPixelSize(11);
    dzSub->setFont(dzFont);
    dzLay->addWidget(dzText);
    dzLay->addWidget(dzSub);

    m_serverEdit = new QLineEdit;
    m_serverEdit->setPlaceholderText(QStringLiteral("https://sd.example.com:8443 或 starlingdesk://v1/..."));

    m_serverActions = new QWidget;
    auto *actLay = new QHBoxLayout(m_serverActions);
    actLay->setContentsMargins(0, 0, 0, 0);
    actLay->setSpacing(6);
    auto *pasteBtn = new QPushButton(QStringLiteral("粘贴"));
    auto *pickBtn = new QPushButton(QStringLiteral("选择文件"));
    actLay->addWidget(pasteBtn);
    actLay->addWidget(pickBtn);
    actLay->addStretch(1);

    m_connectBtn = new QPushButton(QStringLiteral("连接服务器"));
    m_connectBtn->setObjectName(QStringLiteral("primary"));

    // ---------- 已配置态：注册 / 登录 ----------
    m_authBox = new QWidget;
    auto *authLay = new QVBoxLayout(m_authBox);
    authLay->setContentsMargins(0, 0, 0, 0);
    authLay->setSpacing(10);

    auto *segWrap = new QFrame;
    segWrap->setObjectName(QStringLiteral("segWrap"));
    auto *segLay = new QHBoxLayout(segWrap);
    segLay->setContentsMargins(2, 2, 2, 2);
    segLay->setSpacing(2);
    m_loginTab = new QPushButton(QStringLiteral("登录"));
    m_regTab = new QPushButton(QStringLiteral("注册"));
    m_loginTab->setObjectName(QStringLiteral("segBtn"));
    m_regTab->setObjectName(QStringLiteral("segBtn"));
    m_loginTab->setFocusPolicy(Qt::NoFocus);
    m_regTab->setFocusPolicy(Qt::NoFocus);
    segLay->addWidget(m_loginTab, 1);
    segLay->addWidget(m_regTab, 1);
    authLay->addWidget(segWrap);

    m_user = new QLineEdit;
    m_user->setPlaceholderText(QStringLiteral("账号"));
    QSettings s;
    m_user->setText(s.value(QStringLiteral("account/username")).toString());

    m_pass = new QLineEdit;
    m_pass->setPlaceholderText(QStringLiteral("密码"));
    m_pass->setEchoMode(QLineEdit::Password);

    m_submit = new QPushButton(QStringLiteral("登录"));
    m_submit->setObjectName(QStringLiteral("primary"));

    authLay->addWidget(m_user);
    authLay->addWidget(m_pass);
    authLay->addWidget(m_submit);

    // ---------- 已配置态底部：当前服务器 + 切换 ----------
    m_serverFoot = new QWidget;
    auto *footLay = new QHBoxLayout(m_serverFoot);
    footLay->setContentsMargins(0, 0, 0, 0);
    footLay->setSpacing(4);
    m_serverLabel = new QLabel;
    m_serverLabel->setObjectName(QStringLiteral("dim"));
    QFont svFont = m_serverLabel->font();
    svFont.setPixelSize(11);
    m_serverLabel->setFont(svFont);
    auto *switchBtn = new QPushButton(QStringLiteral("切换服务器"));
    switchBtn->setObjectName(QStringLiteral("linkBtn"));
    switchBtn->setCursor(Qt::PointingHandCursor);
    footLay->addStretch(1);
    footLay->addWidget(m_serverLabel);
    footLay->addWidget(switchBtn);
    footLay->addStretch(1);

    m_hint = new QLabel;
    m_hint->setWordWrap(true);
    m_hint->setVisible(false);

    m_back = new QPushButton(QStringLiteral("返回"));
    m_back->setVisible(false);

    lay->addWidget(m_dropZone);
    lay->addWidget(m_serverEdit);
    lay->addWidget(m_serverActions);
    lay->addWidget(m_connectBtn);
    lay->addWidget(m_authBox);
    lay->addWidget(m_serverFoot);
    lay->addWidget(m_hint);
    lay->addWidget(m_back);

    center->addWidget(card);
    center->addStretch(1);
    outer->addLayout(center);
    outer->addStretch(3);

    connect(m_loginTab, &QPushButton::clicked, this, [this] { setRegisterMode(false); });
    connect(m_regTab, &QPushButton::clicked, this, [this] { setRegisterMode(true); });
    connect(m_submit, &QPushButton::clicked, this, &AuthPage::submit);
    connect(m_pass, &QLineEdit::returnPressed, this, &AuthPage::submit);
    connect(m_back, &QPushButton::clicked, this, &AuthPage::backRequested);
    connect(pasteBtn, &QPushButton::clicked, this, [this] {
        const QString text = QApplication::clipboard()->text().trimmed();
        if (text.isEmpty()) {
            setHint(QStringLiteral("剪贴板里没有地址或口令"), "muted");
            return;
        }
        if (!ServerConfig::extractShareToken(text).isEmpty()) {
            emit serverTextDropped(text);
            return;
        }
        m_serverEdit->setText(text);
        setHint(QStringLiteral("点“连接服务器”继续"), "muted");
    });
    connect(pickBtn, &QPushButton::clicked, this, [this] {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (dir.isEmpty())
            dir = QDir::homePath();
        const QString path = QFileDialog::getOpenFileName(
            this, QStringLiteral("选择服务器配置"), dir,
            QStringLiteral("Starlingdesk 配置 (*.starling *.conf);;所有文件 (*)"));
        if (!path.isEmpty())
            emit configFileDropped(path);
    });
    connect(m_connectBtn, &QPushButton::clicked, this, [this] {
        emit serverConnectRequested(m_serverEdit->text());
    });
    connect(m_serverEdit, &QLineEdit::returnPressed, this, [this] {
        emit serverConnectRequested(m_serverEdit->text());
    });
    connect(switchBtn, &QPushButton::clicked, this, &AuthPage::switchServerRequested);

    setRegisterMode(false);
    setServerState(true, QString());
}

void AuthPage::setRegisterMode(bool reg)
{
    m_registerMode = reg;
    setProp(m_loginTab, "active", !reg);
    setProp(m_regTab, "active", reg);
    m_submit->setText(reg ? QStringLiteral("注册") : QStringLiteral("登录"));
}

void AuthPage::submit()
{
    const QString u = m_user->text().trimmed();
    const QString p = m_pass->text();
    if (u.isEmpty() || p.isEmpty()) {
        setHint(QStringLiteral("请输入账号和密码"), "error");
        return;
    }
    setBusy(true, m_registerMode ? QStringLiteral("注册中…") : QStringLiteral("接入中…"));
    if (m_registerMode)
        emit registerRequested(u, p);
    else
        emit loginRequested(u, p);
}

void AuthPage::setBusy(bool busy, const QString &text)
{
    m_submit->setEnabled(!busy);
    m_loginTab->setEnabled(!busy);
    m_regTab->setEnabled(!busy);
    m_connectBtn->setEnabled(!busy);
    m_serverEdit->setEnabled(!busy);
    m_serverActions->setEnabled(!busy);
    m_connectBtn->setText(busy && !text.isEmpty() ? text : QStringLiteral("连接服务器"));
    m_submit->setText(busy ? text : (m_registerMode ? QStringLiteral("注册") : QStringLiteral("登录")));
    if (!busy)
        setHint(QString());
}

void AuthPage::setHint(const QString &text, const char *tone)
{
    m_hint->setText(text);
    m_hint->setVisible(!text.isEmpty());
    ThemeManager::setTone(m_hint, tone);
}

void AuthPage::setBackVisible(bool visible)
{
    m_back->setVisible(visible);
}

bool AuthPage::isBusy() const
{
    return !m_submit->isEnabled();
}

void AuthPage::setServerState(bool configured, const QString &serverDisplayText)
{
    m_configured = configured;
    m_dropZone->setVisible(!configured);
    m_serverEdit->setVisible(!configured);
    m_serverActions->setVisible(!configured);
    m_connectBtn->setVisible(!configured);
    m_authBox->setVisible(configured);
    m_serverFoot->setVisible(configured);
    m_serverLabel->setText(serverDisplayText);
    m_serverLabel->setToolTip(serverDisplayText);
}

void AuthPage::setServerAddress(const QString &url)
{
    m_serverEdit->setText(url);
}

void AuthPage::setDropActive(bool on)
{
    if (m_dropZone->property("dropActive").toBool() == on)
        return;
    m_dropZone->setProperty("dropActive", on);
    if (QStyle *st = m_dropZone->style()) {
        st->unpolish(m_dropZone);
        st->polish(m_dropZone);
    }
}

void AuthPage::dragEnterEvent(QDragEnterEvent *e)
{
    const QMimeData *mime = e->mimeData();
    if (!mime || (!mime->hasUrls() && !mime->hasText())) {
        e->ignore();
        return;
    }
    e->acceptProposedAction();
    setDropActive(true);
    if (m_configured)
        setHint(QStringLiteral("松开导入服务器配置"), "muted");
}

void AuthPage::dragLeaveEvent(QDragLeaveEvent *)
{
    setDropActive(false);
    if (m_configured && m_hint->text() == QStringLiteral("松开导入服务器配置"))
        setHint(QString());
}

void AuthPage::dropEvent(QDropEvent *e)
{
    setDropActive(false);
    const QMimeData *mime = e->mimeData();
    if (!mime) {
        e->ignore();
        return;
    }
    if (mime->hasUrls()) {
        const QList<QUrl> urls = mime->urls();
        for (const QUrl &url : urls) {
            const QString path = url.toLocalFile();
            if (url.isLocalFile() && !path.isEmpty()) {
                e->acceptProposedAction();
                emit configFileDropped(path);
                return;
            }
        }
    }
    if (mime->hasText()) {
        const QString text = mime->text().trimmed();
        if (!text.isEmpty()) {
            e->acceptProposedAction();
            emit serverTextDropped(text);
            return;
        }
    }
    e->ignore();
}
