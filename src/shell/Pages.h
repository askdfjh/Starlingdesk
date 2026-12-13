#pragma once

#include "Tailnet.h"

#include <QString>
#include <QWidget>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;
class ToggleSwitch;

// ---------- 1. 设备页 ----------
class DevicesPage : public QWidget {
    Q_OBJECT
public:
    explicit DevicesPage(QWidget *parent = nullptr);

    void setDevices(const QList<Device> &devices);
    void clearDevices();
    void setStatus(const QString &text);
    void setMissingPermissions(bool missing);
    QString currentPreset() const;
    bool isFullscreen() const;

signals:
    void refreshRequested();
    void pairRequested(const QString &ip);
    void connectRequested(const QString &ip);
    void openPermissionsRequested();

private:
    void setDisplayMode(bool fullscreen);
    void addCard(const Device &d);
    void updateIcons();

    QComboBox *m_preset = nullptr;
    QPushButton *m_winBtn = nullptr;
    QPushButton *m_fullBtn = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QVBoxLayout *m_list = nullptr;
    QLabel *m_status = nullptr;
    QFrame *m_permStrip = nullptr;
    bool m_fullscreen = true;
};

// ---------- 2. 被控页 ----------
class HostPage : public QWidget {
    Q_OBJECT
public:
    explicit HostPage(QWidget *parent = nullptr);

    void setHostRunning(bool on);
    void setSwitchEnabled(bool enabled);
    void setSelfIp(const QString &ip);
    void refreshPermissions(bool networkReady);

signals:
    void allowToggled(bool on);

private:
    ToggleSwitch *m_switch = nullptr;
    QLabel *m_serviceState = nullptr;
    QLabel *m_selfIp = nullptr;
    QFrame *m_permCard = nullptr;
    QLabel *m_screenState = nullptr;
    QLabel *m_accessState = nullptr;
    QLabel *m_netState = nullptr;
    QPushButton *m_screenBtn = nullptr;
    QPushButton *m_accessBtn = nullptr;
    QPushButton *m_netBtn = nullptr;
    bool m_syncing = false;
};

// ---------- 3. 设置页 ----------
class SettingsPage : public QWidget {
    Q_OBJECT
public:
    explicit SettingsPage(QWidget *parent = nullptr);

    bool minimizeToTray() const;

private:
    void syncThemeButtons();

    QPushButton *m_autoBtn = nullptr;
    QPushButton *m_lightBtn = nullptr;
    QPushButton *m_darkBtn = nullptr;
    ToggleSwitch *m_traySwitch = nullptr;
};

// ---------- 4. 登录 / 注册页 ----------
class AuthPage : public QWidget {
    Q_OBJECT
public:
    explicit AuthPage(QWidget *parent = nullptr);

    void setBusy(bool busy, const QString &text = QString());
    void setHint(const QString &text, const char *tone = "muted");
    void setBackVisible(bool visible);
    bool isBusy() const;

signals:
    void loginRequested(const QString &user, const QString &pass);
    void registerRequested(const QString &user, const QString &pass);
    void backRequested();

private:
    void setRegisterMode(bool reg);
    void submit();

    QPushButton *m_loginTab = nullptr;
    QPushButton *m_regTab = nullptr;
    QLineEdit *m_user = nullptr;
    QLineEdit *m_pass = nullptr;
    QPushButton *m_submit = nullptr;
    QPushButton *m_back = nullptr;
    QLabel *m_hint = nullptr;
    bool m_registerMode = false;
};
