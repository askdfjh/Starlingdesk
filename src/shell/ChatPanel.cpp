#include "ChatPanel.h"

#include "Icons.h"
#include "ThemeManager.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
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
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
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
    QString panelBorder;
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
    QString bubbleOutText;
    QString bubbleOutMeta;
    QString inputBg;
    QString inputBorder;
    QString inputFocusBorder;
    QString dateBg;
    QString dateText;
    QString progressBg;
    QString scrollHandle;
    QString error;
    QString online;
    QString dropTint;
};

ChatPalette paletteFor(bool dark)
{
    if (dark) {
        return {
            QStringLiteral("#171a21"), // bg
            QStringLiteral("#2c3240"), // panelBorder
            QStringLiteral("#232833"), // elevated
            QStringLiteral("#2c3342"), // elevatedHover
            QStringLiteral("#2f3543"), // border
            QStringLiteral("#424b5e"), // borderHover
            QStringLiteral("#e8eaf0"), // text
            QStringLiteral("#8c94a6"), // muted
            QStringLiteral("#3b76ff"), // accent
            QStringLiteral("#5b8cff"), // accentHover
            QStringLiteral("#8fb2ff"), // accentText
            QStringLiteral("rgba(59, 118, 255, 0.18)"), // accentSoft
            QStringLiteral("#212631"), // bubbleInBg
            QStringLiteral("#323949"), // bubbleInBorder
            QStringLiteral("#2f6bff"), // bubbleOutBg
            QStringLiteral("#4a80ff"), // bubbleOutBorder
            QStringLiteral("#ffffff"), // bubbleOutText
            QStringLiteral("rgba(255, 255, 255, 0.72)"), // bubbleOutMeta
            QStringLiteral("#1c2028"), // inputBg
            QStringLiteral("#2d3341"), // inputBorder
            QStringLiteral("#5b8cff"), // inputFocusBorder
            QStringLiteral("#232834"), // dateBg
            QStringLiteral("#8c94a6"), // dateText
            QStringLiteral("#323949"), // progressBg
            QStringLiteral("rgba(140, 148, 166, 0.36)"), // scrollHandle
            QStringLiteral("#f87171"), // error
            QStringLiteral("#34d399"), // online
            QStringLiteral("rgba(59, 118, 255, 0.16)"), // dropTint
        };
    }
    return {
        QStringLiteral("#ffffff"),
        QStringLiteral("#dce1ec"),
        QStringLiteral("#f3f5f9"),
        QStringLiteral("#e8ecf4"),
        QStringLiteral("#e1e5ee"),
        QStringLiteral("#c6cddc"),
        QStringLiteral("#151922"),
        QStringLiteral("#687082"),
        QStringLiteral("#2563eb"),
        QStringLiteral("#1d4ed8"),
        QStringLiteral("#2563eb"),
        QStringLiteral("rgba(37, 99, 235, 0.10)"),
        QStringLiteral("#f3f5fa"),
        QStringLiteral("#e4e8f1"),
        QStringLiteral("#2563eb"),
        QStringLiteral("#2563eb"),
        QStringLiteral("#ffffff"),
        QStringLiteral("rgba(255, 255, 255, 0.76)"),
        QStringLiteral("#f7f8fb"),
        QStringLiteral("#e3e7f0"),
        QStringLiteral("#2563eb"),
        QStringLiteral("#eef0f6"),
        QStringLiteral("#687082"),
        QStringLiteral("#dfe3ec"),
        QStringLiteral("rgba(104, 112, 130, 0.32)"),
        QStringLiteral("#dc2626"),
        QStringLiteral("#059669"),
        QStringLiteral("rgba(37, 99, 235, 0.10)"),
    };
}

