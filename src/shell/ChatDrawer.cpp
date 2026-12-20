#include "ChatDrawer.h"

#include "ThemeManager.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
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
constexpr int kHandleHeight = 88;
constexpr int kPanelWidth = 340;
constexpr int kPanelHeight = 540;

bool isImageFile(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    return ext == QStringLiteral("png") || ext == QStringLiteral("jpg")
        || ext == QStringLiteral("jpeg") || ext == QStringLiteral("webp")
        || ext == QStringLiteral("bmp") || ext == QStringLiteral("gif");
}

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
    m_handleDot->setFixedSize(6, 26);
    hLay->addWidget(m_handleDot);
    root->addWidget(m_handle, 0, Qt::AlignVCenter);

    // 2. 展开后的聊天抽屉面板
    m_panel = new QFrame;
    m_panel->setObjectName(QStringLiteral("card"));
    m_panel->setFixedSize(kPanelWidth, kPanelHeight);
    m_panel->setVisible(false);

    auto *pLay = new QVBoxLayout(m_panel);
    pLay->setContentsMargins(12, 10, 12, 10);
    pLay->setSpacing(8);

    // 顶栏：目标设备 + 收起按钮
    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    auto *title = new QLabel(QStringLiteral("互传"));
    QFont tf = title->font();
    tf.setBold(true);
    title->setFont(tf);
    top->addWidget(title);

    m_peerCombo = new QComboBox;
    m_peerCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    top->addWidget(m_peerCombo, 1);

    auto *collapseBtn = new QPushButton(QStringLiteral("收起 ›"));
    collapseBtn->setCursor(Qt::PointingHandCursor);
    collapseBtn->setFixedHeight(26);
    connect(collapseBtn, &QPushButton::clicked, this, [this] { setExpanded(false); });
    top->addWidget(collapseBtn);
    pLay->addLayout(top);

    // 消息列表区
    m_scroll = new QScrollArea;
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    auto *listWrap = new QWidget;
    m_msgLayout = new QVBoxLayout(listWrap);
    m_msgLayout->setContentsMargins(2, 4, 2, 4);
    m_msgLayout->setSpacing(8);
    m_emptyHint = new QLabel(QStringLiteral("支持文字、Ctrl+V 粘贴截图、拖拽文件\n文件需对方点击确认后才开始传输"));
    m_emptyHint->setObjectName(QStringLiteral("dim"));
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setWordWrap(true);
    m_msgLayout->addWidget(m_emptyHint);
    m_msgLayout->addStretch(1);
    m_scroll->setWidget(listWrap);
    pLay->addWidget(m_scroll, 1);

    // 输入区
    m_input = new QPlainTextEdit;
    m_input->setPlaceholderText(QStringLiteral("输入消息，Enter 发送，Ctrl+V 粘贴截图，或拖入文件…"));
    m_input->setFixedHeight(64);
    m_input->installEventFilter(this);
    pLay->addWidget(m_input);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(6);
    auto *imgBtn = new QPushButton(QStringLiteral("图片"));
    auto *fileBtn = new QPushButton(QStringLiteral("文件"));
    auto *sendBtn = new QPushButton(QStringLiteral("发送"));
    sendBtn->setObjectName(QStringLiteral("primary"));
    connect(imgBtn, &QPushButton::clicked, this, &ChatDrawer::pickAndSendImage);
    connect(fileBtn, &QPushButton::clicked, this, &ChatDrawer::pickAndSendFile);
    connect(sendBtn, &QPushButton::clicked, this, &ChatDrawer::sendCurrentText);
    actions->addWidget(imgBtn);
    actions->addWidget(fileBtn);
    actions->addStretch(1);
    actions->addWidget(sendBtn);
    pLay->addLayout(actions);

    root->addWidget(m_panel);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &ChatDrawer::updateHandleStyle);
    updateHandleStyle();

    if (m_chat) {
        connect(m_chat, &PeerChat::messageAdded, this, [this](const ChatMessage &msg) {
            appendMessageWidget(msg);
            if (!msg.outgoing) {
                selectPeerByIp(msg.peerIp);
                if (!m_expanded) {
                    m_hasUnread = true;
                    updateHandleStyle();
                }
                // 收到大文件确认请求时，若未处于全屏游戏则自动弹开提醒对方确认
                if (msg.kind == ChatMessage::Kind::FileOffer && !m_hiddenByGame && m_userEnabled)
                    setExpanded(true);
            }
        });
        connect(m_chat, &PeerChat::transferProgress, this,
                [this](const QString &id, qint64 done, qint64 total) {
            auto it = m_fileCards.find(id);
            if (it == m_fileCards.end())
                return;
            if (it->progress) {
                it->progress->setVisible(true);
                const int pct = total > 0 ? int((done * 100) / total) : 0;
                it->progress->setValue(std::clamp(pct, 0, 100));
            }
            if (it->statusLabel) {
                it->statusLabel->setText(QStringLiteral("%1 / %2")
                                             .arg(PeerChat::formatSize(done),
                                                  PeerChat::formatSize(total)));
            }
        });
        connect(m_chat, &PeerChat::transferStateChanged, this,
                [this](const QString &id, ChatMessage::TransferState state,
                       const QString &localPath, const QString &detail) {
            auto it = m_fileCards.find(id);
            if (it == m_fileCards.end())
                return;
            if (!localPath.isEmpty())
                it->localPath = localPath;
            if (it->acceptBtn)
                it->acceptBtn->setVisible(state == ChatMessage::TransferState::PendingConfirm);
            if (it->rejectBtn)
                it->rejectBtn->setVisible(state == ChatMessage::TransferState::PendingConfirm);
            if (it->progress)
                it->progress->setVisible(state == ChatMessage::TransferState::Transferring);
            if (it->openBtn)
                it->openBtn->setVisible(state == ChatMessage::TransferState::Completed && !it->localPath.isEmpty());
            if (it->statusLabel) {
                it->statusLabel->setText(detail);
                if (state == ChatMessage::TransferState::Completed)
                    ThemeManager::setTone(it->statusLabel, "online");
                else if (state == ChatMessage::TransferState::Failed || state == ChatMessage::TransferState::Rejected)
                    ThemeManager::setTone(it->statusLabel, "error");
                else
                    ThemeManager::setTone(it->statusLabel, "muted");
            }
        });
    }

    // 每秒检测全屏游戏状态：全屏游戏时自动隐藏，退出后恢复
    m_fsTimer = new QTimer(this);
    m_fsTimer->setInterval(1000);
    connect(m_fsTimer, &QTimer::timeout, this, &ChatDrawer::checkFullscreenGame);
    m_fsTimer->start();

    updateGeometryForState();
    // 登录后由 MainWindow::setSessionActive(true) 唤醒，未登录/未配置服务器时不打扰桌面
}

