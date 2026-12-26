#include "ServerConfig.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace {

// 控制面默认地址由构建脚本注入（private/server-url.txt）；占位域名视为未配置
#ifndef RD_DEFAULT_LOGIN_SERVER
#define RD_DEFAULT_LOGIN_SERVER "https://your-server.example.com:8443"
#endif

constexpr char kEncHeader[] = "STARLINGDESK-CONF-V1-ENC";
constexpr int kSaltLen = 16;
constexpr int kIvLen = 16;
constexpr int kTagLen = 32;
constexpr int kKeyLen = 64; // encKey(32) || macKey(32)
constexpr int kIterations = 100000;
constexpr qint64 kMaxConfigBytes = 16384;

QByteArray hmacSha256(const QByteArray &key, const QByteArray &data)
{
    QMessageAuthenticationCode mac(QCryptographicHash::Sha256, key);
    mac.addData(data);
    return mac.result();
}

// 标准 PBKDF2-HMAC-SHA256：100,000 次迭代，用 Qt 自带的 HMAC 实现，无需 OpenSSL
QByteArray pbkdf2Sha256(const QByteArray &pass, const QByteArray &salt, int iterations, int dkLen)
{
    QByteArray out;
    out.reserve(dkLen);
    quint32 block = 1;
    while (out.size() < dkLen) {
        QByteArray input = salt;
        const char be[4] = {char((block >> 24) & 0xff), char((block >> 16) & 0xff),
                            char((block >> 8) & 0xff), char(block & 0xff)};
        input.append(be, 4);

        QByteArray u = hmacSha256(pass, input);
        QByteArray t = u;
        for (int i = 1; i < iterations; ++i) {
            u = hmacSha256(pass, u);
            for (int j = 0; j < t.size(); ++j)
                t[j] = char(t.at(j) ^ u.at(j));
        }
        out.append(t);
        ++block;
    }
    return out.left(dkLen);
}

// keystream_i = HMAC-SHA256(encKey, iv || uint32_be(i))，与明文异或
QByteArray applyKeystream(const QByteArray &key, const QByteArray &iv, const QByteArray &data)
{
    QByteArray out(data.size(), '\0');
    quint32 counter = 1;
    int off = 0;
    while (off < data.size()) {
        QByteArray input = iv;
        const char be[4] = {char((counter >> 24) & 0xff), char((counter >> 16) & 0xff),
                            char((counter >> 8) & 0xff), char(counter & 0xff)};
        input.append(be, 4);
        const QByteArray ks = hmacSha256(key, input);
        const int n = qMin(ks.size(), data.size() - off);
        for (int i = 0; i < n; ++i)
            out[off + i] = char(data.at(off + i) ^ ks.at(i));
        off += n;
        ++counter;
    }
    return out;
}

bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    if (a.size() != b.size())
        return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

QByteArray randomBytes(int n)
{
    QByteArray out(n, '\0');
    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 0; i < n; ++i)
        out[i] = char(rng->bounded(256));
    return out;
}

QByteArray plainBytes(const ParsedServerConfig &cfg)
{
    QByteArray out = "server=" + cfg.server.toUtf8() + "\n";
    if (!cfg.invite.isEmpty())
        out += "invite=" + cfg.invite.toUtf8() + "\n";
    if (!cfg.ticket.isEmpty())
        out += "ticket=" + cfg.ticket.toUtf8() + "\n";
    return out;
}

bool looksEncrypted(const QByteArray &raw)
{
    QByteArray copy = raw;
    if (copy.startsWith("\xEF\xBB\xBF"))
        copy.remove(0, 3);
    return copy.trimmed().startsWith(kEncHeader);
}

QString compiledServerUrl()
{
    const QString raw = QString::fromLatin1(RD_DEFAULT_LOGIN_SERVER).trimmed();
    if (raw.isEmpty() || raw.contains(QStringLiteral("your-server.example.com")))
        return QString();
    QString error;
    return ServerConfig::normalizeServerUrl(raw, &error);
}

} // namespace

namespace ServerConfig {

QString serverConfigPath()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        return QDir::homePath() + QStringLiteral("/.config/Starlingdesk/server.conf");
    return dir + QStringLiteral("/server.conf");
}

