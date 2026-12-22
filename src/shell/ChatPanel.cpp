#include "ChatPanel.h"

#include "ThemeManager.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPalette>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QStyle>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace {

struct ChatPalette {
    QString bg;
    QString elevated;
    QString elevatedHover;
    QString border;
    QString borderHover;
    QString text;
    QString muted;
    QString accent;
    QString accentHover;
    QString accentText;
    QString accentSoft;
    QString bubbleInBg;
    QString bubbleInBorder;
    QString bubbleOutBg;
    QString bubbleOutBorder;
    QString inputBg;
    QString dateBg;
    QString dateText;
    QString progressBg;
    QString scrollHandle;
    QString error;
    QString online;
};

ChatPalette paletteFor(bool dark)
{
    if (dark) {
        return {
            QStringLiteral("#1c1f25"), // bg
            QStringLiteral("#242933"), // elevated
            QStringLiteral("#2d3341"), // elevatedHover
            QStringLiteral("#2f3542"), // border
            QStringLiteral("#3f4757"), // borderHover
            QStringLiteral("#e6e8eb"), // text
            QStringLiteral("#8b93a1"), // muted
            QStringLiteral("#2f6bff"), // accent
            QStringLiteral("#3f78ff"), // accentHover
            QStringLiteral("#7aa3ff"), // accentText
            QStringLiteral("rgba(47, 107, 255, 0.18)"), // accentSoft
            QStringLiteral("#252a34"), // bubbleInBg
            QStringLiteral("#313847"), // bubbleInBorder
            QStringLiteral("rgba(47, 107, 255, 0.20)"), // bubbleOutBg
            QStringLiteral("rgba(102, 150, 255, 0.42)"), // bubbleOutBorder
            QStringLiteral("#15181d"), // inputBg
            QStringLiteral("#262b34"), // dateBg
            QStringLiteral("#8b93a1"), // dateText
            QStringLiteral("#2a303b"), // progressBg
            QStringLiteral("rgba(139, 147, 161, 0.38)"), // scrollHandle
            QStringLiteral("#f87171"), // error
            QStringLiteral("#34d399"), // online
        };
    }
    return {
        QStringLiteral("#ffffff"),
        QStringLiteral("#f0f2f6"),
        QStringLiteral("#e6e9f0"),
        QStringLiteral("#dfe3eb"),
        QStringLiteral("#c5ccd9"),
        QStringLiteral("#14161a"),
        QStringLiteral("#666e7d"),
        QStringLiteral("#2563eb"),
        QStringLiteral("#1d4ed8"),
        QStringLiteral("#2563eb"),
        QStringLiteral("rgba(37, 99, 235, 0.10)"),
        QStringLiteral("#f2f4f8"),
        QStringLiteral("#e3e7ef"),
        QStringLiteral("#e8efff"),
        QStringLiteral("#c9dafc"),
        QStringLiteral("#f6f7fa"),
        QStringLiteral("#eef0f4"),
        QStringLiteral("#666e7d"),
        QStringLiteral("#dfe3eb"),
        QStringLiteral("rgba(102, 110, 125, 0.35)"),
        QStringLiteral("#dc2626"),
        QStringLiteral("#10b981"),
    };
}

QString buildPanelQss(const ChatPalette &c)
{
    QString qss = QString::fromUtf8(R"QSS(
#chatPanel {
    background-color: @bg@;
    border: 1px solid @border@;
    border-radius: 14px;
}
QWidget#chatHeader, QWidget#chatRow, QWidget#chatList, QWidget#chatNoticeRow {
    background: transparent;
}
QWidget#qt_scrollarea_viewport { background: transparent; }
QLabel#chatTitle {
    color: @text@;
    font-size: 13px;
    font-weight: 600;
}
QComboBox#chatPeer {
    background-color: @elevated@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 9px;
    padding: 3px 24px 3px 10px;
    font-size: 12px;
    min-height: 20px;
}
QComboBox#chatPeer:hover { border-color: @borderHover@; }
QComboBox#chatPeer:focus { border-color: @accent@; }
QComboBox#chatPeer::drop-down { border: none; width: 0px; }
QComboBox#chatPeer::down-arrow { image: none; width: 0px; height: 0px; }
QComboBox#chatPeer QAbstractItemView {
    background-color: @bg@;
    color: @text@;
    border: 1px solid @border@;
    outline: none;
    selection-background-color: @accentSoft@;
    selection-color: @accentText@;
}
QPushButton#chatCloseBtn {
    background: transparent;
    border: none;
    color: @muted@;
    font-size: 17px;
    border-radius: 8px;
    padding: 0 0 2px 0;
}
QPushButton#chatCloseBtn:hover {
    background-color: @elevated@;
    color: @text@;
}
QFrame#chatDivider {
    background-color: @border@;
    border: none;
    min-height: 1px;
    max-height: 1px;
}
QScrollArea#chatScroll {
    background: transparent;
    border: none;
}
QScrollBar:vertical {
    background: transparent;
    width: 6px;
    margin: 2px 1px;
}
QScrollBar::handle:vertical {
    background: @scrollHandle@;
    border-radius: 2px;
    min-height: 24px;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QLabel#chatEmpty {
    color: @muted@;
    font-size: 12px;
    padding: 26px 10px;
}
QLabel#chatDateSep {
    background-color: @dateBg@;
    color: @dateText@;
    font-size: 11px;
    border-radius: 9px;
    padding: 2px 10px;
}
QFrame#bubbleIn {
    background-color: @bubbleInBg@;
    border: 1px solid @bubbleInBorder@;
    border-radius: 12px;
    border-top-left-radius: 4px;
}
QFrame#bubbleOut {
    background-color: @bubbleOutBg@;
    border: 1px solid @bubbleOutBorder@;
    border-radius: 12px;
    border-top-right-radius: 4px;
}
QLabel#bubbleText {
    color: @text@;
    font-size: 13px;
}
QLabel#bubbleMeta {
    color: @muted@;
    font-size: 10px;
}
QLabel#bubbleMeta[tone="error"] { color: @error@; }
QLabel#bubbleMeta[tone="online"] { color: @online@; }
QLabel#bubbleMeta[tone="muted"] { color: @muted@; }
QPushButton#chatLinkBtn {
    background: transparent;
    border: none;
    color: @accentText@;
    font-size: 11px;
    padding: 0 2px;
}
QPushButton#chatLinkBtn:hover { color: @accentHover@; }
QProgressBar#chatProgress {
    background-color: @progressBg@;
    border: none;
    border-radius: 2px;
}
QProgressBar#chatProgress::chunk {
    background-color: @accent@;
    border-radius: 2px;
}
QPushButton#bubbleBtnPrimary {
    background-color: @accent@;
    color: #ffffff;
    border: none;
    border-radius: 7px;
    padding: 0 12px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#bubbleBtnPrimary:hover { background-color: @accentHover@; }
