#include "SunshineHost.h"

#include "Tailnet.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QThread>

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

QString SunshineHost::statePath() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath(QStringLiteral("sunshine/sunshine_state.json"));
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
    const QString exe = binary();
    if (exe.isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    // 口令来自账号登录，安装包/代码里都没有固定凭据
    const QString pass = pairKey();
    if (pass.isEmpty()) {
        *detail = QStringLiteral("尚未登录账号，缺少配对口令");
        return false;
    }

    // 保留原始凭据一次，便于回退
    const QString path = statePath();
    const QString backup = path + QStringLiteral(".orig");
    if (QFile::exists(path) && !QFile::exists(backup))
        QFile::copy(path, backup);

    // 交给 Sunshine 自己写凭据，保证 hash/salt 格式与它自身一致
    QProcess proc;
    proc.start(exe, {QStringLiteral("--creds"), QString::fromLatin1(kUser), pass});
    if (!proc.waitForFinished(15000) || proc.exitCode() != 0) {
        *detail = QStringLiteral("写入被控端凭据失败");
        return false;
    }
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
