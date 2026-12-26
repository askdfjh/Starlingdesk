#include "ThemeManager.h"

#include <QApplication>
#include <QColor>
#include <QGuiApplication>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#endif

namespace {

constexpr auto kSettingsKey = "ui/themeMode";

struct Tokens {
    const char *canvas;
    const char *sidebar;
    const char *surface;
    const char *elevated;
    const char *border;
    const char *borderHover;
    const char *text;
    const char *muted;
    const char *accent;
    const char *accentHover;
    const char *accentSoft;
    const char *accentText;
    const char *disabledBg;
    const char *disabledText;
    const char *online;
    const char *relay;
    const char *relaySoft;
    const char *error;
    const char *offline;
};

constexpr Tokens kLightTokens{
    .canvas       = "#f5f6f8",
    .sidebar      = "#eef0f4",
    .surface      = "#ffffff",
    .elevated     = "#eceff4",
    .border       = "#dfe3eb",
    .borderHover  = "#c5ccd9",
    .text         = "#14161a",
    .muted        = "#666e7d",
    .accent       = "#2563eb",
    .accentHover  = "#1d4ed8",
    .accentSoft   = "rgba(37, 99, 235, 0.11)",
    .accentText   = "#2563eb",
    .disabledBg   = "#e6e9ef",
    .disabledText = "#9aa2b1",
    .online       = "#10b981",
    .relay        = "#d97706",
    .relaySoft    = "rgba(217, 119, 6, 0.12)",
    .error        = "#dc2626",
    .offline      = "#9ca3af",
};

constexpr Tokens kDarkTokens{
    .canvas       = "#14161a",
    .sidebar      = "#181b21",
    .surface      = "#1c1f25",
    .elevated     = "#242933",
    .border       = "#272b33",
    .borderHover  = "#3a4150",
    .text         = "#e6e8eb",
    .muted        = "#8b93a1",
    .accent       = "#2f6bff",
    .accentHover  = "#3f78ff",
    .accentSoft   = "rgba(47, 107, 255, 0.16)",
    .accentText   = "#7aa3ff",
    .disabledBg   = "#23262c",
    .disabledText = "#5b626e",
    .online       = "#34d399",
    .relay        = "#f59e0b",
    .relaySoft    = "rgba(245, 158, 11, 0.14)",
    .error        = "#f87171",
    .offline      = "#6b7280",
};

QString modeToString(ThemeManager::Mode m)
{
    switch (m) {
    case ThemeManager::Mode::Light: return QStringLiteral("light");
    case ThemeManager::Mode::Dark:  return QStringLiteral("dark");
    case ThemeManager::Mode::Auto:
    default:                        return QStringLiteral("auto");
    }
}

ThemeManager::Mode stringToMode(const QString &s)
{
    if (s == QLatin1String("light")) return ThemeManager::Mode::Light;
    if (s == QLatin1String("dark"))  return ThemeManager::Mode::Dark;
    return ThemeManager::Mode::Auto;
}

} // namespace

ThemeManager &ThemeManager::instance()
{
    static ThemeManager mgr;
    return mgr;
}

ThemeManager::ThemeManager(QObject *parent)
    : QObject(parent)
{
}

void ThemeManager::init()
{
    if (m_initialized)
        return;
    m_initialized = true;

    QSettings settings;
    m_mode = stringToMode(settings.value(QLatin1String(kSettingsKey), QStringLiteral("auto")).toString());

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (auto *hints = QGuiApplication::styleHints()) {
        connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
            if (m_mode == Mode::Auto)
                applyResolved();
        });
    }
#endif

    applyResolved(/*force=*/true);
}

void ThemeManager::setMode(Mode mode)
{
    if (m_mode == mode)
        return;
    m_mode = mode;

    QSettings settings;
    settings.setValue(QLatin1String(kSettingsKey), modeToString(mode));

    emit modeChanged(m_mode);
    applyResolved();
}

bool ThemeManager::detectSystemDark() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (const auto *hints = QGuiApplication::styleHints()) {
        const auto scheme = hints->colorScheme();
        if (scheme == Qt::ColorScheme::Dark)
            return true;
        if (scheme == Qt::ColorScheme::Light)
            return false;
    }
#endif
    // Qt < 6.5 或桌面环境返回 Unknown 时按系统窗口背景亮度判断
    const QColor bg = QGuiApplication::palette().color(QPalette::Window);
    return bg.lightness() < 128;
}

