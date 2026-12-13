#include "SunshineHost.h"

#include "Tailnet.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>

#include <algorithm>

namespace {

// Sunshine Web 用户名；口令不用固定值，而是登录时下发的同账号共享配对口令
const char *kUser = "starlingdesk";

bool portOpen()
{
    QTcpSocket sock;
    sock.connectToHost(QStringLiteral("127.0.0.1"), 47989);
    return sock.waitForConnected(300);
}

} // namespace

SunshineHost::SunshineHost(QObject *parent)
    : QObject(parent)
{
}

SunshineHost::~SunshineHost()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->terminate();
        m_proc->waitForFinished(3000);
    }
}

QString SunshineHost::binary() const
{
    const QString bundled = findTool(QStringLiteral("sunshine"));
    return bundled;
}

QString SunshineHost::configDir() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("sunshine"));
}

QString SunshineHost::configPath() const
{
    return QDir(configDir()).filePath(QStringLiteral("sunshine.conf"));
}

QString SunshineHost::statePath() const
{
    return QDir(configDir()).filePath(QStringLiteral("sunshine_state.json"));
}

QString SunshineHost::logPath() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("sunshine-host.log"));
}

bool SunshineHost::running() const
{
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        return true;
    return portOpen();
}

bool SunshineHost::ensureCredentials(QString *detail)
{
    if (binary().isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    // 口令来自账号登录，安装包/代码里都没有固定凭据
    const QString pass = pairKey();
    if (pass.isEmpty()) {
        *detail = QStringLiteral("尚未登录账号，缺少配对口令");
        return false;
    }

    // 配置、证书、状态、日志全部放在用户可写目录，避免 Windows 普通用户往 Program Files/ProgramData 写
    QDir().mkpath(configDir());
    const QString conf = configPath();
    if (!QFile::exists(conf)) {
        QFile f(conf);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            *detail = QStringLiteral("写入被控端配置失败");
            return false;
        }
        const QDir dir(configDir());
        f.write("file_state = " + statePath().toUtf8() + "\n");
        f.write("credentials_file = " + statePath().toUtf8() + "\n");
        f.write("pkey = " + dir.filePath(QStringLiteral("pkey.pem")).toUtf8() + "\n");
        f.write("cert = " + dir.filePath(QStringLiteral("cert.pem")).toUtf8() + "\n");
        f.write("file_apps = " + dir.filePath(QStringLiteral("apps.json")).toUtf8() + "\n");
        f.write("log_path = " + dir.filePath(QStringLiteral("sunshine.log")).toUtf8() + "\n");
    }

    // 保留原始凭据一次，便于回退
    const QString path = statePath();
    const QString backup = path + QStringLiteral(".orig");
    if (QFile::exists(path) && !QFile::exists(backup))
        QFile::copy(path, backup);

    // 直接按 Sunshine 格式写入（SHA256(password + salt) 大写十六进制），
    // 避免命令行 --creds 在进程列表中明文暴露全账号共享的 pairkey
    QJsonObject obj;
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(existing.readAll());
        if (doc.isObject())
            obj = doc.object();
    }

    static const char kAlphabet[] =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    QByteArray salt(16, '\0');
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < salt.size(); ++i)
        salt[i] = kAlphabet[rng->bounded(int(sizeof(kAlphabet) - 1))];

    // Sunshine 的 hex 输出按字节逆序（util::hex 默认 rev=false），这里必须同样反转
    QByteArray digest = QCryptographicHash::hash(
        pass.toUtf8() + salt, QCryptographicHash::Sha256);
    std::reverse(digest.begin(), digest.end());
    const QByteArray hash = digest.toHex().toUpper();
    obj.insert(QStringLiteral("username"), QString::fromLatin1(kUser));
    obj.insert(QStringLiteral("salt"), QString::fromLatin1(salt));
    obj.insert(QStringLiteral("password"), QString::fromLatin1(hash));

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *detail = QStringLiteral("写入被控端凭据失败");
        return false;
    }
    out.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    out.close();
    return true;
}

bool SunshineHost::stopSystemService()
{
#ifdef Q_OS_WIN
    return true;
#else
    QProcess status;
    status.start(QStringLiteral("systemctl"),
                 {QStringLiteral("is-active"), QStringLiteral("sunshine")});
    if (!status.waitForFinished(3000)
        || status.readAllStandardOutput().trimmed() != QStringLiteral("active"))
        return true; // 系统服务本来就没跑

    QProcess::startDetached(QStringLiteral("sudo"),
                            {QStringLiteral("-n"), QStringLiteral("systemctl"),
                             QStringLiteral("stop"), QStringLiteral("sunshine")});
    waitForPort(false);
    return true;
#endif
}

void SunshineHost::waitForPort(bool up)
{
    for (int i = 0; i < 40; ++i) {
        if (portOpen() == up)
            return;
        QThread::msleep(250);
    }
}

bool SunshineHost::startHost(QString *detail)
{
    const QString exe = binary();
    if (exe.isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    QDir().mkpath(QFileInfo(logPath()).absolutePath());

    m_proc = new QProcess(this);
    m_proc->setProgram(exe);
    m_proc->setArguments({configPath()});
    // 被控端要按自己所在目录找 assets，工作目录必须跟着走
    m_proc->setWorkingDirectory(QFileInfo(exe).absolutePath());
    m_proc->setProcessChannelMode(QProcess::MergedChannels);
    m_proc->setStandardOutputFile(logPath(), QIODevice::Append);
    connect(m_proc, &QProcess::finished, this, [this](int code) {
        Q_UNUSED(code);
        m_proc->deleteLater();
        m_proc = nullptr;
        emit changed();
    });
    m_proc->start();
    if (!m_proc->waitForStarted(5000)) {
        *detail = QStringLiteral("被控组件启动失败");
        m_proc->deleteLater();
        m_proc = nullptr;
        return false;
    }

    for (int i = 0; i < 60; ++i) {
        if (portOpen())
            return true;
        if (m_proc->state() == QProcess::NotRunning)
            break;
        QThread::msleep(250);
    }
    *detail = QStringLiteral("被控组件没有就绪，见 %1").arg(logPath());
    stopHost();
    return false;
}

void SunshineHost::stopHost()
{
    if (m_proc) {
        QProcess *proc = m_proc;
        m_proc = nullptr;
        proc->disconnect(this);
        proc->terminate();
        if (!proc->waitForFinished(5000))
            proc->kill();
        proc->deleteLater();
    }
#ifndef Q_OS_WIN
    if (portOpen()) {
        QProcess::startDetached(QStringLiteral("sudo"),
                                {QStringLiteral("-n"), QStringLiteral("systemctl"),
                                 QStringLiteral("stop"), QStringLiteral("sunshine")});
    }
#endif
    waitForPort(false);
}

bool SunshineHost::setEnabled(bool on)
{
    QString detail;
    m_lastError.clear();
    if (on) {
        if (!m_proc) { // 已是我们托管的进程就不重复启动
            // 先备好凭据再动系统服务：没登录/没口令时不要影响机器上已有的 Sunshine
            if (!ensureCredentials(&detail)) {
                m_lastError = detail;
            } else {
                stopSystemService();
                if (!startHost(&detail))
                    m_lastError = detail;
            }
        }
    } else {
        stopHost();
    }
    emit changed();
    return m_lastError.isEmpty();
}
