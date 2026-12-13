#include "Pairing.h"

#include "Tailnet.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRandomGenerator>
#include <QSettings>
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

bool Pairing::isPaired(const QString &ip) const
{
    return QSettings().value(pairedKey(ip), false).toBool();
}

void Pairing::markPaired(const QString &ip, bool paired)
{
    QSettings().setValue(pairedKey(ip), paired);
}

QString Pairing::pairedKey(const QString &ip) const
{
    // 账号切换后 pairkey 会变，旧配对随之失效
    const QByteArray id = QCryptographicHash::hash((ip + pairKey()).toUtf8(),
                                                   QCryptographicHash::Sha1).toHex();
    return QStringLiteral("pairing/") + QString::fromLatin1(id);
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
    m_pinSubmitted = false;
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
        const QString out = QString::fromUtf8(m_moonlight->readAll()).trimmed();
        if (out.contains(QStringLiteral("already paired"), Qt::CaseInsensitive)) {
            done(true, QStringLiteral("已配对 %1").arg(m_ip));
            return;
        }
        if (m_pinSubmitted && code == 0) {
            done(true, QStringLiteral("已配对 %1").arg(m_ip));
        } else {
            if (!out.isEmpty())
                qWarning().noquote() << "moonlight pair 输出:" << out;
            done(false, code == 0 ? QStringLiteral("配对未完成")
                                  : QStringLiteral("对端未响应配对请求"));
        }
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

        // 可能同时存在其他设备的待配对请求；按本机 tailnet IP 只认自己的。
        // Sunshine 按过期时间升序返回，末尾最新，所以取最后一个匹配项。
        const QString ownIp = QSettings().value(QStringLiteral("net/selfIp")).toString();
        QJsonObject item;
        for (const QJsonValue &value : pairings) {
            const QJsonObject pending = value.toObject();
            QString addr = pending.value(QStringLiteral("address")).toString();
            if (addr.startsWith(QStringLiteral("::ffff:"), Qt::CaseInsensitive))
                addr = addr.mid(7);
            if (ownIp.isEmpty() || addr.isEmpty() || addr == ownIp)
                item = pending;
        }
        // 有本机地址但没匹配到：不要提交 PIN，避免发给其他设备
        if (item.isEmpty())
            return;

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
        if (status == 200 && root.value(QStringLiteral("status")).toBool()) {
            m_pinSubmitted = true;
            emit progress(QStringLiteral("PIN 已提交，等待完成证书交换…"));
            if (!m_moonlight || m_moonlight->state() == QProcess::NotRunning) {
                done(true, QStringLiteral("已配对 %1").arg(m_ip));
            } else {
                // 等 moonlight 自己写完本地证书再收尾，避免中途销毁进程
                QTimer::singleShot(10000, this, [this] {
                    if (!m_done)
                        done(false, QStringLiteral("等待对端完成配对超时"));
                });
            }
        } else {
            done(false, QStringLiteral("PIN 提交失败（HTTP %1）").arg(status));
        }
    });
}

void Pairing::done(bool ok, const QString &detail)
{
    if (m_done)
        return;
    m_done = true;
    m_poll->stop();
    if (m_moonlight) {
        QProcess *proc = m_moonlight;
        m_moonlight = nullptr;
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->terminate();
            if (!proc->waitForFinished(1500))
                proc->kill();
        }
        proc->deleteLater();
    }
    emit finished(ok, detail);
}