void ThemeManager::applyResolved(bool force)
{
    const bool nextDark = (m_mode == Mode::Auto) ? detectSystemDark() : (m_mode == Mode::Dark);
    if (!force && nextDark == m_isDark)
        return;

    m_isDark = nextDark;
    if (qApp)
        qApp->setStyleSheet(buildQss(m_isDark));

    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (w && w->isVisible())
            applyToWindow(w);
    }

    emit themeChanged(m_isDark);
}

void ThemeManager::applyToWindow(QWidget *window) const
{
    if (!window)
        return;
#ifdef Q_OS_WIN
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 20H1+ / Win11)，19 为旧版 Win10 回退
    constexpr DWORD kDarkAttr = 20;
    constexpr DWORD kDarkAttrLegacy = 19;
    const BOOL dark = m_isDark ? TRUE : FALSE;
    HWND hwnd = reinterpret_cast<HWND>(window->winId());
    if (FAILED(DwmSetWindowAttribute(hwnd, kDarkAttr, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, kDarkAttrLegacy, &dark, sizeof(dark));
    }
#endif
}

void ThemeManager::setTone(QWidget *widget, const char *tone)
{
    if (!widget)
        return;
    widget->setProperty("tone", QString::fromLatin1(tone));
    if (QStyle *st = widget->style()) {
        st->unpolish(widget);
        st->polish(widget);
    }
}

QString ThemeManager::buildQss(bool dark)
{
    const Tokens &t = dark ? kDarkTokens : kLightTokens;

    QString qss = QString::fromUtf8(R"QSS(
QWidget {
    background-color: @canvas@;
    color: @text@;
    font-family: "SF Pro Text", "PingFang SC", "Microsoft YaHei UI", "Noto Sans CJK SC", sans-serif;
    font-size: 13px;
}
QFrame#sidebar {
    background-color: @sidebar@;
    border-right: 1px solid @border@;
}
QFrame#topBar {
    background-color: @surface@;
    border: none;
    border-bottom: 1px solid @border@;
}
QLabel#brand {
    color: @text@;
    font-size: 13px;
    font-weight: 700;
}
QPushButton#topChatBtn {
    background: transparent;
    color: @muted@;
    border: none;
    border-radius: 9px;
    padding: 0 10px;
    font-size: 12px;
    font-weight: 600;
}
QPushButton#topChatBtn:hover {
    background-color: @elevated@;
    color: @text@;
}
QPushButton#topChatBtn[active="true"] {
    background-color: @accentSoft@;
    color: @accentText@;
}
QWidget#topChatPopup {
    background: transparent;
}
QFrame#card {
    background-color: @surface@;
    border: 1px solid @border@;
    border-radius: 10px;
}
QFrame#card:hover {
    border-color: @borderHover@;
}
QFrame#permStrip {
    background-color: @relaySoft@;
    border: none;
    border-radius: 8px;
}
QLabel {
    background: transparent;
}
QLabel#title {
    font-size: 14px;
    font-weight: 600;
}
QLabel#dim {
    color: @muted@;
}
QLabel#tag {
    color: @muted@;
    font-size: 11px;
}
QLabel[tone="online"],
QLabel#dim[tone="online"]   { color: @online@; }
QLabel[tone="relay"],
QLabel#dim[tone="relay"]    { color: @relay@; }
QLabel[tone="error"],
QLabel#dim[tone="error"]    { color: @error@; }
QLabel[tone="muted"],
QLabel#dim[tone="muted"]    { color: @muted@; }
QLabel[tone="offline"],
QLabel#dim[tone="offline"]  { color: @offline@; }

QPushButton {
    background-color: @elevated@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 7px;
    padding: 6px 14px;
}
QPushButton:hover {
    border-color: @borderHover@;
}
QPushButton:disabled {
    background-color: @disabledBg@;
    color: @disabledText@;
    border-color: transparent;
}
QPushButton#primary {
    background-color: @accent@;
    color: #ffffff;
    border: 1px solid @accent@;
    font-weight: 600;
}
QPushButton#primary:hover {
    background-color: @accentHover@;
    border-color: @accentHover@;
}
QPushButton#primary:disabled {
    background-color: @disabledBg@;
    color: @disabledText@;
    border-color: transparent;
}
QPushButton#navBtn {
    background: transparent;
    border: none;
    border-radius: 8px;
    padding: 7px 10px;
    text-align: left;
    color: @muted@;
}
QPushButton#navBtn:hover {
    background-color: @elevated@;
    color: @text@;
}
QPushButton#navBtn[active="true"] {
    background-color: @accentSoft@;
    color: @accentText@;
    font-weight: 600;
}