QPushButton#bubbleBtn {
    background-color: @elevated@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 7px;
    padding: 0 10px;
    font-size: 12px;
}
QPushButton#bubbleBtn:hover { border-color: @borderHover@; }
QFrame#chatInputCard {
    background-color: @inputBg@;
    border: 1px solid @border@;
    border-radius: 12px;
}
QFrame#chatInputCard[dropActive="true"] {
    border: 1px dashed @accent@;
    background-color: @accentSoft@;
}
QPlainTextEdit#chatInput {
    background: transparent;
    border: none;
    color: @text@;
    font-size: 13px;
    selection-background-color: @accent@;
    selection-color: #ffffff;
}
QToolButton#chatPlusBtn {
    background-color: @elevated@;
    color: @muted@;
    border: 1px solid @border@;
    border-radius: 15px;
    font-size: 17px;
    font-weight: 500;
    padding: 0 0 2px 0;
}
QToolButton#chatPlusBtn:hover {
    background-color: @elevatedHover@;
    color: @text@;
    border-color: @borderHover@;
}
QToolButton#chatPlusBtn:pressed {
    background-color: @accentSoft@;
    color: @accentText@;
}
QToolButton#chatPlusBtn:disabled {
    background-color: @elevated@;
    color: @muted@;
    border-color: @border@;
}
QToolButton#chatPlusBtn::menu-indicator { width: 0; height: 0; image: none; }
QPushButton#chatSendBtn {
    background-color: @accent@;
    color: #ffffff;
    border: none;
    border-radius: 10px;
    padding: 0 16px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#chatSendBtn:hover { background-color: @accentHover@; }
QPushButton#chatSendBtn:disabled {
    background-color: @elevated@;
    color: @muted@;
}
)QSS");

    auto sub = [&qss](const char *key, const QString &val) {
        qss.replace(QString::fromLatin1(key), val);
    };
    sub("@bg@", c.bg);
    sub("@elevated@", c.elevated);
    sub("@elevatedHover@", c.elevatedHover);
    sub("@border@", c.border);
    sub("@borderHover@", c.borderHover);
    sub("@text@", c.text);
    sub("@muted@", c.muted);
    sub("@accent@", c.accent);
    sub("@accentHover@", c.accentHover);
    sub("@accentText@", c.accentText);
    sub("@accentSoft@", c.accentSoft);
    sub("@bubbleInBg@", c.bubbleInBg);
    sub("@bubbleInBorder@", c.bubbleInBorder);
    sub("@bubbleOutBg@", c.bubbleOutBg);
    sub("@bubbleOutBorder@", c.bubbleOutBorder);
    sub("@inputBg@", c.inputBg);
    sub("@dateBg@", c.dateBg);
    sub("@dateText@", c.dateText);
    sub("@progressBg@", c.progressBg);
    sub("@scrollHandle@", c.scrollHandle);
    sub("@error@", c.error);
    sub("@online@", c.online);
    return qss;
}

bool isImageFile(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    return ext == QStringLiteral("png") || ext == QStringLiteral("jpg")
        || ext == QStringLiteral("jpeg") || ext == QStringLiteral("webp")
        || ext == QStringLiteral("bmp") || ext == QStringLiteral("gif");
}

QStringList mimeLocalFiles(const QMimeData *mime)
{
    QStringList paths;
    if (!mime || !mime->hasUrls())
        return paths;
    for (const QUrl &u : mime->urls()) {
        if (u.isLocalFile())
            paths << u.toLocalFile();
    }
    return paths;
}

QString formatDateLabel(const QDate &date)
{
    const QDate today = QDate::currentDate();
    if (date == today)
        return QStringLiteral("今天");
    if (date == today.addDays(-1))
        return QStringLiteral("昨天");
    if (date.year() == today.year()) {
        const QString week = QLocale().dayName(date.dayOfWeek(), QLocale::ShortFormat);
        return QStringLiteral("%1月%2日 %3").arg(date.month()).arg(date.day()).arg(week);
    }
    return QStringLiteral("%1年%2月%3日").arg(date.year()).arg(date.month()).arg(date.day());
}

// 目标设备下拉框：隐藏默认箭头，自己画一个随主题变色的细雪佛龙
class PeerCombo : public QComboBox {
public:
    explicit PeerCombo(QWidget *parent = nullptr)
        : QComboBox(parent)
    {
    }