QString buildPanelQss(const ChatPalette &c)
{
    QString qss = QString::fromUtf8(R"QSS(
#chatPanel {
    background-color: @bg@;
    border: 1px solid @panelBorder@;
    border-radius: 16px;
}
QWidget#chatHeader, QWidget#chatRow, QWidget#chatList, QWidget#chatNoticeRow,
QWidget#chatEmpty, QWidget#chatEmptyInner {
    background: transparent;
}
QWidget#qt_scrollarea_viewport { background: transparent; }
QLabel#chatTitle {
    color: @text@;
    font-size: 14px;
    font-weight: 700;
}
QComboBox#chatPeer {
    background-color: @elevated@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 9px;
    padding: 0 28px 0 11px;
    font-size: 12px;
    min-height: 28px;
}
QComboBox#chatPeer:hover { border-color: @borderHover@; }
QComboBox#chatPeer:focus { border-color: @accent@; }
QComboBox#chatPeer::drop-down { border: none; width: 0px; }
QComboBox#chatPeer::down-arrow { image: none; width: 0px; height: 0px; }
QComboBox#chatPeer QAbstractItemView {
    background-color: @bg@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 8px;
    outline: none;
    padding: 4px;
    selection-background-color: @accentSoft@;
    selection-color: @accentText@;
}
QPushButton#chatCloseBtn {
    background: transparent;
    border: none;
    color: @muted@;
    font-size: 18px;
    border-radius: 9px;
    padding: 0 0 2px 0;
}
QPushButton#chatCloseBtn:hover {
    background-color: @elevatedHover@;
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
QLabel#chatEmptyTitle {
    color: @text@;
    font-size: 14px;
    font-weight: 600;
}
QLabel#chatEmptySub {
    color: @muted@;
    font-size: 12px;
}
QLabel#chatDateSep {
    background-color: @dateBg@;
    color: @dateText@;
    font-size: 11px;
    border-radius: 9px;
    padding: 2px 11px;
}
QFrame#bubbleIn {
    background-color: @bubbleInBg@;
    border: 1px solid @bubbleInBorder@;
    border-radius: 14px;
    border-top-left-radius: 5px;
}
QFrame#bubbleOut {
    background-color: @bubbleOutBg@;
    border: 1px solid @bubbleOutBorder@;
    border-radius: 14px;
    border-top-right-radius: 5px;
}
QLabel#bubbleText {
    color: @text@;
    font-size: 13px;
}
QLabel#bubbleMeta {
    color: @muted@;
    font-size: 10px;
}
QFrame#bubbleOut QLabel#bubbleText { color: @bubbleOutText@; }
QFrame#bubbleOut QLabel#bubbleMeta { color: @bubbleOutMeta@; }
QLabel#bubbleMeta[tone="error"] { color: @error@; }
QFrame#bubbleOut QLabel#bubbleMeta[tone="error"] { color: #ffe0e0; }
QLabel#bubbleMeta[tone="online"] { color: @online@; }
QFrame#bubbleOut QLabel#bubbleMeta[tone="online"] { color: @bubbleOutText@; }
QLabel#bubbleMeta[tone="muted"] { color: @muted@; }
QFrame#bubbleOut QLabel#bubbleMeta[tone="muted"] { color: @bubbleOutMeta@; }
QPushButton#chatLinkBtn {
    background: transparent;
    border: none;
    color: @accentText@;
    font-size: 11px;
    padding: 0 3px;
}
QPushButton#chatLinkBtn:hover { color: @accentHover@; }
QFrame#bubbleOut QPushButton#chatLinkBtn { color: @bubbleOutMeta@; }
QFrame#bubbleOut QPushButton#chatLinkBtn:hover { color: @bubbleOutText@; }
QProgressBar#chatProgress {
    background-color: @progressBg@;
    border: none;
    border-radius: 2px;
}
QProgressBar#chatProgress::chunk {
    background-color: @accent@;
    border-radius: 2px;
}
QFrame#bubbleOut QProgressBar#chatProgress {
    background-color: rgba(255, 255, 255, 0.25);
}
QFrame#bubbleOut QProgressBar#chatProgress::chunk {
    background-color: #ffffff;
}
QPushButton#bubbleBtnPrimary {
    background-color: @accent@;
    color: #ffffff;
    border: none;
    border-radius: 8px;
    padding: 0 14px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#bubbleBtnPrimary:hover { background-color: @accentHover@; }
QPushButton#bubbleBtn {
    background-color: @elevated@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 8px;
    padding: 0 11px;
    font-size: 12px;
}
QPushButton#bubbleBtn:hover { border-color: @borderHover@; background-color: @elevatedHover@; }
QFrame#bubbleOut QPushButton#bubbleBtn {
    background-color: rgba(255, 255, 255, 0.14);
    color: #ffffff;
    border: 1px solid rgba(255, 255, 255, 0.30);
}
QFrame#bubbleOut QPushButton#bubbleBtn:hover {
    background-color: rgba(255, 255, 255, 0.24);
    border-color: rgba(255, 255, 255, 0.50);
}
QFrame#chatInputCard {
    background-color: @inputBg@;
    border: 1px solid @inputBorder@;
    border-radius: 14px;
}
QFrame#chatInputCard[focused="true"] {
    border: 1px solid @inputFocusBorder@;
}
QFrame#chatInputCard[dropActive="true"] {
    border: 1px dashed @accent@;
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
    border-radius: 16px;
    padding: 0;
}
QToolButton#chatPlusBtn:hover {
    background-color: @accentSoft@;
    border-color: @accent@;
}
QToolButton#chatPlusBtn:pressed {
    background-color: @accentSoft@;
}
QToolButton#chatPlusBtn:disabled {
    background-color: @elevated@;
    border-color: @border@;
}
QToolButton#chatPlusBtn::menu-indicator { width: 0; height: 0; image: none; }
QPushButton#chatSendBtn {
    background-color: @accent@;
    color: #ffffff;
    border: none;
    border-radius: 9px;
    padding: 0 18px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#chatSendBtn:hover { background-color: @accentHover@; }
