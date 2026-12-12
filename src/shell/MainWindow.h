#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;
class Pairing;
class SunshineHost;
class Tailnet;

class MainWindow : public QWidget {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private slots:
    void refresh();
    void onAllowToggled(bool on);
    void onLoginClicked();

private:
    void clearDevices();
    void addCard(const QString &host, const QString &os, const QString &ip,
                 bool online, bool direct, const QString &endpoint);
    void connectTo(const QString &ip);
    void pairWith(const QString &ip);
    void setStatus(const QString &text);
    void showDevicePage();

    QStackedWidget *m_pages = nullptr;
    QLineEdit *m_userEdit = nullptr;
    QLineEdit *m_passEdit = nullptr;
    QPushButton *m_loginBtn = nullptr;
    QLabel *m_loginHint = nullptr;
    QLabel *m_account = nullptr;
    QLabel *m_local = nullptr;
    QVBoxLayout *m_list = nullptr;
    QCheckBox *m_allow = nullptr;
    QLabel *m_status = nullptr;
    Tailnet *m_net = nullptr;
    Pairing *m_pairing = nullptr;
    SunshineHost *m_host = nullptr;
    bool m_toggling = false;
    bool m_hostAuto = false;
};