    std::function<QColor()> arrowColor;

protected:
    void paintEvent(QPaintEvent *e) override
    {
        QComboBox::paintEvent(e);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor col = arrowColor ? arrowColor() : palette().color(QPalette::WindowText);
        p.setPen(QPen(col, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const qreal cx = width() - 15.0;
        const qreal cy = height() / 2.0;
        p.drawLine(QPointF(cx - 3.6, cy - 1.6), QPointF(cx, cy + 2.0));
        p.drawLine(QPointF(cx, cy + 2.0), QPointF(cx + 3.6, cy - 1.6));
    }
};

// 自定义输入框：默认 QPlainTextEdit 会把拖入的文件当成路径文本插入，
// 这里优先把本地文件 / 图片转交给聊天面板发送。
class ChatTextEdit : public QPlainTextEdit {
public:
    explicit ChatTextEdit(QWidget *parent = nullptr)
        : QPlainTextEdit(parent)
    {
        setAcceptDrops(true);
    }

    std::function<void(const QStringList &)> filesDropped;
    std::function<void(const QImage &)> imageDropped;
    std::function<void(bool)> dragActiveChanged;

protected:
    bool hasPayload(const QMimeData *mime) const
    {
        if (!mime)
            return false;
        if (!mimeLocalFiles(mime).isEmpty())
            return true;
        return mime->hasImage();
    }

    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (hasPayload(e->mimeData())) {
            e->acceptProposedAction();
            if (dragActiveChanged)
                dragActiveChanged(true);
            return;
        }
        QPlainTextEdit::dragEnterEvent(e);
    }

    void dragMoveEvent(QDragMoveEvent *e) override
    {
        if (hasPayload(e->mimeData())) {
            e->acceptProposedAction();
            return;
        }
        QPlainTextEdit::dragMoveEvent(e);
    }

    void dragLeaveEvent(QDragLeaveEvent *e) override
    {
        if (dragActiveChanged)
            dragActiveChanged(false);
        QPlainTextEdit::dragLeaveEvent(e);
    }

    void dropEvent(QDropEvent *e) override
    {
        if (dragActiveChanged)
            dragActiveChanged(false);
        const QMimeData *mime = e->mimeData();
        const QStringList paths = mimeLocalFiles(mime);
        if (!paths.isEmpty()) {
            e->acceptProposedAction();
            if (filesDropped)
                filesDropped(paths);
            return;
        }
        if (mime && mime->hasImage()) {
            const QImage img = qvariant_cast<QImage>(mime->imageData());
            if (!img.isNull()) {
                e->acceptProposedAction();
                if (imageDropped)
                    imageDropped(img);
                return;
            }
        }
        QPlainTextEdit::dropEvent(e);
    }
};

} // namespace

ChatPanel::ChatPanel(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("chatPanel"));
    setAttribute(Qt::WA_StyledBackground, true);
    setAcceptDrops(true);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── 顶部：标题 + 目标设备 + 收起 ──────────────────────────────
    auto *header = new QWidget(this);
    header->setObjectName(QStringLiteral("chatHeader"));
    auto *hLay = new QHBoxLayout(header);
    hLay->setContentsMargins(14, 10, 8, 8);
    hLay->setSpacing(8);

    m_title = new QLabel(QStringLiteral("互传"), header);
    m_title->setObjectName(QStringLiteral("chatTitle"));
    hLay->addWidget(m_title);

    m_peerCombo = new PeerCombo(header);
    m_peerCombo->setObjectName(QStringLiteral("chatPeer"));
    m_peerCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_peerCombo->setFixedHeight(28);
    m_peerCombo->setCursor(Qt::PointingHandCursor);
    m_peerCombo->setFocusPolicy(Qt::NoFocus);
    m_peerCombo->setToolTip(QStringLiteral("选择要发送到的设备"));
    hLay->addWidget(m_peerCombo, 1);
    connect(m_peerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onPeerChanged(); });

    m_closeBtn = new QPushButton(QStringLiteral("×"), header);
    m_closeBtn->setObjectName(QStringLiteral("chatCloseBtn"));
    m_closeBtn->setFixedSize(26, 26);
    m_closeBtn->setCursor(Qt::PointingHandCursor);
    m_closeBtn->setFocusPolicy(Qt::NoFocus);
    m_closeBtn->setToolTip(QStringLiteral("收起聊天"));
    connect(m_closeBtn, &QPushButton::clicked, this, &ChatPanel::closeRequested);
    hLay->addWidget(m_closeBtn);
    root->addWidget(header);

    auto *divider = new QFrame(this);
    divider->setObjectName(QStringLiteral("chatDivider"));
    divider->setFixedHeight(1);
    root->addWidget(divider);

    // ── 中部：消息列表 ───────────────────────────────────────────
    m_scroll = new QScrollArea(this);
    m_scroll->setObjectName(QStringLiteral("chatScroll"));
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAcceptDrops(true);
    m_scroll->viewport()->installEventFilter(this);
    m_scroll->setFocusPolicy(Qt::NoFocus);

    m_listWrap = new QWidget;
    m_listWrap->setObjectName(QStringLiteral("chatList"));
    m_listWrap->setAcceptDrops(true);
    m_listWrap->installEventFilter(this);
    m_msgLayout = new QVBoxLayout(m_listWrap);
    m_msgLayout->setContentsMargins(10, 10, 10, 10);
    m_msgLayout->setSpacing(8);

    m_emptyHint = new QLabel(m_listWrap);
    m_emptyHint->setObjectName(QStringLiteral("chatEmpty"));
    m_emptyHint->setAlignment(Qt::AlignCenter);
    m_emptyHint->setWordWrap(true);
    m_emptyHint->setText(QStringLiteral("暂无在线设备\n同一账号的其他设备上线后即可互传"));
    m_msgLayout->addWidget(m_emptyHint);
    m_msgLayout->addStretch(1);
    m_scroll->setWidget(m_listWrap);
    root->addWidget(m_scroll, 1);

    // ── 底部：输入卡片（输入框 + 一行工具：[+] ... [发送]）─────────
    auto *footer = new QWidget(this);
    auto *fLay = new QVBoxLayout(footer);
    fLay->setContentsMargins(10, 4, 10, 10);
    fLay->setSpacing(0);

    m_inputCard = new QFrame(footer);
    m_inputCard->setObjectName(QStringLiteral("chatInputCard"));
    auto *cardLay = new QVBoxLayout(m_inputCard);
    cardLay->setContentsMargins(8, 6, 8, 6);
    cardLay->setSpacing(4);

    auto *edit = new ChatTextEdit(m_inputCard);
    edit->setObjectName(QStringLiteral("chatInput"));
    edit->setFrameShape(QFrame::NoFrame);
    edit->setPlaceholderText(QStringLiteral("输入消息，Enter 发送，Shift+Enter 换行"));
    edit->document()->setDocumentMargin(4);
    edit->setFixedHeight(34);
    edit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->installEventFilter(this);
    edit->filesDropped = [this](const QStringList &paths) { sendLocalPaths(paths); };
    edit->imageDropped = [this](const QImage &img) {
        QByteArray buf;
        QBuffer b(&buf);
        b.open(QIODevice::WriteOnly);
        img.save(&b, "PNG");
        sendQuickImage(buf, QStringLiteral("drop_%1.png")
                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
    };
    edit->dragActiveChanged = [this](bool on) { setDropActive(on); };
    m_input = edit;
    cardLay->addWidget(m_input);
    connect(m_input, &QPlainTextEdit::textChanged, this, [this] {
        adjustInputHeight();
        updateComposerState();
    });

    auto *toolRow = new QHBoxLayout;
    toolRow->setContentsMargins(0, 0, 0, 0);
    toolRow->setSpacing(6);

    m_plusBtn = new QToolButton(m_inputCard);
    m_plusBtn->setObjectName(QStringLiteral("chatPlusBtn"));
    m_plusBtn->setText(QStringLiteral("+"));
    m_plusBtn->setFixedSize(30, 30);
    m_plusBtn->setCursor(Qt::PointingHandCursor);
    m_plusBtn->setFocusPolicy(Qt::NoFocus);
    m_plusBtn->setToolTip(QStringLiteral("发送图片或文件"));
    m_plusBtn->setPopupMode(QToolButton::InstantPopup);
    m_plusMenu = new QMenu(this);
    m_plusMenu->setObjectName(QStringLiteral("chatPlusMenu"));
    QAction *imgAct = m_plusMenu->addAction(QStringLiteral("发送图片"));
    QAction *fileAct = m_plusMenu->addAction(QStringLiteral("发送文件"));
    connect(imgAct, &QAction::triggered, this, &ChatPanel::pickImages);
    connect(fileAct, &QAction::triggered, this, &ChatPanel::pickFiles);
    m_plusBtn->setMenu(m_plusMenu);
    toolRow->addWidget(m_plusBtn);
    toolRow->addStretch(1);

    m_sendBtn = new QPushButton(QStringLiteral("发送"), m_inputCard);
    m_sendBtn->setObjectName(QStringLiteral("chatSendBtn"));
    m_sendBtn->setFixedHeight(30);
    m_sendBtn->setMinimumWidth(62);
    m_sendBtn->setCursor(Qt::PointingHandCursor);
    m_sendBtn->setFocusPolicy(Qt::NoFocus);
    m_sendBtn->setToolTip(QStringLiteral("发送消息（Enter）"));
    connect(m_sendBtn, &QPushButton::clicked, this, &ChatPanel::sendCurrentText);
    toolRow->addWidget(m_sendBtn);
    cardLay->addLayout(toolRow);

    fLay->addWidget(m_inputCard);
    root->addWidget(footer);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &ChatPanel::rebuildStyles);
    rebuildStyles();
    updateComposerState();
}