QString normalizeServerUrl(const QString &raw, QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return QString();
    };

    QString text = raw;
    // 从微信/记事本复制常带全角冒号、零宽字符与换行
    text.replace(QChar(0xFF1A), QLatin1Char(':'));
    text.remove(QChar(0x200B));
    text.remove(QChar(0x200C));
    text.remove(QChar(0x200D));
    text.remove(QChar(0xFEFF));
    text.remove(QChar(0x00A0));
    text.replace(QLatin1Char('\r'), QLatin1Char(' '));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.replace(QLatin1Char('\t'), QLatin1Char(' '));
    text = text.trimmed();
    if (text.isEmpty())
        return fail(QStringLiteral("请填写服务器地址"));
    if (text.contains(QLatin1Char(' ')) || text.contains(QChar(0x3000)))
        return fail(QStringLiteral("服务器地址不能包含空格"));

    const int schemeSep = text.indexOf(QStringLiteral("://"));
    if (schemeSep < 0) {
        text.prepend(QStringLiteral("https://"));
    } else {
        const QString scheme = text.left(schemeSep).toLower();
        if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https"))
            return fail(QStringLiteral("仅支持 http/https 服务器地址"));
    }
    while (text.endsWith(QLatin1Char('/')))
        text.chop(1);

    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty())
        return fail(QStringLiteral("服务器地址格式不正确"));
    if (!url.userInfo().isEmpty())
        return fail(QStringLiteral("地址里不要带账号密码"));
    if (url.hasQuery() || url.hasFragment())
        return fail(QStringLiteral("地址里不要带查询参数或锚点"));

    const QString host = url.host().toLower();
    const bool localHost = host == QStringLiteral("localhost")
        || host == QStringLiteral("127.0.0.1") || host == QStringLiteral("::1");
    if (url.scheme() == QStringLiteral("http") && !localHost
        && !qEnvironmentVariableIsSet("RD_INSECURE_SERVER")) {
        return fail(QStringLiteral("请使用 https 地址"));
    }

    QString path = url.path();
    while (path.size() > 1 && path.endsWith(QLatin1Char('/')))
        path.chop(1);

    QString out = url.scheme() + QStringLiteral("://") + host;
    if (url.port() != -1)
        out += QLatin1Char(':') + QString::number(url.port());
    if (path != QStringLiteral("/"))
        out += path;
    if (error)
        error->clear();
    return out;
}

QString serverDisplay(const QString &url)
{
    if (url.isEmpty())
        return QString();
    const QUrl u(url);
    if (!u.isValid() || u.host().isEmpty())
        return url;
    QString out = u.host();
    if (u.port() != -1)
        out += QLatin1Char(':') + QString::number(u.port());
    return out;
}

bool inspectConfigFile(const QString &filePath, QByteArray *rawOut, bool *encrypted,
                       QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };

    const QFileInfo info(filePath);
    if (!info.isFile())
        return fail(QStringLiteral("请选择配置文件（starlingdesk.conf）"));
    if (info.size() <= 0 || info.size() > kMaxConfigBytes)
        return fail(QStringLiteral("文件无效或尚未在微信中下载完成"));

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("无法读取文件：%1").arg(file.errorString()));
    const QByteArray raw = file.readAll();
    file.close();
    if (raw.isEmpty())
        return fail(QStringLiteral("文件无效或尚未在微信中下载完成"));

    if (rawOut)
        *rawOut = raw;
    if (encrypted)
        *encrypted = looksEncrypted(raw);
    if (error)
        error->clear();
    return true;
}

bool parsePlainConfig(const QByteArray &raw, ParsedServerConfig *out, QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (!out)
        return fail(QStringLiteral("内部错误"));

    QString text = QString::fromUtf8(raw);
    text.remove(QChar(0xFEFF));
    text = text.trimmed();
    if (text.isEmpty())
        return fail(QStringLiteral("配置文件为空"));

    QString server;
    QString invite;
    QString ticket;
    bool sawKey = false;
    const QStringList lines = text.split(QRegularExpression(QStringLiteral("[\r\n]+")),
                                         Qt::SkipEmptyParts);
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) {
            sawKey = true;
            const QString key = line.left(eq).trimmed().toLower();
            const QString value = line.mid(eq + 1).trimmed();
            if (key == QStringLiteral("server") || key == QStringLiteral("host")
                || key == QStringLiteral("url") || key == QStringLiteral("address")) {
                server = value;
            } else if (key == QStringLiteral("invite") || key == QStringLiteral("code")
                       || key == QStringLiteral("invitecode")) {
                invite = value;
            } else if (key == QStringLiteral("ticket") || key == QStringLiteral("loginticket")) {
                ticket = value;
            }
            continue;
        }
        if (!sawKey && server.isEmpty())
            server = line; // 单行 URL
    }

    if (server.isEmpty())
        return fail(QStringLiteral("配置里没有服务器地址"));
    QString err;
    const QString normalized = normalizeServerUrl(server, &err);
    if (normalized.isEmpty())
        return fail(err.isEmpty() ? QStringLiteral("服务器地址格式不正确") : err);

    out->server = normalized;
    out->invite = invite.trimmed();
    out->ticket = ticket.trimmed();
    out->encrypted = false;
    if (error)
        error->clear();
    return true;
}

