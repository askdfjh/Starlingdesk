#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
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

private:
    void clearDevices();
    void addCard(const QString &host, const QString &os, const QString &ip,
                 bool online, bool direct, const QString &endpoint);
    void connectTo(const QString &ip);
    void pairWith(const QString &ip);
    void setStatus(const QString &text);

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