void ChatPanel::setChat(PeerChat *chat)
{
    if (m_chat == chat)
        return;
    m_chat = chat;
    if (!m_chat)
        return;

    connect(m_chat, &PeerChat::messageAdded, this, &ChatPanel::onChatMessage);
    connect(m_chat, &PeerChat::transferProgress, this,
            [this](const QString &id, qint64 done, qint64 total) {
        auto it = m_bubbles.find(id);
        if (it == m_bubbles.end())
            return;
        if (it->progress) {
            it->progress->setVisible(true);
            const int pct = total > 0 ? int((done * 100) / total) : 0;
            it->progress->setValue(std::clamp(pct, 0, 100));
        }
        if (it->statusLabel) {
            it->statusLabel->setVisible(true);
            it->statusLabel->setText(QStringLiteral("%1 / %2")
                                         .arg(PeerChat::formatSize(done), PeerChat::formatSize(total)));
        }
    });
    connect(m_chat, &PeerChat::transferStateChanged, this,
            [this](const QString &id, ChatMessage::TransferState state,
                   const QString &localPath, const QString &detail) {
        auto it = m_bubbles.find(id);
        if (it == m_bubbles.end())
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
            it->statusLabel->setVisible(true);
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

void ChatPanel::setDevices(const QVector<Device> &devices)
{
    m_devices = devices;
    QStringList sig;
    for (const Device &d : devices) {
        if (!d.online)
            continue;
        sig << QStringLiteral("%1|%2|%3").arg(d.host, d.ip, d.direct ? QStringLiteral("1") : QStringLiteral("0"));
    }
    const QString next = sig.join(QChar(0x1f));
    if (next == m_devicesSignature)
        return;
    m_devicesSignature = next;
    rebuildPeerCombo();
}

void ChatPanel::setCloseButtonVisible(bool visible)
{
    if (m_closeBtn)
        m_closeBtn->setVisible(visible);
}

void ChatPanel::refreshPeerLabels()
{
    if (!m_peerCombo)
        return;
    QSignalBlocker block(m_peerCombo);
    for (int i = 0; i < m_peerCombo->count(); ++i) {
        const QString ip = m_peerCombo->itemData(i).toString();
        if (ip.isEmpty())
            continue;
        const QString base = m_peerCombo->itemData(i, Qt::UserRole + 1).toString();
        m_peerCombo->setItemText(i, m_peerUnread.contains(ip) ? QStringLiteral("● ") + base : base);
    }
}

void ChatPanel::rebuildPeerCombo()
{
    if (!m_peerCombo)
        return;
    const QString prev = currentPeerIp();
    {
        QSignalBlocker block(m_peerCombo);
        m_peerCombo->clear();
        for (const Device &d : m_devices) {
            if (!d.online)
                continue;
            const QString host = d.host.isEmpty() ? d.ip : d.host;
            const QString base = QStringLiteral("%1 · %2")
                                     .arg(host, d.direct ? QStringLiteral("直连") : QStringLiteral("中继"));
            const QString label = m_peerUnread.contains(d.ip) ? QStringLiteral("● ") + base : base;
            m_peerCombo->addItem(label, d.ip);
            m_peerCombo->setItemData(m_peerCombo->count() - 1, base, Qt::UserRole + 1);
        }
        if (m_peerCombo->count() == 0)
            m_peerCombo->addItem(QStringLiteral("暂无在线设备"), QString());
        if (!prev.isEmpty()) {
            const int idx = m_peerCombo->findData(prev);
            if (idx >= 0)
                m_peerCombo->setCurrentIndex(idx);
        }
    }
    if (currentPeerIp() != m_renderedPeerIp)
        onPeerChanged();
    else
        updateComposerState();
}

void ChatPanel::onPeerChanged()
{
    const QString ip = currentPeerIp();
    if (ip == m_renderedPeerIp) {
        updateComposerState();
        return;
    }
    if (!ip.isEmpty())
        clearPeerUnread(ip);
    rebuildMessageList();
    updateComposerState();
}

void ChatPanel::rebuildMessageList()
{
    if (!m_msgLayout || !m_listWrap)
        return;
    m_bubbles.clear();
    m_lastDate = QDate();
    m_renderedPeerIp = currentPeerIp();

    m_listWrap->setUpdatesEnabled(false);
    while (QLayoutItem *item = m_msgLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            if (w != m_emptyHint) {
                w->hide();
                w->deleteLater();
            }
        }
        delete item;
    }

    const bool hasPeer = !m_renderedPeerIp.isEmpty();
    if (m_emptyHint) {
        m_emptyHint->setText(hasPeer
            ? QStringLiteral("还没有聊天记录\n拖入文件、Ctrl+V 粘贴截图，或输入文字开始聊天")
            : QStringLiteral("暂无在线设备\n同一账号的其他设备上线后即可互传"));
        m_emptyHint->setVisible(true);
        m_msgLayout->addWidget(m_emptyHint);
    }
    m_msgLayout->addStretch(1);

    const QVector<ChatMessage> msgs = (m_chat && hasPeer)
        ? m_chat->history(m_renderedPeerIp)
        : QVector<ChatMessage>();
    for (const ChatMessage &m : msgs)
        appendMessageWidget(m, false);
    if (!msgs.isEmpty() && m_emptyHint)
        m_emptyHint->setVisible(false);

    m_listWrap->setUpdatesEnabled(true);
    scrollToBottom();
}

void ChatPanel::appendDateSeparator(const QDate &date)
{
    auto *row = new QWidget(m_listWrap);
    row->setObjectName(QStringLiteral("chatRow"));
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 4, 0, 0);
    lay->setSpacing(0);
    auto *sep = new QLabel(formatDateLabel(date), row);
    sep->setObjectName(QStringLiteral("chatDateSep"));
    sep->setAlignment(Qt::AlignCenter);
    sep->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    lay->addStretch(1);
    lay->addWidget(sep);
    lay->addStretch(1);
    m_msgLayout->insertWidget(std::max(0, m_msgLayout->count() - 1), row);
}

void ChatPanel::appendMessageWidget(const ChatMessage &msg, bool scroll)
{
    if (!m_listWrap || !m_msgLayout)
        return;

    const QDateTime dt = QDateTime::fromSecsSinceEpoch(msg.timestamp);
    const QDate date = dt.date();
    if (!m_lastDate.isValid() || date != m_lastDate) {
        appendDateSeparator(date);
        m_lastDate = date;
    }
    if (m_emptyHint)
        m_emptyHint->setVisible(false);

    auto *row = new QWidget(m_listWrap);
    row->setObjectName(QStringLiteral("chatRow"));
    auto *rowLay = new QHBoxLayout(row);
    rowLay->setContentsMargins(0, 0, 0, 0);
    rowLay->setSpacing(0);

    auto *bubble = new QFrame(row);
    bubble->setObjectName(msg.outgoing ? QStringLiteral("bubbleOut") : QStringLiteral("bubbleIn"));
    bubble->setMaximumWidth(272);
    auto *lay = new QVBoxLayout(bubble);
    lay->setContentsMargins(11, 8, 11, 7);
    lay->setSpacing(5);

    const QString timeText = dt.toString(QStringLiteral("HH:mm"));

    auto makeLinkBtn = [bubble](const QString &text, const QString &tip) {
        auto *b = new QPushButton(text, bubble);
        b->setObjectName(QStringLiteral("chatLinkBtn"));
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(20);
        if (!tip.isEmpty())
            b->setToolTip(tip);
        return b;
    };

    if (msg.kind == ChatMessage::Kind::Text) {
        auto *body = new QLabel(msg.text, bubble);
        body->setObjectName(QStringLiteral("bubbleText"));
        body->setWordWrap(true);
        body->setTextFormat(Qt::PlainText);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        body->setMaximumWidth(246);
        lay->addWidget(body);

        auto *foot = new QHBoxLayout;
        foot->setSpacing(4);
        auto *timeLbl = new QLabel(timeText, bubble);
        timeLbl->setObjectName(QStringLiteral("bubbleMeta"));
        foot->addWidget(timeLbl);
        foot->addStretch(1);
        if (msg.outgoing) {
            auto *errLbl = new QLabel(bubble);
            errLbl->setObjectName(QStringLiteral("bubbleMeta"));
            errLbl->setWordWrap(true);
            errLbl->setVisible(false);
            foot->addWidget(errLbl);
            BubbleWidgets card;
            card.statusLabel = errLbl;
            m_bubbles.insert(msg.id, card);
        }
        auto *copyBtn = makeLinkBtn(QStringLiteral("复制"), QStringLiteral("复制文字"));
        connect(copyBtn, &QPushButton::clicked, this, [text = msg.text] {
            QGuiApplication::clipboard()->setText(text);
        });
        foot->addWidget(copyBtn);
        lay->addLayout(foot);
    } else if (msg.kind == ChatMessage::Kind::Image) {
        const QPixmap pm(msg.localPath);
        if (!pm.isNull()) {
            auto *imgLbl = new QLabel(bubble);
            imgLbl->setObjectName(QStringLiteral("bubbleImage"));
            imgLbl->setPixmap(pm.scaledToWidth(std::min(228, std::max(1, pm.width())), Qt::SmoothTransformation));
            imgLbl->setFixedSize(imgLbl->pixmap().size());
            lay->addWidget(imgLbl);
        } else {
            auto *goneLbl = new QLabel(QStringLiteral("图片文件已不存在"), bubble);
            goneLbl->setObjectName(QStringLiteral("bubbleMeta"));
            lay->addWidget(goneLbl);
        }

        auto *foot = new QHBoxLayout;
        foot->setSpacing(4);
        auto *timeLbl = new QLabel(timeText, bubble);
        timeLbl->setObjectName(QStringLiteral("bubbleMeta"));
        foot->addWidget(timeLbl);
        foot->addStretch(1);
        if (msg.outgoing) {
            auto *errLbl = new QLabel(bubble);
            errLbl->setObjectName(QStringLiteral("bubbleMeta"));
            errLbl->setWordWrap(true);
            errLbl->setVisible(false);
            foot->addWidget(errLbl);
            BubbleWidgets card;
            card.statusLabel = errLbl;
            m_bubbles.insert(msg.id, card);
        }
        if (!pm.isNull()) {
            auto *copyImg = makeLinkBtn(QStringLiteral("复制"), QStringLiteral("复制图片"));
            connect(copyImg, &QPushButton::clicked, this, [path = msg.localPath] {
                QImage img(path);
                if (!img.isNull())
                    QGuiApplication::clipboard()->setImage(img);
            });
            auto *openImg = makeLinkBtn(QStringLiteral("打开"), QStringLiteral("用默认程序打开图片"));
            connect(openImg, &QPushButton::clicked, this, [path = msg.localPath] {
                QDesktopServices::openUrl(QUrl::fromLocalFile(path));
            });
            foot->addWidget(copyImg);
            foot->addWidget(openImg);
        }
        lay->addLayout(foot);
    } else if (msg.kind == ChatMessage::Kind::FileOffer) {
        auto *nameLbl = new QLabel(QStringLiteral("📎  %1")
                                       .arg(msg.fileName.isEmpty() ? QStringLiteral("未命名文件") : msg.fileName),
                                   bubble);
        nameLbl->setObjectName(QStringLiteral("bubbleText"));
        nameLbl->setWordWrap(true);
        nameLbl->setTextFormat(Qt::PlainText);
        nameLbl->setMaximumWidth(246);
        lay->addWidget(nameLbl);

        auto *sizeLbl = new QLabel(PeerChat::formatSize(msg.fileSize), bubble);
        sizeLbl->setObjectName(QStringLiteral("bubbleMeta"));
        lay->addWidget(sizeLbl);

        const bool pending = msg.state == ChatMessage::TransferState::PendingConfirm;
        const bool transferring = msg.state == ChatMessage::TransferState::Transferring;
        const bool done = msg.state == ChatMessage::TransferState::Completed;
        const bool failed = msg.state == ChatMessage::TransferState::Failed
            || msg.state == ChatMessage::TransferState::Rejected;

        QString statusText = msg.stateDetail;
        if (statusText.isEmpty()) {
            if (pending)
                statusText = msg.outgoing ? QStringLiteral("等待对方点击确认接收…")
                                          : QStringLiteral("对方请求发送文件，请确认接收");
            else if (transferring)
                statusText = msg.outgoing ? QStringLiteral("正在发送…") : QStringLiteral("正在接收…");
            else if (done)
                statusText = msg.outgoing ? QStringLiteral("发送完成") : QStringLiteral("接收完成");
        }
        auto *statusLbl = new QLabel(statusText, bubble);
        statusLbl->setObjectName(QStringLiteral("bubbleMeta"));
        statusLbl->setWordWrap(true);
        if (done)
            statusLbl->setProperty("tone", "online");
        else if (failed)
            statusLbl->setProperty("tone", "error");
        lay->addWidget(statusLbl);

        auto *bar = new QProgressBar(bubble);
        bar->setObjectName(QStringLiteral("chatProgress"));
        bar->setRange(0, 100);
        bar->setValue(0);
        bar->setTextVisible(false);
        bar->setFixedHeight(5);
        bar->setVisible(transferring);
        lay->addWidget(bar);

        auto *btnRow = new QHBoxLayout;
        btnRow->setSpacing(6);
        QPushButton *acceptBtn = nullptr;
        QPushButton *rejectBtn = nullptr;
        if (!msg.outgoing && pending) {
            acceptBtn = new QPushButton(QStringLiteral("接收"), bubble);
            acceptBtn->setObjectName(QStringLiteral("bubbleBtnPrimary"));
            acceptBtn->setFixedHeight(26);
            acceptBtn->setCursor(Qt::PointingHandCursor);
            acceptBtn->setFocusPolicy(Qt::NoFocus);
            rejectBtn = new QPushButton(QStringLiteral("拒绝"), bubble);
            rejectBtn->setObjectName(QStringLiteral("bubbleBtn"));
            rejectBtn->setFixedHeight(26);
            rejectBtn->setCursor(Qt::PointingHandCursor);
            rejectBtn->setFocusPolicy(Qt::NoFocus);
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

        auto *openBtn = new QPushButton(QStringLiteral("打开文件夹"), bubble);
        openBtn->setObjectName(QStringLiteral("bubbleBtn"));
        openBtn->setFixedHeight(26);
        openBtn->setCursor(Qt::PointingHandCursor);
        openBtn->setFocusPolicy(Qt::NoFocus);
        openBtn->setVisible(done && !msg.localPath.isEmpty());
        connect(openBtn, &QPushButton::clicked, this, [this, id = msg.id] {
            const auto it = m_bubbles.find(id);
            if (it != m_bubbles.end() && !it->localPath.isEmpty())
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(it->localPath).absolutePath()));
        });
        btnRow->addWidget(openBtn);
        btnRow->addStretch(1);
        auto *timeLbl = new QLabel(timeText, bubble);
        timeLbl->setObjectName(QStringLiteral("bubbleMeta"));
        btnRow->addWidget(timeLbl);
        lay->addLayout(btnRow);

        BubbleWidgets card;
        card.statusLabel = statusLbl;
        card.progress = bar;
        card.acceptBtn = acceptBtn;
        card.rejectBtn = rejectBtn;
        card.openBtn = openBtn;
        card.localPath = msg.localPath;
        m_bubbles.insert(msg.id, card);
    }

    if (msg.outgoing) {
        rowLay->addStretch(1);
        rowLay->addWidget(bubble);
    } else {
        rowLay->addWidget(bubble);
        rowLay->addStretch(1);
    }
    m_msgLayout->insertWidget(std::max(0, m_msgLayout->count() - 1), row);
    if (scroll)
        scrollToBottom();
}