void ChatDrawer::setDevices(const QVector<Device> &devices)
{
    m_devices = devices;
    const QString prevIp = currentPeerIp();
    m_peerCombo->clear();

    for (const Device &d : devices) {
        if (!d.online)
            continue;
        const QString label = QStringLiteral("%1 (%2)")
                                  .arg(d.host.isEmpty() ? d.ip : d.host,
                                       d.direct ? QStringLiteral("直连") : QStringLiteral("中继"));
        m_peerCombo->addItem(label, d.ip);
    }
    if (m_peerCombo->count() == 0) {
        m_peerCombo->addItem(QStringLiteral("暂无在线设备"), QString());
    } else if (!prevIp.isEmpty()) {
        const int idx = m_peerCombo->findData(prevIp);
        if (idx >= 0)
            m_peerCombo->setCurrentIndex(idx);
    }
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
    } else if (m_userEnabled && !m_hiddenByGame) {
        // Wayland 禁止普通窗口自定位贴边，避免把细条拉手摆到屏幕中央；用户可从托盘/顶栏按需展开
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
    } else if (m_sessionActive && !m_hiddenByGame) {
        updateGeometryForState();
        show();
    }
}

void ChatDrawer::setHideInFullscreenGame(bool hide)
{
    m_hideInFullscreen = hide;
    if (!hide && m_hiddenByGame) {
        m_hiddenByGame = false;
        if (m_sessionActive && m_userEnabled) {
            updateGeometryForState();
            show();
        }
    }
}

void ChatDrawer::setActiveStreamPid(qint64 pid)
{
    m_activeStreamPid = pid;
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
    if (expanded) {
        m_hasUnread = false;
        updateHandleStyle();
    }
    m_panel->setVisible(expanded);
    updateGeometryForState();
    if (m_sessionActive && m_userEnabled && !m_hiddenByGame) {
        show();
        if (expanded) {
            raise();
            activateWindow();
            m_input->setFocus();
            scrollToBottom();
        }
    }
}

void ChatDrawer::sendQuickImage(const QByteArray &pngData, const QString &name)
{
    const QString ip = currentPeerIp();
    if (ip.isEmpty() || !m_chat)
        return;
    m_chat->sendImageData(ip, currentPeerHost(), pngData, name);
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
        "QLabel { background: %1; border-radius: 3px; border: none; }").arg(dotColor));
}

