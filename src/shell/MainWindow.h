#pragma once

#include <QString>
#include <QWidget>

class QCheckBox;
class QCloseEvent;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QSystemTrayIcon;
class QAction;
class QVBoxLayout;
class Pairing;
class SunshineHost;
class Tailnet;
struct TailnetState;

class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *e) override;

private slots:
    void refresh();
    void onAllowToggled(bool on);
    void onLoginClicked();
    void onRegisterClicked();

private:
    void setupTray();
    void onTailnetRefreshed(const TailnetState &st);
    void clearDevices();
    void addCard(const QString &host, const QString &os, const QString &ip,
                 bool online, bool direct, const QString &endpoint);
    void connectTo(const QString &ip);
    void pairWith(const QString &ip);
    void setStatus(const QString &text);
    void showDevicePage();
    void showLoginPage();

    QStackedWidget *m_pages = nullptr;
    QLineEdit *m_userEdit = nullptr;
    QLineEdit *m_passEdit = nullptr;
    QPushButton *m_loginBtn = nullptr;
    QPushButton *m_registerBtn = nullptr;
    QComboBox *m_preset = nullptr;
    QCheckBox *m_fullscreen = nullptr;
    QLabel *m_loginHint = nullptr;
    QLabel *m_account = nullptr;
    QLabel *m_local = nullptr;
    QPushButton *m_loginBack = nullptr;
    QVBoxLayout *m_list = nullptr;
    QCheckBox *m_allow = nullptr;
    QLabel *m_status = nullptr;
    Tailnet *m_net = nullptr;
    Pairing *m_pairing = nullptr;
    SunshineHost *m_host = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QAction *m_trayAllow = nullptr;
    bool m_quitting = false;
    bool m_toggling = false;
    bool m_hostAuto = false;
    // 用户主动点“重新登录”后停在登录页，定时刷新不要把人拽回设备列表
    bool m_manualLogin = false;
    // 设备列表签名：内容没变就不重建卡片，避免定时刷新时闪烁、丢焦点
    QString m_lastSignature;
};