QLineEdit, QComboBox {
    background-color: @surface@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 7px;
    padding: 6px 10px;
}
QLineEdit:focus, QComboBox:focus {
    border-color: @accent@;
}
QComboBox::drop-down {
    border: none;
    width: 22px;
}
QComboBox QAbstractItemView {
    background-color: @surface@;
    color: @text@;
    border: 1px solid @border@;
    selection-background-color: @accentSoft@;
    selection-color: @accentText@;
}
QCheckBox {
    background: transparent;
    spacing: 6px;
}
QMenu {
    background-color: @surface@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 8px;
    padding: 4px;
}
QMenu::item {
    padding: 6px 16px;
    border-radius: 5px;
}
QMenu::item:selected {
    background-color: @accentSoft@;
    color: @accentText@;
}
QScrollArea {
    border: none;
    background: transparent;
}
QScrollBar:vertical {
    background: transparent;
    width: 8px;
    margin: 0px;
    border: none;
}
QScrollBar::handle:vertical {
    background-color: @borderHover@;
    border-radius: 4px;
    min-height: 28px;
}
QScrollBar::handle:vertical:hover {
    background-color: @muted@;
}
QScrollBar::handle:vertical:pressed {
    background-color: @accentText@;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0px;
    width: 0px;
    border: none;
    background: transparent;
}
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: transparent;
}
QScrollBar:horizontal {
    background: transparent;
    height: 8px;
    margin: 0px;
    border: none;
}
QScrollBar::handle:horizontal {
    background-color: @borderHover@;
    border-radius: 4px;
    min-width: 28px;
}
QScrollBar::handle:horizontal:hover {
    background-color: @muted@;
}
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
    height: 0px;
    width: 0px;
    border: none;
    background: transparent;
}
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
    background: transparent;
}
QFrame#segWrap {
    background-color: @elevated@;
    border: 1px solid @border@;
    border-radius: 7px;
}
QPushButton#segBtn {
    background: transparent;
    border: none;
    border-radius: 5px;
    padding: 4px 10px;
    color: @muted@;
}
QPushButton#segBtn[active="true"] {
    background-color: @surface@;
    color: @text@;
    font-weight: 600;
}
QPushButton#accountCard {
    background-color: @surface@;
    border: 1px solid @border@;
    border-radius: 8px;
    padding: 0;
    text-align: left;
}
QPushButton#accountCard:hover {
    border-color: @borderHover@;
}
QLabel#osBadge {
    background-color: @elevated@;
    color: @muted@;
    border-radius: 4px;
    padding: 1px 5px;
}
QFrame#dropZone {
    background-color: @elevated@;
    border: 1px dashed @border@;
    border-radius: 8px;
}
QFrame#dropZone[dropActive="true"] {
    border-color: @accent@;
    background-color: @accentSoft@;
}
QPushButton#linkBtn {
    background: transparent;
    border: none;
    color: @accent@;
    padding: 2px 4px;
}
QPushButton#linkBtn:hover {
    color: @accentHover@;
}
QFrame#divider {
    background-color: @border@;
}
QPushButton#permLink {
    background: transparent;
    border: none;
    color: @relay@;
    font-weight: 600;
    padding: 2px 4px;
}
QPushButton:focus, QToolButton:focus, QAbstractButton:focus,
QCheckBox:focus, QComboBox:focus {
    outline: none;
}
)QSS");

    qss.replace("@canvas@", t.canvas)
       .replace("@sidebar@", t.sidebar)
       .replace("@surface@", t.surface)
       .replace("@elevated@", t.elevated)
       .replace("@border@", t.border)
       .replace("@borderHover@", t.borderHover)
       .replace("@text@", t.text)
       .replace("@muted@", t.muted)
       .replace("@accent@", t.accent)
       .replace("@accentHover@", t.accentHover)
       .replace("@accentSoft@", t.accentSoft)
       .replace("@accentText@", t.accentText)
       .replace("@disabledBg@", t.disabledBg)
       .replace("@disabledText@", t.disabledText)
       .replace("@online@", t.online)
       .replace("@relay@", t.relay)
       .replace("@relaySoft@", t.relaySoft)
       .replace("@error@", t.error)
       .replace("@offline@", t.offline);

    return qss;
}