void ChatPanel::onChatMessage(const ChatMessage &msg)
{
    // 对端不在下拉列表里（例如设备列表尚未刷新）时补一个条目，避免消息被藏起来
    if (!msg.peerIp.isEmpty() && m_peerCombo && m_peerCombo->findData(msg.peerIp) < 0) {
        QSignalBlocker block(m_peerCombo);
        if (m_peerCombo->count() == 1 && m_peerCombo->currentData().toString().isEmpty())
            m_peerCombo->clear();
        const QString host = msg.peerHost.isEmpty() ? msg.peerIp : msg.peerHost;
        const QString base = QStringLiteral("%1 · 直连").arg(host);
        const QString label = m_peerUnread.contains(msg.peerIp) ? QStringLiteral("● ") + base : base;
        m_peerCombo->addItem(label, msg.peerIp);
        m_peerCombo->setItemData(m_peerCombo->count() - 1, base, Qt::UserRole + 1);
    }

    const bool visible = isVisible();
    const bool isCurrent = !msg.peerIp.isEmpty() && msg.peerIp == currentPeerIp();
    if (isCurrent && visible)
        appendMessageWidget(msg, true);
    else if (!msg.outgoing) {
        markPeerUnread(msg.peerIp);
        if (isCurrent)
            m_pendingReload = true;
    }

    if (msg.kind == ChatMessage::Kind::FileOffer && !msg.outgoing)
        emit attentionRequested();
}