QByteArray encryptConfig(const ParsedServerConfig &cfg, const QString &passphrase, QString *error)
{
    const QByteArray plain = plainBytes(cfg);
    if (passphrase.isEmpty()) {
        if (error)
            error->clear();
        return plain;
    }

    const QByteArray salt = randomBytes(kSaltLen);
    const QByteArray iv = randomBytes(kIvLen);
    const QByteArray key = pbkdf2Sha256(passphrase.toUtf8(), salt, kIterations, kKeyLen);
    const QByteArray cipher = applyKeystream(key.left(32), iv, plain);

    QByteArray macInput(kEncHeader);
    macInput += salt;
    macInput += iv;
    macInput += cipher;
    const QByteArray tag = hmacSha256(key.mid(32, 32), macInput);

    QByteArray blob = salt + iv + cipher + tag;
    if (error)
        error->clear();
    return QByteArray(kEncHeader) + "\n" + blob.toBase64() + "\n";
}

bool decryptConfig(const QByteArray &raw, const QString &passphrase, ParsedServerConfig *out,
                   QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (!out)
        return fail(QStringLiteral("内部错误"));

    QByteArray body = raw;
    if (body.startsWith("\xEF\xBB\xBF"))
        body.remove(0, 3);
    body = body.trimmed();
    if (!body.startsWith(kEncHeader))
        return fail(QStringLiteral("这不是加密配置文件"));
    const int nl = body.indexOf('\n');
    if (nl < 0)
        return fail(QStringLiteral("配置文件已损坏"));

    QByteArray b64 = body.mid(nl + 1);
    b64.replace("\r", "");
    b64.replace("\n", "");
    b64.replace(" ", "");
    const QByteArray blob = QByteArray::fromBase64(b64);
    if (blob.size() < kSaltLen + kIvLen + 1 + kTagLen)
        return fail(QStringLiteral("配置文件已损坏"));

    const QByteArray salt = blob.left(kSaltLen);
    const QByteArray iv = blob.mid(kSaltLen, kIvLen);
    const QByteArray tag = blob.right(kTagLen);
    const QByteArray cipher = blob.mid(kSaltLen + kIvLen, blob.size() - kSaltLen - kIvLen - kTagLen);

    const QByteArray key = pbkdf2Sha256(passphrase.toUtf8(), salt, kIterations, kKeyLen);
    QByteArray macInput(kEncHeader);
    macInput += salt;
    macInput += iv;
    macInput += cipher;
    // 先验完整性再解密，密码错误与被篡改都会被这一步挡住
    if (!constantTimeEquals(tag, hmacSha256(key.mid(32, 32), macInput)))
        return fail(QStringLiteral("提取密码错误，或文件已被修改"));

    const QByteArray plain = applyKeystream(key.left(32), iv, cipher);
    QString err;
    if (!parsePlainConfig(plain, out, &err))
        return fail(err);
    out->encrypted = true;
    if (error)
        error->clear();
    return true;
}