QPushButton#chatSendBtn:disabled {
    background-color: @elevatedHover@;
    color: @muted@;
}
QWidget#chatDropOverlay {
    background-color: @dropTint@;
    border: 2px dashed @accent@;
    border-radius: 16px;
}
QLabel#chatDropLabel {
    background-color: @bg@;
    color: @accentText@;
    border: 1px solid @accent@;
    border-radius: 16px;
    padding: 7px 18px;
    font-size: 13px;
    font-weight: 600;
}
)QSS");

    auto sub = [&qss](const char *key, const QString &val) {
        qss.replace(QString::fromLatin1(key), val);
    };
    sub("@bg@", c.bg);
    sub("@panelBorder@", c.panelBorder);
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
    sub("@bubbleOutText@", c.bubbleOutText);
    sub("@bubbleOutMeta@", c.bubbleOutMeta);
    sub("@inputBg@", c.inputBg);
    sub("@inputBorder@", c.inputBorder);
    sub("@inputFocusBorder@", c.inputFocusBorder);
    sub("@dateBg@", c.dateBg);
    sub("@dateText@", c.dateText);
    sub("@progressBg@", c.progressBg);
    sub("@scrollHandle@", c.scrollHandle);
    sub("@error@", c.error);
    sub("@online@", c.online);
    sub("@dropTint@", c.dropTint);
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

QImage mimeImage(const QMimeData *mime)
{
    if (!mime || !mime->hasImage())
        return {};
    const QVariant data = mime->imageData();
    QImage img = qvariant_cast<QImage>(data);
    if (img.isNull()) {
        const QPixmap pm = qvariant_cast<QPixmap>(data);
        if (!pm.isNull())
            img = pm.toImage();
    }
    return img;
}

QImage loadImageOriented(const QString &path, int maxEdge = 0)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (maxEdge > 0) {
        const QSize sz = reader.size();
        if (sz.isValid() && (sz.width() > maxEdge || sz.height() > maxEdge))
            reader.setScaledSize(sz.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio));
    }
    return reader.read();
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

// 输入框：默认 QPlainTextEdit 会把拖入的文件当成路径文本插入，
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
        const QImage img = mimeImage(mime);
        if (!img.isNull()) {
            e->acceptProposedAction();
            if (imageDropped)
                imageDropped(img);
            return;
        }
        QPlainTextEdit::dropEvent(e);
    }
};

// 圆角图片预览块：点击打开大图预览，悬停给出“点击查看”提示
class ImageBubble : public QWidget {
public:
    ImageBubble(const QImage &image, QWidget *parent)
        : QWidget(parent)
        , m_image(image)
    {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        const QSize maxSize(238, 178);
        QSize sz = image.size();
        if (!sz.isValid() || sz.isEmpty())
            sz = QSize(120, 80);
        sz.scale(maxSize, Qt::KeepAspectRatio);
        if (sz.width() < 72)
            sz.setWidth(72);
        if (sz.height() < 54)
            sz.setHeight(54);
        setFixedSize(sz);
    }

    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        p.save();
        p.setClipPath(clip);
        p.drawImage(rect(), m_image);
        if (m_hover) {
            p.fillRect(rect(), QColor(0, 0, 0, 86));
            QFont f = font();
            f.setPixelSize(12);
            f.setBold(true);
            p.setFont(f);
            p.setPen(Qt::white);
            p.drawText(rect(), Qt::AlignCenter, QStringLiteral("点击查看"));
        }
        p.restore();
    }

    void enterEvent(QEnterEvent *e) override
    {
        m_hover = true;
        update();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent *e) override
    {
        m_hover = false;
        update();
        QWidget::leaveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && onClicked)
            onClicked();
        QWidget::mouseReleaseEvent(e);
    }

private:
    QImage m_image;
    bool m_hover = false;
};

