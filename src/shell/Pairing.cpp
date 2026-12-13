#include "Pairing.h"

#include "Tailnet.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>

namespace {

// 与随包被控端写入 Sunshine 的 Web 用户名一致；口令是账号登录下发的配对口令
const char *kHostUser = "starlingdesk";

QByteArray hostAuthHeader()
{
    return "Basic " + (QByteArray(kHostUser) + ':' + pairKey().toUtf8()).toBase64();
}

} // namespace

Pairing::Pairing(QObject *parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
    , m_poll(new QTimer(this))
{
    m_poll->setInterval(800);
    connect(m_poll, &QTimer::timeout, this, &Pairing::pollPending);
}

QNetworkRequest Pairing::request(const QString &path) const
{
    QNetworkRequest req(QUrl(QStringLiteral("https://%1:47990%2").arg(m_ip, path)));
    req.setRawHeader("Authorization", hostAuthHeader());

    QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
    ssl.setPeerVerifyMode(QSslSocket::VerifyNone);
    req.setSslConfiguration(ssl);
    return req;
}

void Pairing::start(const QString &ip)
{
    if (m_moonlight)
        return; // 已有一轮在进行
    if (pairKey().isEmpty()) {
        done(false, QStringLiteral("尚未登录账号，缺少配对口令"));
        return;
    }
    m_ip = ip;
    m_attempts = 0;
    m_done = false;
    m_pin = QString::number(QRandomGenerator::global()->bounded(1000, 10000));
    m_name = QSysInfo::machineHostName();
    if (m_name.isEmpty())
        m_name = QStringLiteral("Starlingdesk");

    const QString moonlight = findTool(QStringLiteral("moonlight"));
    if (moonlight.isEmpty()) {
        done(false, QStringLiteral("缺少 moonlight 组件"));
        return;
    }

    m_moonlight = new QProcess(this);
    m_moonlight->setProgram(moonlight);
    m_moonlight->setArguments({QStringLiteral("pair"), m_ip, QStringLiteral("--pin"), m_pin});
    m_moonlight->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_moonlight, &QProcess::finished, this, [this](int code) {
        if (m_done)
            return;
        done(false, code == 0 ? QStringLiteral("配对未完成")
                              : QStringLiteral("对端未响应配对请求"));
    });
    m_moonlight->start();

    emit progress(QStringLiteral("配对中…（PIN %1）").arg(m_pin));

    m_poll->start();
    QTimer::singleShot(700, this, &Pairing::pollPending);
}

void Pairing::pollPending()
{
    if (m_done)
        return;
    if (++m_attempts > 10) {
        m_poll->stop();
        done(false, QStringLiteral("对端没有出现待配对请求"));
        return;
    }

    QNetworkReply *reply = m_net->get(request(QStringLiteral("/api/pin")));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (m_done)
            return;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401) {
            m_poll->stop();
            done(false, QStringLiteral("对端拒绝了凭据（Web 密码不一致）"));
            return;
        }
        if (status == 403) {
            m_poll->stop();
            done(false, QStringLiteral("对端只允许局域网访问 Web 接口"));
            return;
        }
        if (status != 200)
            return; // 还没就绪，等下一轮

        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        const QJsonArray pairings = root.value(QStringLiteral("pairings")).toArray();
        if (pairings.isEmpty())
            return;

        const QJsonObject item = pairings.first().toObject();
        const QString id = item.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            return;

        m_poll->stop();
        submitPin(id, m_name);
    });
}

void Pairing::submitPin(const QString &pairingId, const QString &name)
{
    QJsonObject body;
    body.insert(QStringLiteral("pairing_id"), pairingId);
    body.insert(QStringLiteral("pin"), m_pin);
    body.insert(QStringLiteral("name"), name);

    QNetworkRequest req = request(QStringLiteral("/api/pin"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));

    QNetworkReply *reply = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (m_done)
            return;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        if (status == 200 && root.value(QStringLiteral("status")).toBool())
            done(true, QStringLiteral("已配对 %1").arg(m_ip));
        else
            done(false, QStringLiteral("PIN 提交失败（HTTP %1）").arg(status));
    });
}

void Pairing::done(bool ok, const QString &detail)
{
    if (m_done)
        return;
    m_done = true;
    m_poll->stop();
    if (m_moonlight) {
        m_moonlight->disconnect(this);
        m_moonlight->deleteLater();
        m_moonlight = nullptr;
    }
    emit finished(ok, detail);
}