QString extractShareToken(const QString &text)
{
    static const QRegularExpression re(
        QStringLiteral(R"(starlingdesk://v1/[pe]_[A-Za-z0-9_-]{8,4096})"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(text);
    return m.hasMatch() ? m.captured(0) : QString();
}

QString encodeShareToken(const ParsedServerConfig &cfg, const QString &passphrase, QString *error)
{
    const QByteArray plain = plainBytes(cfg);
    if (passphrase.isEmpty()) {
        if (error)
            error->clear();
        const QByteArray b64 = plain.toBase64(QByteArray::Base64UrlEncoding
                                              | QByteArray::OmitTrailingEquals);
        return QStringLiteral("starlingdesk://v1/p_") + QString::fromLatin1(b64);
    }

    const QByteArray salt = randomBytes(kSaltLen);
    const QByteArray iv = randomBytes(kIvLen);
    const QByteArray key = pbkdf2Sha256(passphrase.toUtf8(), salt, kIterations, kKeyLen);
    const QByteArray cipher = applyKeystream(key.left(32), iv, plain);

    QByteArray macInput(kEncHeader);
    macInput += salt;
    macInput += iv;
    macInput += cipher;
    const QByteArray tag = hmacSha256(key.mid(32, 32), macInput);

    const QByteArray blob = salt + iv + cipher + tag;
    if (error)
        error->clear();
    const QByteArray b64 = blob.toBase64(QByteArray::Base64UrlEncoding
                                         | QByteArray::OmitTrailingEquals);
    return QStringLiteral("starlingdesk://v1/e_") + QString::fromLatin1(b64);
}

bool inspectShareToken(const QString &text, QString *tokenOut, bool *encrypted, QString *error)
{
    const QString token = extractShareToken(text);
    if (token.isEmpty()) {
        if (error)
            *error = QStringLiteral("未找到有效的 Starlingdesk 分享口令");
        return false;
    }
    const QString prefix = QStringLiteral("starlingdesk://v1/");
    const QChar kind = token.mid(prefix.size(), 1).toLower().at(0);
    if (kind != QLatin1Char('p') && kind != QLatin1Char('e')) {
        if (error)
            *error = QStringLiteral("分享口令格式不受支持");
        return false;
    }
    if (tokenOut)
        *tokenOut = token;
    if (encrypted)
        *encrypted = (kind == QLatin1Char('e'));
    if (error)
        error->clear();
    return true;
}

bool decodeShareToken(const QString &token, const QString &passphrase, ParsedServerConfig *out,
                      QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (!out)
        return fail(QStringLiteral("内部错误"));

    QString clean;
    bool encrypted = false;
    QString err;
    if (!inspectShareToken(token, &clean, &encrypted, &err))
        return fail(err);

    const QString prefix = QStringLiteral("starlingdesk://v1/");
    const QByteArray payload = QByteArray::fromBase64(
        clean.mid(prefix.size() + 2).toLatin1(), QByteArray::Base64UrlEncoding);
    if (payload.isEmpty())
        return fail(QStringLiteral("分享口令已损坏"));

    if (!encrypted)
        return parsePlainConfig(payload, out, error);

    if (payload.size() < kSaltLen + kIvLen + 1 + kTagLen)
        return fail(QStringLiteral("分享口令已损坏"));

    const QByteArray salt = payload.left(kSaltLen);
    const QByteArray iv = payload.mid(kSaltLen, kIvLen);
    const QByteArray tag = payload.right(kTagLen);
    const QByteArray cipher = payload.mid(kSaltLen + kIvLen,
                                          payload.size() - kSaltLen - kIvLen - kTagLen);

    const QByteArray key = pbkdf2Sha256(passphrase.toUtf8(), salt, kIterations, kKeyLen);
    QByteArray macInput(kEncHeader);
    macInput += salt;
    macInput += iv;
    macInput += cipher;
    if (!constantTimeEquals(tag, hmacSha256(key.mid(32, 32), macInput)))
        return fail(QStringLiteral("提取密码错误，或口令不完整"));

    const QByteArray plain = applyKeystream(key.left(32), iv, cipher);
    if (!parsePlainConfig(plain, out, &err))
        return fail(err);
    out->encrypted = true;
    if (error)
        error->clear();
    return true;
}

bool saveLocalServerConfig(const ParsedServerConfig &cfg, QString *error)
{
    auto fail = [error](const QString &msg) {
        if (error)
            *error = msg;
        return false;
    };

    const QString path = serverConfigPath();
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return fail(QStringLiteral("无法创建配置目录"));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(QStringLiteral("无法写入配置：%1").arg(file.errorString()));
    // 配置只在本机生效，先收紧权限再落盘
    file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    const QByteArray data = plainBytes(cfg);
    const bool ok = file.write(data) == data.size();
    file.close();
    if (!ok)
        return fail(QStringLiteral("无法写入配置：%1").arg(file.errorString()));
    if (error)
        error->clear();
    return true;
}

QString localServerUrl()
{
    QFile file(serverConfigPath());
    if (!file.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray raw = file.readAll();
    file.close();
    if (raw.isEmpty() || looksEncrypted(raw))
        return QString();
    ParsedServerConfig cfg;
    QString error;
    if (!parsePlainConfig(raw, &cfg, &error))
        return QString();
    return cfg.server;
}

QString loadConfiguredServerUrl()
{
    const QString env = qEnvironmentVariable("RD_LOGIN_SERVER").trimmed();
    if (!env.isEmpty())
        return env;

    const QString local = localServerUrl();
    if (!local.isEmpty())
        return local;

    return compiledServerUrl();
}

bool isServerConfigured()
{
    return !loadConfiguredServerUrl().isEmpty();
}

void importBundledServerConfig()
{
    const QString target = serverConfigPath();
    if (QFileInfo::exists(target))
        return;

    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates{
        appDir + QStringLiteral("/server.conf"),
        appDir + QStringLiteral("/starlingdesk.starling"),
    };
    for (const QString &source : candidates) {
        const QFileInfo info(source);
        if (!info.isFile() || info.size() <= 0 || info.size() > kMaxConfigBytes)
            continue;
        QFile file(source);
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QByteArray raw = file.readAll();
        file.close();

        ParsedServerConfig cfg;
        QString error;
        if (parsePlainConfig(raw, &cfg, &error)) {
            saveLocalServerConfig(cfg, &error);
            return;
        }
    }
}

} // namespace ServerConfig