// 文件图标：圆角方块里画一张带折角的文档
class FileGlyph : public QWidget {
public:
    FileGlyph(const QColor &accent, const QColor &soft, QWidget *parent)
        : QWidget(parent)
        , m_accent(accent)
        , m_soft(soft)
    {
        setFixedSize(38, 38);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(m_soft);
        p.drawRoundedRect(QRectF(0.5, 0.5, 37, 37), 10, 10);
        QPen pen(m_accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        QPainterPath doc;
        doc.moveTo(13.0, 9.5);
        doc.lineTo(20.5, 9.5);
        doc.lineTo(25.5, 14.5);
        doc.lineTo(25.5, 28.5);
        doc.lineTo(13.0, 28.5);
        doc.closeSubpath();
        p.drawPath(doc);
        p.drawLine(QPointF(20.5, 9.5), QPointF(20.5, 14.5));
        p.drawLine(QPointF(20.5, 14.5), QPointF(25.5, 14.5));
        p.drawLine(QPointF(16.0, 19.5), QPointF(22.5, 19.5));
        p.drawLine(QPointF(16.0, 23.0), QPointF(22.5, 23.0));
    }

private:
    QColor m_accent;
    QColor m_soft;
};

// 图片大图预览对话框：深色背景，Esc 关闭，底部提供 打开 / 复制 / 关闭
class ImagePreviewDialog : public QDialog {
public:
    ImagePreviewDialog(const QString &path, const QImage &image, QWidget *parent)
        : QDialog(parent)
        , m_path(path)
        , m_image(image)
    {
        setWindowTitle(QStringLiteral("图片预览 · %1").arg(QFileInfo(path).fileName()));
        setAttribute(Qt::WA_DeleteOnClose, true);
        setStyleSheet(QStringLiteral(
            "QDialog { background-color: #101319; }"
            "QPushButton { background-color: #222836; color: #e7eaf0; border: 1px solid #343c4d;"
            "  border-radius: 8px; padding: 0 16px; font-size: 12px; }"
            "QPushButton:hover { background-color: #2c3445; border-color: #465169; }"
            "QPushButton#previewPrimary { background-color: #2563eb; border-color: #2563eb; color: #ffffff; font-weight: 600; }"
            "QPushButton#previewPrimary:hover { background-color: #1d4ed8; }"));

        QScreen *scr = QGuiApplication::screenAt(QCursor::pos());
        if (!scr)
            scr = QGuiApplication::primaryScreen();
        const QSize avail = scr ? scr->availableGeometry().size() : QSize(1280, 800);
        const QSize maxImg(qMax(240, int(avail.width() * 0.78)), qMax(180, int(avail.height() * 0.74)));
        QSize shown = image.size();
        if (shown.width() > maxImg.width() || shown.height() > maxImg.height())
            shown.scale(maxImg, Qt::KeepAspectRatio);
        else if (shown.width() < 200 && shown.height() < 200)
            shown = shown * 2;

        auto *lay = new QVBoxLayout(this);
        lay->setContentsMargins(16, 16, 16, 14);
        lay->setSpacing(12);

        auto *imgLbl = new QLabel(this);
        imgLbl->setAlignment(Qt::AlignCenter);
        imgLbl->setPixmap(QPixmap::fromImage(image).scaled(shown, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        imgLbl->setFixedSize(shown);
        lay->addWidget(imgLbl, 0, Qt::AlignCenter);

        auto *bar = new QHBoxLayout;
        bar->setSpacing(8);
        auto *nameLbl = new QLabel(QFileInfo(path).fileName(), this);
        nameLbl->setStyleSheet(QStringLiteral("color:#8d95a6; font-size:12px;"));
        nameLbl->setMaximumWidth(qMax(160, shown.width() - 230));
        bar->addWidget(nameLbl);
        bar->addStretch(1);
        auto makeBtn = [this, bar](const QString &text, const QString &name, bool primary) {
            auto *b = new QPushButton(text, this);
            if (!name.isEmpty())
                b->setObjectName(name);
            b->setFixedHeight(32);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::NoFocus);
            bar->addWidget(b);
            return b;
        };
        QPushButton *openBtn = makeBtn(QStringLiteral("用默认程序打开"), QString(), true);
        QPushButton *copyBtn = makeBtn(QStringLiteral("复制图片"), QString(), false);
        QPushButton *closeBtn = makeBtn(QStringLiteral("关闭"), QString(), false);
        connect(openBtn, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(m_path));
        });
        connect(copyBtn, &QPushButton::clicked, this, [this, copyBtn] {
            QGuiApplication::clipboard()->setImage(m_image);
            copyBtn->setText(QStringLiteral("已复制"));
        });
        connect(closeBtn, &QPushButton::clicked, this, &QDialog::close);
        lay->addLayout(bar);

        resize(shown.width() + 32, shown.height() + 32 + 46);
    }

protected:
    void keyPressEvent(QKeyEvent *e) override
    {
        if (e->key() == Qt::Key_Escape) {
            close();
            return;
        }
        QDialog::keyPressEvent(e);
    }

private:
    QString m_path;
    QImage m_image;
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
    hLay->setContentsMargins(14, 10, 10, 9);
    hLay->setSpacing(8);

    m_title = new QLabel(QStringLiteral("互传"), header);
    m_title->setObjectName(QStringLiteral("chatTitle"));
    hLay->addWidget(m_title);

    m_peerCombo = new PeerCombo(header);
    m_peerCombo->setObjectName(QStringLiteral("chatPeer"));
    m_peerCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_peerCombo->setFixedHeight(30);
    m_peerCombo->setCursor(Qt::PointingHandCursor);
    m_peerCombo->setFocusPolicy(Qt::NoFocus);
    m_peerCombo->setToolTip(QStringLiteral("选择要发送到的设备"));
    hLay->addWidget(m_peerCombo, 1);
    connect(m_peerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { onPeerChanged(); });

    m_closeBtn = new QPushButton(QStringLiteral("×"), header);
    m_closeBtn->setObjectName(QStringLiteral("chatCloseBtn"));
    m_closeBtn->setFixedSize(28, 28);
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
    m_scroll->setFocusPolicy(Qt::NoFocus);

