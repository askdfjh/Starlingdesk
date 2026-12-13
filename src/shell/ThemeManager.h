#pragma once

#include <QObject>
#include <QString>

class QWidget;

class ThemeManager : public QObject {
    Q_OBJECT

public:
    enum class Mode {
        Auto,  // 跟随系统
        Light, // 白天
        Dark,  // 黑夜
    };
    Q_ENUM(Mode)

    static ThemeManager &instance();

    // 在 QApplication 构造之后调用一次：读取配置、绑定系统换肤事件并应用样式
    void init();

    Mode mode() const { return m_mode; }
    bool isDark() const { return m_isDark; }
    void setMode(Mode mode);

    // 同步原生窗口外观（Windows 标题栏深浅色）；需在 window.show() 之后调用
    void applyToWindow(QWidget *window) const;

    // 替代硬编码 setStyleSheet("color: ...")，切肤时自动随 QSS 刷新
    // tone 可选值："online" | "relay" | "error" | "muted" | "offline"
    static void setTone(QWidget *widget, const char *tone);

signals:
    void themeChanged(bool isDark);
    void modeChanged(Mode mode);

private:
    explicit ThemeManager(QObject *parent = nullptr);

    bool detectSystemDark() const;
    void applyResolved(bool force = false);
    static QString buildQss(bool dark);

    Mode m_mode = Mode::Auto;
    bool m_isDark = true;
    bool m_initialized = false;
};