void ChatDrawer::checkFullscreenGame()
{
    if (!m_sessionActive || !m_userEnabled)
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
    } else {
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

    if (obj == m_input && ev->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(ev);
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
            && !(ke->modifiers() & Qt::ShiftModifier)) {
            sendCurrentText();
            return true;
        }
        if (ke->matches(QKeySequence::Paste)) {
            const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
            if (mime && mime->hasImage()) {
                const QImage img = qvariant_cast<QImage>(mime->imageData());
                if (!img.isNull()) {
                    QByteArray buf;
                    QBuffer b(&buf);
                    b.open(QIODevice::WriteOnly);
                    img.save(&b, "PNG");
                    const QString name = QStringLiteral("paste_%1.png")
                        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
                    sendQuickImage(buf, name);
                    return true;
                }
            }
            if (mime && mime->hasUrls()) {
                QStringList paths;
                for (const QUrl &u : mime->urls()) {
                    if (u.isLocalFile())
                        paths << u.toLocalFile();
                }
                if (!paths.isEmpty()) {
                    sendLocalPaths(paths);
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(obj, ev);
}

void ChatDrawer::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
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
        sendLocalPaths(paths);
    }
}

void ChatDrawer::sendCurrentText()
{
    const QString text = m_input->toPlainText().trimmed();
    const QString ip = currentPeerIp();
    if (text.isEmpty() || ip.isEmpty() || !m_chat)
        return;
    m_input->clear();
    m_chat->sendText(ip, currentPeerHost(), text);
}

void ChatDrawer::pickAndSendImage()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择图片"), QString(),
        QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp *.gif)"));
    if (!files.isEmpty())
        sendLocalPaths(files);
}

void ChatDrawer::pickAndSendFile()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要发送的文件"));
    if (!files.isEmpty())
        sendLocalPaths(files);
}

void ChatDrawer::sendLocalPaths(const QStringList &paths)
{
    const QString ip = currentPeerIp();
    if (ip.isEmpty() || !m_chat)
        return;
    const QString host = currentPeerHost();
    for (const QString &p : paths) {
        const QFileInfo fi(p);
        if (!fi.exists() || !fi.isFile())
            continue;
        if (isImageFile(p) && fi.size() <= PeerChat::kAutoImageLimitBytes)
            m_chat->sendImage(ip, host, p);
        else
            m_chat->sendFileOffer(ip, host, p);
    }
}