    m_listWrap = new QWidget;
    m_listWrap->setObjectName(QStringLiteral("chatList"));
    m_msgLayout = new QVBoxLayout(m_listWrap);
    m_msgLayout->setContentsMargins(12, 12, 12, 12);
    m_msgLayout->setSpacing(9);

    // 空状态：图标 + 标题 + 提示
    m_emptyHint = new QWidget(m_listWrap);
    m_emptyHint->setObjectName(QStringLiteral("chatEmpty"));
    auto *emptyOuter = new QVBoxLayout(m_emptyHint);
    emptyOuter->setContentsMargins(0, 0, 0, 0);
    emptyOuter->addStretch(1);
    auto *emptyIcon = new QLabel(m_emptyHint);
    emptyIcon->setObjectName(QStringLiteral("chatEmptyIcon"));
    emptyIcon->setAlignment(Qt::AlignCenter);
    emptyIcon->setPixmap(Icons::render(54, QColor(QStringLiteral("#7aa3ff")), [](QPainter &p, qreal) {
        QPainterPath path;
        path.addRoundedRect(QRectF(9, 11, 36, 26), 9, 9);
        p.drawPath(path);
        p.drawLine(QPointF(18, 37), QPointF(14, 45));
        p.drawLine(QPointF(14, 45), QPointF(25, 37.5));
        p.drawLine(QPointF(17, 21), QPointF(37, 21));
        p.drawLine(QPointF(17, 27), QPointF(31, 27));
    }).pixmap(54, 54));
    emptyOuter->addWidget(emptyIcon, 0, Qt::AlignHCenter);
    emptyOuter->addSpacing(6);
    m_emptyTitle = new QLabel(QStringLiteral("开始互传"), m_emptyHint);
    m_emptyTitle->setObjectName(QStringLiteral("chatEmptyTitle"));
    m_emptyTitle->setAlignment(Qt::AlignCenter);
    emptyOuter->addWidget(m_emptyTitle);
    m_emptySub = new QLabel(QStringLiteral("拖入图片或文件即可直接发送\n也可以按 Ctrl+V 粘贴截图"), m_emptyHint);
    m_emptySub->setObjectName(QStringLiteral("chatEmptySub"));
    m_emptySub->setAlignment(Qt::AlignCenter);
    m_emptySub->setWordWrap(true);
    emptyOuter->addWidget(m_emptySub);
    emptyOuter->addSpacing(24);
    emptyOuter->addStretch(1);
    m_msgLayout->addWidget(m_emptyHint);
    m_msgLayout->addStretch(1);
    m_scroll->setWidget(m_listWrap);
    root->addWidget(m_scroll, 1);

    // ── 底部：输入卡片（输入框 + 一行工具：[+] ... [发送]）─────────
    auto *footer = new QWidget(this);
    auto *fLay = new QVBoxLayout(footer);
    fLay->setContentsMargins(12, 6, 12, 12);
    fLay->setSpacing(0);

    m_inputCard = new QFrame(footer);
    m_inputCard->setObjectName(QStringLiteral("chatInputCard"));
    auto *cardLay = new QVBoxLayout(m_inputCard);
    cardLay->setContentsMargins(12, 8, 10, 8);
    cardLay->setSpacing(4);

    auto *edit = new ChatTextEdit(m_inputCard);
    edit->setObjectName(QStringLiteral("chatInput"));
    edit->setFrameShape(QFrame::NoFrame);
    edit->setPlaceholderText(QStringLiteral("输入消息，Enter 发送，Shift+Enter 换行"));
    edit->document()->setDocumentMargin(3);
    edit->setFixedHeight(38);
    edit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->installEventFilter(this);
    edit->viewport()->installEventFilter(this);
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
    toolRow->setSpacing(8);

    m_plusBtn = new QToolButton(m_inputCard);
    m_plusBtn->setObjectName(QStringLiteral("chatPlusBtn"));
    m_plusBtn->setFixedSize(32, 32);
    m_plusBtn->setIconSize(QSize(16, 16));
    m_plusBtn->setCursor(Qt::PointingHandCursor);
    m_plusBtn->setFocusPolicy(Qt::NoFocus);
    m_plusBtn->setToolTip(QStringLiteral("发送图片或文件（也可以直接拖入聊天框）"));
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
    m_sendBtn->setFixedHeight(32);
    m_sendBtn->setMinimumWidth(68);
    m_sendBtn->setCursor(Qt::PointingHandCursor);
    m_sendBtn->setFocusPolicy(Qt::NoFocus);
    m_sendBtn->setToolTip(QStringLiteral("发送消息（Enter）"));
    connect(m_sendBtn, &QPushButton::clicked, this, &ChatPanel::sendCurrentText);
    toolRow->addWidget(m_sendBtn);
    cardLay->addLayout(toolRow);

