#include "SunshineHost.h"

#include "LogRotate.h"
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
#include <QTimer>

#include <algorithm>

namespace {

// Sunshine Web 用户名；口令不用固定值，而是登录时下发的同账号共享配对口令
const char *kUser = "starlingdesk";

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
    // 端口状态由异步探测维护，4 秒刷新不再同步阻塞
    return m_portUp;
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

void SunshineHost::stopSystemServiceAsync(std::function<void()> then)
{
#ifdef Q_OS_WIN
    then();
#else
    auto *check = new QProcess(this);
    check->setProgram(QStringLiteral("systemctl"));
    check->setArguments({QStringLiteral("is-active"), QStringLiteral("sunshine")});
    check->setProcessChannelMode(QProcess::MergedChannels);
    connect(check, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, check, then](int, QProcess::ExitStatus) {
        const QByteArray out = check->readAll().trimmed();
        check->deleteLater();
        if (out != QByteArrayLiteral("active")) {
            then(); // 系统服务本来就没跑
            return;
        }
        auto *stop = new QProcess(this);
        stop->setProgram(QStringLiteral("sudo"));
        stop->setArguments({QStringLiteral("-n"), QStringLiteral("systemctl"),
                            QStringLiteral("stop"), QStringLiteral("sunshine")});
        stop->setProcessChannelMode(QProcess::MergedChannels);
        connect(stop, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, stop, then](int, QProcess::ExitStatus) {
            stop->deleteLater();
            then();
        });
        stop->start();
    });
    check->start();
#endif
}

void SunshineHost::pollPort(int attempt)
{
    if (!m_proc || m_proc->state() == QProcess::NotRunning) {
        finishToggle(true, false, QStringLiteral("被控组件启动失败"));
        return;
    }
    if (attempt >= 60) {
        stopHost();
        finishToggle(true, false, QStringLiteral("被控组件没有就绪，见 %1").arg(logPath()));
        return;
    }

    auto *sock = new QTcpSocket(this);
    connect(sock, &QTcpSocket::connected, this, [this, sock] {
        sock->disconnect(this);
        sock->deleteLater();
        m_portUp = true;
        finishToggle(true, true, QString());
    });
    connect(sock, &QTcpSocket::errorOccurred, this,
            [this, sock, attempt](QAbstractSocket::SocketError) {
        sock->deleteLater();
        QTimer::singleShot(250, this, [this, attempt] { pollPort(attempt + 1); });
    });
    sock->connectToHost(QStringLiteral("127.0.0.1"), 47989);
}

void SunshineHost::finishToggle(bool on, bool ok, const QString &error)
{
    m_busy = false;
    if (!ok)
        m_lastError = error;
    if (!on)
        m_portUp = false;
    emit changed();
    emit toggleFinished(on, ok, error);
}

bool SunshineHost::startHost(QString *detail)
{
    const QString exe = binary();
    if (exe.isEmpty()) {
        *detail = QStringLiteral("缺少 sunshine 组件");
        return false;
    }

    QDir().mkpath(QFileInfo(logPath()).absolutePath());
    rotateIfLarge(logPath(), 10 * 1024 * 1024);

    m_proc = new QProcess(this);
    m_proc->setProgram(exe);
    // system_tray=false：被控端由主程序托管，不再单独占一个系统托盘图标
    m_proc->setArguments({configPath(), QStringLiteral("system_tray=false")});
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
    return true;
}

void SunshineHost::stopHost()
{
    if (m_proc) {
        QProcess *proc = m_proc;
        m_proc = nullptr;
        proc->disconnect(this);
        if (proc->state() == QProcess::NotRunning) {
            proc->deleteLater();
        } else {
            connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    proc, &QObject::deleteLater);
            proc->terminate();
            QTimer::singleShot(3000, proc, [proc] {
                if (proc->state() != QProcess::NotRunning)
                    proc->kill();
            });
        }
    }
    m_portUp = false;
}

void SunshineHost::shutdown()
{
    if (!m_proc)
        return;
    QProcess *proc = m_proc;
    m_proc = nullptr;
    proc->disconnect(this);
    proc->terminate();
    if (!proc->waitForFinished(3000)) {
        proc->kill();
        proc->waitForFinished(1000);
    }
    proc->deleteLater();
    m_portUp = false;
}

void SunshineHost::setEnabled(bool on)
{
    if (m_busy)
        return;

    m_lastError.clear();
    if (!on) {
        stopHost();
        m_busy = false;
        m_portUp = false;
        emit changed();
        emit toggleFinished(false, true, QString());
        return;
    }

    m_busy = true;
    QString detail;
    // 先备好凭据再动系统服务：没登录/没口令时不要影响机器上已有的 Sunshine
    if (!ensureCredentials(&detail)) {
        finishToggle(true, false, detail);
        return;
    }
    stopSystemServiceAsync([this] {
        QString err;
        if (!startHost(&err)) {
            finishToggle(true, false, err);
            return;
        }
        pollPort(0);
    });
}