void ChatPanel::markPeerUnread(const QString &peerIp)
{
    if (peerIp.isEmpty())
        return;
    m_peerUnread.insert(peerIp);
    refreshPeerLabels();
    setUnread(true);
}

void ChatPanel::clearPeerUnread(const QString &peerIp)
{
    if (peerIp.isEmpty() || !m_peerUnread.remove(peerIp))
        return;
    refreshPeerLabels();
    if (m_peerUnread.isEmpty())
        setUnread(false);
}

void ChatPanel::setUnread(bool unread)
{
    if (m_hasUnread == unread)
        return;
    m_hasUnread = unread;
    emit unreadChanged(unread);
}

void ChatPanel::clearUnread()
{
    m_peerUnread.clear();
    refreshPeerLabels();
    setUnread(false);
}

void ChatPanel::focusInput()
{
    if (m_input && m_input->isEnabled()) {
        m_input->setFocus(Qt::OtherFocusReason);
        m_input->moveCursor(QTextCursor::End);
    }
}

QString ChatPanel::currentPeerIp() const
{
    return m_peerCombo ? m_peerCombo->currentData().toString() : QString();
}

QString ChatPanel::currentPeerHost() const
{
    const QString ip = currentPeerIp();
    for (const Device &d : m_devices) {
        if (d.ip == ip)
            return d.host;
    }
    return ip;
}