    fLay->addWidget(m_inputCard);
    root->addWidget(footer);

    // 拖拽悬停遮罩：铺满整个面板，透明鼠标事件不打断 drop 流程
    m_dropOverlay = new QWidget(this);
    m_dropOverlay->setObjectName(QStringLiteral("chatDropOverlay"));
    m_dropOverlay->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_dropOverlay->setAttribute(Qt::WA_StyledBackground, true);
    auto *ovLay = new QVBoxLayout(m_dropOverlay);
    ovLay->setContentsMargins(0, 0, 0, 0);
    ovLay->addStretch(1);
    auto *dropLbl = new QLabel(QStringLiteral("松开即可发送"), m_dropOverlay);
    dropLbl->setObjectName(QStringLiteral("chatDropLabel"));
    dropLbl->setAlignment(Qt::AlignCenter);
    dropLbl->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    ovLay->addWidget(dropLbl, 0, Qt::AlignHCenter);
    ovLay->addStretch(1);
    m_dropOverlay->hide();

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &ChatPanel::rebuildStyles);
    rebuildStyles();
    updateComposerState();

    // 整个应用范围内监听拖拽，确保拖到聊天框任意位置（标题、空白区、图片、输入框）都能直接发送
    qApp->installEventFilter(this);
}

ChatPanel::~ChatPanel()
{
    if (qApp)
        qApp->removeEventFilter(this);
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
    const QString selfIp = m_chat ? m_chat->selfIp() : QString();
    {
        QSignalBlocker block(m_peerCombo);
        m_peerCombo->clear();
        for (const Device &d : m_devices) {
            if (!d.online || d.ip.isEmpty() || d.ip == selfIp)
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
        if (m_emptyTitle) {
            m_emptyTitle->setText(hasPeer ? QStringLiteral("开始互传") : QStringLiteral("暂无在线设备"));
        }
        if (m_emptySub) {
            m_emptySub->setText(hasPeer
                ? QStringLiteral("拖入图片或文件即可直接发送\n也可以按 Ctrl+V 粘贴截图，或输入文字开始聊天")
                : QStringLiteral("同一账号的其他设备上线后即可互传"));
        }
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
    lay->setContentsMargins(0, 4, 0, 2);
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
    bubble->setMaximumWidth(286);
    auto *lay = new QVBoxLayout(bubble);
    const bool media = msg.kind != ChatMessage::Kind::Text;
    lay->setContentsMargins(media ? 8 : 12, media ? 8 : 8, media ? 8 : 12, 7);
    lay->setSpacing(5);

    const QString timeText = dt.toString(QStringLiteral("HH:mm"));

    const bool dark = ThemeManager::instance().isDark();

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
        body->setMaximumWidth(256);
        lay->addWidget(body);

        auto *foot = new QHBoxLayout;
        foot->setContentsMargins(0, 0, 0, 0);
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
            card.localPath = msg.localPath;
            m_bubbles.insert(msg.id, card);
        }
        auto *copyBtn = makeLinkBtn(QStringLiteral("复制"), QStringLiteral("复制文字"));
        connect(copyBtn, &QPushButton::clicked, this, [this, text = msg.text] {
            QGuiApplication::clipboard()->setText(text);
            showNotice(QStringLiteral("已复制到剪贴板"));
        });
        foot->addWidget(copyBtn);
        lay->addLayout(foot);
    } else if (msg.kind == ChatMessage::Kind::Image) {
        const QImage img = msg.localPath.isEmpty() ? QImage() : loadImageOriented(msg.localPath, 1600);
        if (!img.isNull()) {
            auto *imgBubble = new ImageBubble(img, bubble);
            imgBubble->onClicked = [this, path = msg.localPath] { previewImage(path); };
            lay->addWidget(imgBubble);
        } else {
            auto *goneLbl = new QLabel(QStringLiteral("图片文件已不存在"), bubble);
            goneLbl->setObjectName(QStringLiteral("bubbleMeta"));
            lay->addWidget(goneLbl);
        }

        auto *foot = new QHBoxLayout;
        foot->setContentsMargins(2, 0, 2, 0);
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
            card.localPath = msg.localPath;
            m_bubbles.insert(msg.id, card);
        }
        if (!img.isNull()) {
            auto *copyImg = makeLinkBtn(QStringLiteral("复制"), QStringLiteral("复制图片"));
            connect(copyImg, &QPushButton::clicked, this, [this, path = msg.localPath] {
                const QImage copy = loadImageOriented(path);
                if (!copy.isNull()) {
                    QGuiApplication::clipboard()->setImage(copy);
                    showNotice(QStringLiteral("图片已复制到剪贴板"));
                } else {
                    showNotice(QStringLiteral("图片文件已不存在"));
                }
            });
            auto *openImg = makeLinkBtn(QStringLiteral("打开"), QStringLiteral("用默认程序打开图片"));
            connect(openImg, &QPushButton::clicked, this, [this, path = msg.localPath] {
                openLocalFile(path);
            });
            foot->addWidget(copyImg);
            foot->addWidget(openImg);
        }
        lay->addLayout(foot);
    } else if (msg.kind == ChatMessage::Kind::FileOffer) {
        const bool pending = msg.state == ChatMessage::TransferState::PendingConfirm;
        const bool transferring = msg.state == ChatMessage::TransferState::Transferring;
        const bool done = msg.state == ChatMessage::TransferState::Completed;
        const bool failed = msg.state == ChatMessage::TransferState::Failed
            || msg.state == ChatMessage::TransferState::Rejected;

        auto *fileRow = new QHBoxLayout;
        fileRow->setContentsMargins(0, 0, 0, 0);
        fileRow->setSpacing(9);
        const QColor glyphAccent = msg.outgoing ? QColor(255, 255, 255)
                                                      : (dark ? QColor(143, 178, 255) : QColor(37, 99, 235));
        const QColor glyphSoft = msg.outgoing ? QColor(255, 255, 255, 42)
                                               : (dark ? QColor(59, 118, 255, 48) : QColor(37, 99, 235, 28));
        auto *glyph = new FileGlyph(glyphAccent, glyphSoft, bubble);
        fileRow->addWidget(glyph, 0, Qt::AlignTop);
        auto *nameCol = new QVBoxLayout;
        nameCol->setContentsMargins(0, 0, 0, 0);
        nameCol->setSpacing(2);
        auto *nameLbl = new QLabel(msg.fileName.isEmpty() ? QStringLiteral("未命名文件") : msg.fileName, bubble);
        nameLbl->setObjectName(QStringLiteral("bubbleText"));
        nameLbl->setWordWrap(true);
        nameLbl->setTextFormat(Qt::PlainText);
        nameLbl->setMaximumWidth(178);
        nameCol->addWidget(nameLbl);
        auto *sizeLbl = new QLabel(PeerChat::formatSize(msg.fileSize), bubble);
        sizeLbl->setObjectName(QStringLiteral("bubbleMeta"));
        nameCol->addWidget(sizeLbl);
        fileRow->addLayout(nameCol, 1);
        lay->addLayout(fileRow);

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
        btnRow->setContentsMargins(0, 0, 0, 0);
        btnRow->setSpacing(6);
        QPushButton *acceptBtn = nullptr;
        QPushButton *rejectBtn = nullptr;
        if (!msg.outgoing && pending) {
            acceptBtn = new QPushButton(QStringLiteral("接收"), bubble);
            acceptBtn->setObjectName(QStringLiteral("bubbleBtnPrimary"));
            acceptBtn->setFixedHeight(27);
            acceptBtn->setCursor(Qt::PointingHandCursor);
            acceptBtn->setFocusPolicy(Qt::NoFocus);
            rejectBtn = new QPushButton(QStringLiteral("拒绝"), bubble);
            rejectBtn->setObjectName(QStringLiteral("bubbleBtn"));
            rejectBtn->setFixedHeight(27);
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
        openBtn->setFixedHeight(27);
        openBtn->setCursor(Qt::PointingHandCursor);
        openBtn->setFocusPolicy(Qt::NoFocus);
        openBtn->setVisible(done && !msg.localPath.isEmpty());
        connect(openBtn, &QPushButton::clicked, this, [this, id = msg.id, path = msg.localPath] {
            const auto it = m_bubbles.find(id);
            QString target = (it != m_bubbles.end() && !it->localPath.isEmpty()) ? it->localPath : path;
            if (!target.isEmpty())
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(target).absolutePath()));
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

    if ((msg.kind == ChatMessage::Kind::FileOffer && !msg.outgoing
         && msg.state == ChatMessage::TransferState::PendingConfirm))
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
            m_chat->sendFile(ip, host, p);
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
    m_input->setFixedHeight(std::clamp(docH + 16, 38, 104));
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
    if (m_dropOverlay) {
        if (active) {
            m_dropOverlay->setGeometry(rect());
            m_dropOverlay->show();
            m_dropOverlay->raise();
        } else {
            m_dropOverlay->hide();
        }
    }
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

void ChatPanel::updateInputFocus(bool focused)
{
    if (!m_inputCard)
        return;
    m_inputCard->setProperty("focused", focused);
    if (QStyle *st = m_inputCard->style()) {
        st->unpolish(m_inputCard);
        st->polish(m_inputCard);
    }
    m_inputCard->update();
}

bool ChatPanel::acceptDragPayload(const QMimeData *mime) const
{
    return mime && (!mimeLocalFiles(mime).isEmpty() || mime->hasImage());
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
    const QImage img = mimeImage(mime);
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

void ChatPanel::openLocalFile(const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        showNotice(QStringLiteral("文件已不存在"));
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        showNotice(QStringLiteral("无法调用系统默认程序打开"));
}

void ChatPanel::previewImage(const QString &path)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        showNotice(QStringLiteral("图片文件已不存在"));
        return;
    }
    const QImage img = loadImageOriented(path);
    if (img.isNull()) {
        showNotice(QStringLiteral("图片无法读取或已损坏"));
        return;
    }
    auto *dlg = new ImagePreviewDialog(path, img, window());
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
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
    QTimer::singleShot(3200, row, [row] { row->deleteLater(); });
}

void ChatPanel::rebuildStyles()
{
    const bool dark = ThemeManager::instance().isDark();
    const ChatPalette c = paletteFor(dark);
    setStyleSheet(buildPanelQss(c));
    if (m_input) {
        QPalette pal = m_input->palette();
        pal.setColor(QPalette::PlaceholderText, QColor(c.muted));
        pal.setColor(QPalette::Text, QColor(c.text));
        m_input->setPalette(pal);
    }
    if (m_peerCombo) {
        auto *combo = static_cast<PeerCombo *>(m_peerCombo);
        combo->arrowColor = [color = QColor(c.muted)] { return color; };
        combo->update();
    }
    if (m_plusBtn) {
        const QColor iconColor = dark ? QColor(QStringLiteral("#a9b2c4")) : QColor(QStringLiteral("#4d5565"));
        m_plusBtn->setIcon(Icons::render(16, iconColor, [](QPainter &p, qreal) {
            p.drawLine(QPointF(8.0, 2.8), QPointF(8.0, 13.2));
            p.drawLine(QPointF(2.8, 8.0), QPointF(13.2, 8.0));
        }));
    }
    if (auto *emptyIcon = findChild<QLabel *>(QStringLiteral("chatEmptyIcon"))) {
        emptyIcon->setPixmap(Icons::render(54, QColor(c.accentText), [](QPainter &p, qreal) {
            QPainterPath path;
            path.addRoundedRect(QRectF(9, 11, 36, 26), 9, 9);
            p.drawPath(path);
            p.drawLine(QPointF(18, 37), QPointF(14, 45));
            p.drawLine(QPointF(14, 45), QPointF(25, 37.5));
            p.drawLine(QPointF(17, 21), QPointF(37, 21));
            p.drawLine(QPointF(17, 27), QPointF(31, 27));
        }).pixmap(54, 54));
    }
}

bool ChatPanel::eventFilter(QObject *obj, QEvent *ev)
{
    if (obj == m_input) {
        if (ev->type() == QEvent::FocusIn) {
            updateInputFocus(true);
        } else if (ev->type() == QEvent::FocusOut) {
            updateInputFocus(false);
        } else if (ev->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(ev);
            if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
                && !(ke->modifiers() & Qt::ShiftModifier)) {
                sendCurrentText();
                return true;
            }
            if (ke->matches(QKeySequence::Paste)) {
                const QMimeData *mime = QGuiApplication::clipboard()->mimeData();
                const QImage img = mimeImage(mime);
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
                const QStringList paths = mimeLocalFiles(mime);
                if (!paths.isEmpty()) {
                    sendLocalPaths(paths);
                    return true;
                }
            }
        }
    }

    // 整面板拖拽：通过 qApp 全局事件过滤器接住拖到聊天框任意位置的拖放
    const QEvent::Type t = ev->type();
    if (isVisible() && (t == QEvent::DragEnter || t == QEvent::DragMove
                        || t == QEvent::DragLeave || t == QEvent::Drop)) {
        auto *w = qobject_cast<QWidget *>(obj);
        if (w && w->window() == window()) {
            const QRect panelGlobal(mapToGlobal(QPoint(0, 0)), size());
            if (t == QEvent::DragEnter || t == QEvent::DragMove || t == QEvent::Drop) {
                auto *de = static_cast<QDropEvent *>(ev);
                const QPoint globalPos = w->mapToGlobal(de->position().toPoint());
                if (panelGlobal.contains(globalPos) && acceptDragPayload(de->mimeData())) {
                    de->acceptProposedAction();
                    if (t == QEvent::Drop) {
                        handleDropEvent(de);
                    } else {
                        setDropActive(true);
                    }
                    return true;
                }
            } else if (t == QEvent::DragLeave) {
                if (!panelGlobal.contains(QCursor::pos()))
                    setDropActive(false);
            }
        }
    }
    return QWidget::eventFilter(obj, ev);
}

void ChatPanel::dragEnterEvent(QDragEnterEvent *e)
{
    if (acceptDragPayload(e->mimeData())) {
        e->acceptProposedAction();
        setDropActive(true);
    }
}

void ChatPanel::dragMoveEvent(QDragMoveEvent *e)
{
    if (acceptDragPayload(e->mimeData()))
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
    if (m_dropOverlay)
        m_dropOverlay->setGeometry(rect());
}

void ChatPanel::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    if (m_dropOverlay && m_dropOverlay->isVisible())
        m_dropOverlay->setGeometry(rect());
}