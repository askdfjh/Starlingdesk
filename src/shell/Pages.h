#pragma once

#include "Tailnet.h"

#include <QString>
#include <QWidget>

class QEvent;
class QComboBox;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDropEvent;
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
    void connectRequested(const QString &ip);
    void openPermissionsRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void setDisplayMode(bool fullscreen);
    QFrame *createCard(const Device &d);
    void showCardMenu(QFrame *card, const QPoint &globalPos);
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
    void refreshDisplays();

signals:
    void allowToggled(bool on);
    void hostDisplayConfigChanged();

private:
    ToggleSwitch *m_switch = nullptr;
    QLabel *m_serviceState = nullptr;
    QLabel *m_selfIp = nullptr;
    ToggleSwitch *m_autoMatchDisplay = nullptr;
    QComboBox *m_displayCombo = nullptr;
    QFrame *m_permCard = nullptr;
    QLabel *m_screenState = nullptr;
    QLabel *m_accessState = nullptr;
    QLabel *m_netState = nullptr;
    QPushButton *m_screenBtn = nullptr;
    QPushButton *m_accessBtn = nullptr;
    QPushButton *m_netBtn = nullptr;
    bool m_syncing = false;
    bool m_syncingDisplays = false;
};

// ---------- 3. 设置页 ----------
class SettingsPage : public QWidget {
    Q_OBJECT
public:
    explicit SettingsPage(QWidget *parent = nullptr);

    void setServerUrl(const QString &url);

signals:
    void switchServerRequested();
    void chatDrawerEnabledChanged(bool enabled);

private:
    void syncThemeButtons();
    void shareToken();
    void shareQrCode();
    void exportConfig();
    void copyServerUrl();

    QPushButton *m_autoBtn = nullptr;
    QPushButton *m_lightBtn = nullptr;
    QPushButton *m_darkBtn = nullptr;
    ToggleSwitch *m_tray = nullptr;
    ToggleSwitch *m_chatDrawer = nullptr;
    QLabel *m_serverValue = nullptr;
    QString m_serverUrl;
};

// ---------- 4. 登录 / 注册 / 连接服务器页 ----------
class AuthPage : public QWidget {
    Q_OBJECT
public:
    explicit AuthPage(QWidget *parent = nullptr);

    void setBusy(bool busy, const QString &text = QString());
    void setHint(const QString &text, const char *tone = "muted");
    void setBackVisible(bool visible);
    bool isBusy() const;

    // 两态：未配置时显示“连接服务器”，已配置时显示注册/登录
    void setServerState(bool configured, const QString &serverDisplay);
    void setServerAddress(const QString &url);

signals:
    void loginRequested(const QString &user, const QString &pass);
    void registerRequested(const QString &user, const QString &pass);
    void backRequested();
    void configFileDropped(const QString &localPath);
    void serverTextDropped(const QString &text);
    void serverConnectRequested(const QString &rawUrl);
    void switchServerRequested();

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dragLeaveEvent(QDragLeaveEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    void setRegisterMode(bool reg);
    void submit();
    void setDropActive(bool on);

    QPushButton *m_loginTab = nullptr;
    QPushButton *m_regTab = nullptr;
    QLineEdit *m_user = nullptr;
    QLineEdit *m_pass = nullptr;
    QPushButton *m_submit = nullptr;
    QPushButton *m_back = nullptr;
    QLabel *m_hint = nullptr;
    bool m_registerMode = false;

    QFrame *m_dropZone = nullptr;
    QLineEdit *m_serverEdit = nullptr;
    QWidget *m_serverActions = nullptr;
    QPushButton *m_connectBtn = nullptr;
    QWidget *m_authBox = nullptr;
    QWidget *m_serverFoot = nullptr;
    QLabel *m_serverLabel = nullptr;
    bool m_configured = true;
};
