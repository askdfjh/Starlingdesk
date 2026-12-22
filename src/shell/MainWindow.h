#pragma once

#include "Tailnet.h"

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

class QAction;
class QCloseEvent;
class QEvent;
class QFrame;
class QLabel;
class QNetworkAccessManager;
class QProcess;
class QPushButton;
class QResizeEvent;
class QStackedWidget;
class QSystemTrayIcon;
class AuthPage;
class ChatPanel;
class PeerChat;
class StreamToolbar;
class DeviceIdentity;
class DevicesPage;
class HostPage;
class NavButton;
class SettingsPage;
class SunshineHost;
class Tailnet;
class ToggleSwitch;

class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    void handleOpenTarget(const QString &target);

protected:
    void closeEvent(QCloseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    bool event(QEvent *e) override;

private slots:
    void refresh();
    void onAllowToggled(bool on);

private:
    void setupTray();
    void setupShortcuts();
    void updateNavIcons();
    void switchPage(int index);
    void setChatAvailable(bool available);
    void updateTopChatButton();
    void toggleChatPopup();
    void setChatPopupVisible(bool visible);
    void positionChatPopup();
    void syncHostUi(bool on, bool enabled = true);
    void onTailnetRefreshed(const TailnetState &st);
    void connectTo(const QString &ip);
    void connectResolved(const QString &ip, const QString &uniqueId);
    void launchStream(const QString &ip);

    // 服务器配置导入/切换
    void showConnectServerPage();
    void handleConfigFile(const QString &path);
    void handleShareToken(const QString &text, bool autoConnect);
    void handleServerText(const QString &text);
    void checkClipboardShareToken();
    void connectServer(const QString &rawUrl);
    bool hasAccountSession() const;
    void clearAccountSession();
    void applyServerConfig(const QString &server);

    QFrame *m_topBar = nullptr;
    QPushButton *m_topChatBtn = nullptr;
    QWidget *m_chatPopup = nullptr;
    ChatPanel *m_topChatPanel = nullptr;
    QFrame *m_sidebar = nullptr;
    NavButton *m_navDevices = nullptr;
    NavButton *m_navHost = nullptr;
    NavButton *m_navSettings = nullptr;
    ToggleSwitch *m_sideHostSwitch = nullptr;
    QLabel *m_sideAccount = nullptr;
    QLabel *m_sideIp = nullptr;

    QStackedWidget *m_pages = nullptr;
    DevicesPage *m_devicesPage = nullptr;
    HostPage *m_hostPage = nullptr;
    SettingsPage *m_settingsPage = nullptr;
    AuthPage *m_authPage = nullptr;

    Tailnet *m_net = nullptr;
    DeviceIdentity *m_identity = nullptr;
    SunshineHost *m_host = nullptr;
    PeerChat *m_chat = nullptr;
    StreamToolbar *m_streamToolbar = nullptr;
    QPointer<QProcess> m_streamProc;
    QNetworkAccessManager *m_probe = nullptr;
    QNetworkAccessManager *m_health = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QAction *m_trayAllow = nullptr;

    QVector<Device> m_devices;
    bool m_quitting = false;
    bool m_toggling = false;
    bool m_hostAuto = false;
    bool m_manualLogin = false;
    bool m_chatAvailable = false;
    bool m_chatUserEnabled = true;
    bool m_topChatUnread = false;
    bool m_lastNetOk = false;
    bool m_awaitingPeer = false;
    bool m_userStoppingStream = false;
    QString m_lastSignature;
    QString m_lastClipboardToken;
};