void ChatPanel::selectPeerByIp(const QString &ip)
{
    if (!m_peerCombo || ip.isEmpty())
        return;
    const int idx = m_peerCombo->findData(ip);
    if (idx >= 0)
        m_peerCombo->setCurrentIndex(idx);
}

void ChatPanel::sendQuickImage(const QByteArray &pngData, const QString &name)
{
    const QString ip = currentPeerIp();
    if (ip.isEmpty() || !m_chat) {
        showNotice(QStringLiteral("暂无在线设备，无法发送图片"));
        return;
    }
    if (pairKey().isEmpty()) {
        showNotice(QStringLiteral("尚未登录，无法发送图片"));
        return;
    }
    m_chat->sendImageData(ip, currentPeerHost(), pngData, name);
}

void ChatPanel::sendLocalPaths(const QStringList &paths)
{
    const QString ip = currentPeerIp();
    if (ip.isEmpty() || !m_chat) {
        showNotice(QStringLiteral("暂无在线设备，无法发送文件"));
        return;
    }
    if (pairKey().isEmpty()) {
        showNotice(QStringLiteral("尚未登录，无法发送文件"));
        return;
    }
    const QString host = currentPeerHost();
    int sent = 0;
    for (const QString &p : paths) {
        const QFileInfo fi(p);
        if (!fi.exists() || !fi.isFile())
            continue;
        if (isImageFile(p) && fi.size() <= PeerChat::kAutoImageLimitBytes)
            m_chat->sendImage(ip, host, p);
        else
            m_chat->sendFileOffer(ip, host, p);
        ++sent;
    }
    if (sent == 0)
        showNotice(QStringLiteral("未找到可发送的文件"));
}

void ChatPanel::sendCurrentText()
{
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty())
        return;
    const QString ip = currentPeerIp();
    if (ip.isEmpty() || !m_chat) {
        showNotice(QStringLiteral("暂无在线设备，消息未发送"));
        return;
    }
    m_input->clear();
    m_chat->sendText(ip, currentPeerHost(), text);
}

void ChatPanel::pickImages()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择图片"), QString(),
        QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp *.bmp *.gif)"));
    if (!files.isEmpty())
        sendLocalPaths(files);
}

void ChatPanel::pickFiles()
{
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("选择要发送的文件"));
    if (!files.isEmpty())
        sendLocalPaths(files);
}

