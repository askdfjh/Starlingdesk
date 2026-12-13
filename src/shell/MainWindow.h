#pragma once

#include <QSet>
#include <QString>
#include <QWidget>

class QAction;
class QCloseEvent;
class QEvent;
class QFrame;
class QLabel;
class QPushButton;
class QStackedWidget;
class QSystemTrayIcon;
class AuthPage;
class DevicesPage;
class HostPage;
class NavButton;
class Pairing;
class SettingsPage;
class SunshineHost;
class Tailnet;
class ToggleSwitch;
struct TailnetState;

class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *e) override;
    bool event(QEvent *e) override;

private slots:
    void refresh();
    void onAllowToggled(bool on);

private:
    void setupTray();
    void setupShortcuts();
    void updateNavIcons();
    void switchPage(int index);
    void syncHostUi(bool on, bool enabled = true);
    void onTailnetRefreshed(const TailnetState &st);
    void connectTo(const QString &ip);
    void launchStream(const QString &ip);
    void pairWith(const QString &ip);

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
    Pairing *m_pairing = nullptr;
    SunshineHost *m_host = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QAction *m_trayAllow = nullptr;

    bool m_quitting = false;
    bool m_toggling = false;
    bool m_hostAuto = false;
    bool m_manualLogin = false;
    bool m_lastNetOk = false;
    QString m_lastSignature;
    QString m_pendingConnect;
    QSet<QString> m_pairedHosts;
};