void ChatDrawer::appendMessageWidget(const ChatMessage &msg)
{
    if (m_emptyHint)
        m_emptyHint->setVisible(false);

    auto *bubble = new QFrame;
    bubble->setObjectName(QStringLiteral("card"));
    auto *lay = new QVBoxLayout(bubble);
    lay->setContentsMargins(10, 8, 10, 8);
    lay->setSpacing(6);

    auto *metaRow = new QHBoxLayout;
    const QString who = msg.outgoing
        ? QStringLiteral("我 → %1").arg(msg.peerHost.isEmpty() ? msg.peerIp : msg.peerHost)
        : (msg.peerHost.isEmpty() ? msg.peerIp : msg.peerHost);
    auto *whoLbl = new QLabel(who);
    whoLbl->setObjectName(QStringLiteral("tag"));
    auto *timeLbl = new QLabel(QDateTime::fromSecsSinceEpoch(msg.timestamp).toString(QStringLiteral("HH:mm")));
    timeLbl->setObjectName(QStringLiteral("dim"));
    metaRow->addWidget(whoLbl);
    metaRow->addStretch(1);
    metaRow->addWidget(timeLbl);
    lay->addLayout(metaRow);

    if (msg.kind == ChatMessage::Kind::Text) {
        auto *body = new QLabel(msg.text);
        body->setWordWrap(true);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        lay->addWidget(body);

        auto *btnRow = new QHBoxLayout;
        auto *errLbl = new QLabel;
        errLbl->setObjectName(QStringLiteral("dim"));
        btnRow->addWidget(errLbl);
        btnRow->addStretch(1);
        auto *copyBtn = new QPushButton(QStringLiteral("复制"));
        copyBtn->setFixedHeight(22);
        connect(copyBtn, &QPushButton::clicked, this, [text = msg.text] {
            QGuiApplication::clipboard()->setText(text);
        });
        btnRow->addWidget(copyBtn);
        lay->addLayout(btnRow);
        if (msg.outgoing) {
            FileCardWidgets card;
            card.statusLabel = errLbl;
            m_fileCards.insert(msg.id, card);
        }
    } else if (msg.kind == ChatMessage::Kind::Image) {
        QPixmap pm(msg.localPath);
        if (!pm.isNull()) {
            auto *imgLbl = new QLabel;
            imgLbl->setPixmap(pm.scaledToWidth(std::min(260, pm.width()), Qt::SmoothTransformation));
            lay->addWidget(imgLbl);
        }
        auto *btnRow = new QHBoxLayout;
        auto *copyImg = new QPushButton(QStringLiteral("复制图片"));
        auto *openImg = new QPushButton(QStringLiteral("打开"));
        copyImg->setFixedHeight(22);
        openImg->setFixedHeight(22);
        connect(copyImg, &QPushButton::clicked, this, [path = msg.localPath] {
            QImage img(path);
            if (!img.isNull())
                QGuiApplication::clipboard()->setImage(img);
        });
        connect(openImg, &QPushButton::clicked, this, [path = msg.localPath] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        auto *errLbl = new QLabel;
        errLbl->setObjectName(QStringLiteral("dim"));
        btnRow->addWidget(copyImg);
        btnRow->addWidget(openImg);
        btnRow->addWidget(errLbl);
        btnRow->addStretch(1);
        lay->addLayout(btnRow);
        if (msg.outgoing) {
            FileCardWidgets card;
            card.statusLabel = errLbl;
            m_fileCards.insert(msg.id, card);
        }
    } else if (msg.kind == ChatMessage::Kind::FileOffer) {
        auto *nameLbl = new QLabel(QStringLiteral("📎 %1 (%2)")
                                       .arg(msg.fileName, PeerChat::formatSize(msg.fileSize)));
        nameLbl->setWordWrap(true);
        lay->addWidget(nameLbl);

        auto *statusLbl = new QLabel(msg.outgoing
                                         ? QStringLiteral("等待对方点击确认接收…")
                                         : QStringLiteral("对方请求发送文件，请确认接收"));
        statusLbl->setObjectName(QStringLiteral("dim"));
        lay->addWidget(statusLbl);

        auto *bar = new QProgressBar;
        bar->setRange(0, 100);
        bar->setValue(0);
        bar->setTextVisible(false);
        bar->setFixedHeight(6);
        bar->setVisible(false);
        lay->addWidget(bar);

        auto *btnRow = new QHBoxLayout;
        btnRow->setSpacing(6);
        QPushButton *acceptBtn = nullptr;
        QPushButton *rejectBtn = nullptr;
        if (!msg.outgoing) {
            acceptBtn = new QPushButton(QStringLiteral("确认接收"));
            acceptBtn->setObjectName(QStringLiteral("primary"));
            acceptBtn->setFixedHeight(24);
            rejectBtn = new QPushButton(QStringLiteral("拒绝"));
            rejectBtn->setFixedHeight(24);
            connect(acceptBtn, &QPushButton::clicked, this, [this, id = msg.id] {
                if (m_chat)
                    m_chat->acceptFileOffer(id);
            });
            connect(rejectBtn, &QPushButton::clicked, this, [this, id = msg.id] {
                if (m_chat)
                    m_chat->rejectFileOffer(id);
            });
            btnRow->addWidget(acceptBtn);
            btnRow->addWidget(rejectBtn);
        }

        auto *openBtn = new QPushButton(QStringLiteral("打开文件夹"));
        openBtn->setFixedHeight(24);
        openBtn->setVisible(false);
        connect(openBtn, &QPushButton::clicked, this, [this, id = msg.id] {
            const auto it = m_fileCards.find(id);
            if (it != m_fileCards.end() && !it->localPath.isEmpty()) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(it->localPath).absolutePath()));
            }
        });
        btnRow->addWidget(openBtn);
        btnRow->addStretch(1);
        lay->addLayout(btnRow);

        FileCardWidgets card;
        card.statusLabel = statusLbl;
        card.progress = bar;
        card.acceptBtn = acceptBtn;
        card.rejectBtn = rejectBtn;
        card.openBtn = openBtn;
        card.localPath = msg.localPath;
        m_fileCards.insert(msg.id, card);
    }

    m_msgLayout->insertWidget(m_msgLayout->count() - 1, bubble);
    scrollToBottom();
}

QString ChatDrawer::currentPeerIp() const
{
    return m_peerCombo ? m_peerCombo->currentData().toString() : QString();
}

QString ChatDrawer::currentPeerHost() const
{
    const QString ip = currentPeerIp();
    for (const Device &d : m_devices) {
        if (d.ip == ip)
            return d.host;
    }
    return ip;
}

void ChatDrawer::selectPeerByIp(const QString &ip)
{
    if (!m_peerCombo || ip.isEmpty())
        return;
    const int idx = m_peerCombo->findData(ip);
    if (idx >= 0)
        m_peerCombo->setCurrentIndex(idx);
}

void ChatDrawer::scrollToBottom()
{
    QTimer::singleShot(0, this, [this] {
        if (m_scroll && m_scroll->verticalScrollBar())
            m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
    });
}