void ChatPanel::updateComposerState()
{
    if (!m_input || !m_sendBtn || !m_plusBtn)
        return;
    const bool hasPeer = !currentPeerIp().isEmpty();
    m_input->setEnabled(hasPeer);
    m_plusBtn->setEnabled(hasPeer);
    m_sendBtn->setEnabled(hasPeer && !m_input->toPlainText().trimmed().isEmpty());
    m_input->setPlaceholderText(hasPeer
        ? QStringLiteral("输入消息，Enter 发送，Shift+Enter 换行")
        : QStringLiteral("暂无在线设备可发送"));
}

void ChatPanel::adjustInputHeight()
{
    if (!m_input)
        return;
    const int docH = int(m_input->document()->size().height());
    m_input->setFixedHeight(std::clamp(docH + 12, 34, 92));
}

void ChatPanel::scrollToLatest()
{
    scrollToBottom();
}

void ChatPanel::scrollToBottom()
{
    QTimer::singleShot(0, this, [this] {
        if (m_scroll && m_scroll->verticalScrollBar())
            m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
    });
}

void ChatPanel::setDropActive(bool active)
{
    if (m_dropActive == active || !m_inputCard)
        return;
    m_dropActive = active;
    m_inputCard->setProperty("dropActive", active);
    if (QStyle *st = m_inputCard->style()) {
        st->unpolish(m_inputCard);
        st->polish(m_inputCard);
    }
    m_inputCard->update();
}

void ChatPanel::handleDropEvent(QDropEvent *e)
{
    setDropActive(false);
    const QMimeData *mime = e->mimeData();
    if (!mime)
        return;
    const QStringList paths = mimeLocalFiles(mime);
    if (!paths.isEmpty()) {
        e->acceptProposedAction();
        sendLocalPaths(paths);
        return;
    }
    if (mime->hasImage()) {
        const QImage img = qvariant_cast<QImage>(mime->imageData());
        if (!img.isNull()) {
            e->acceptProposedAction();
            QByteArray buf;
            QBuffer b(&buf);
            b.open(QIODevice::WriteOnly);
            img.save(&b, "PNG");
            sendQuickImage(buf, QStringLiteral("drop_%1.png")
                                    .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
        }
    }
}

void ChatPanel::showNotice(const QString &text)
{
    if (!m_msgLayout || !m_listWrap)
        return;
    auto *row = new QWidget(m_listWrap);
    row->setObjectName(QStringLiteral("chatNoticeRow"));
    auto *lay = new QHBoxLayout(row);
    lay->setContentsMargins(0, 2, 0, 0);
    lay->setSpacing(0);
    auto *note = new QLabel(text, row);
    note->setObjectName(QStringLiteral("chatDateSep"));
    note->setAlignment(Qt::AlignCenter);
    note->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    lay->addStretch(1);
    lay->addWidget(note);
    lay->addStretch(1);
    m_msgLayout->insertWidget(std::max(0, m_msgLayout->count() - 1), row);
    scrollToBottom();
    QTimer::singleShot(2600, row, [row] { row->deleteLater(); });
}

void ChatPanel::rebuildStyles()
{
    const ChatPalette c = paletteFor(ThemeManager::instance().isDark());
    setStyleSheet(buildPanelQss(c));
    if (m_input) {
        QPalette pal = m_input->palette();
        pal.setColor(QPalette::PlaceholderText, QColor(c.muted));
        m_input->setPalette(pal);
    }
    if (m_peerCombo) {
        auto *combo = static_cast<PeerCombo *>(m_peerCombo);
        combo->arrowColor = [color = QColor(c.muted)] { return color; };
        combo->update();
    }
}

bool ChatPanel::eventFilter(QObject *obj, QEvent *ev)
{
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
            const QStringList paths = mimeLocalFiles(mime);
            if (!paths.isEmpty()) {
                sendLocalPaths(paths);
                return true;
            }
        }
    }

    if (m_scroll && (obj == m_scroll->viewport() || obj == m_listWrap)) {
        switch (ev->type()) {
        case QEvent::DragEnter: {
            auto *de = static_cast<QDragEnterEvent *>(ev);
            const QMimeData *mime = de->mimeData();
            if (mime && (!mimeLocalFiles(mime).isEmpty() || mime->hasImage())) {
                de->acceptProposedAction();
                setDropActive(true);
                return true;
            }
            break;
        }
        case QEvent::DragMove: {
            auto *de = static_cast<QDragMoveEvent *>(ev);
            const QMimeData *mime = de->mimeData();
            if (mime && (!mimeLocalFiles(mime).isEmpty() || mime->hasImage())) {
                de->acceptProposedAction();
                return true;
            }
            break;
        }
        case QEvent::DragLeave:
            setDropActive(false);
            break;
        case QEvent::Drop:
            handleDropEvent(static_cast<QDropEvent *>(ev));
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

void ChatPanel::dragEnterEvent(QDragEnterEvent *e)
{
    const QMimeData *mime = e->mimeData();
    if (mime && (!mimeLocalFiles(mime).isEmpty() || mime->hasImage())) {
        e->acceptProposedAction();
        setDropActive(true);
    }
}

void ChatPanel::dragMoveEvent(QDragMoveEvent *e)
{
    const QMimeData *mime = e->mimeData();
    if (mime && (!mimeLocalFiles(mime).isEmpty() || mime->hasImage()))
        e->acceptProposedAction();
}

void ChatPanel::dragLeaveEvent(QDragLeaveEvent *e)
{
    Q_UNUSED(e);
    setDropActive(false);
}

void ChatPanel::dropEvent(QDropEvent *e)
{
    handleDropEvent(e);
}

void ChatPanel::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    const QString ip = currentPeerIp();
    if (!ip.isEmpty())
        clearPeerUnread(ip);
    if (m_pendingReload) {
        m_pendingReload = false;
        // 延后到本轮 messageAdded 处理完（PeerChat 随后才落盘），再按记录重建列表
        QTimer::singleShot(0, this, [this] {
            if (isVisible())
                rebuildMessageList();
        });
    } else {
        // 面板隐藏期间布局没有真正生效，展开后需要等一轮事件循环再定位到最新消息
        scrollToBottom();
    }
}
