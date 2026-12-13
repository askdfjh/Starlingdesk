#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QProcess;
class QTimer;

// 一键配对：本机生成 PIN，交给 moonlight 发起请求，再把 PIN 提交给对端 Sunshine
class Pairing : public QObject {
    Q_OBJECT

public:
    explicit Pairing(QObject *parent = nullptr);

    void start(const QString &ip);

signals:
    void progress(const QString &text);
    void finished(bool ok, const QString &detail);

private:
    QNetworkRequest request(const QString &path) const;
    void pollPending();
    void submitPin(const QString &pairingId, const QString &name);
    void done(bool ok, const QString &detail);

    QNetworkAccessManager *m_net = nullptr;
    QProcess *m_moonlight = nullptr;
    QTimer *m_poll = nullptr;
    QString m_ip;
    QString m_pin;
    QString m_name;
    int m_attempts = 0;
    bool m_done = false;
    bool m_pinSubmitted = false;
};
