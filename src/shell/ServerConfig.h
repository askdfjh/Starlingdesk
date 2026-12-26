#pragma once

#include <QByteArray>
#include <QString>

// 服务器配置：本机 server.conf 与对外分享的 starlingdesk.conf 共用同一套解析。
// 加解密只用 Qt 自带能力（HMAC-SHA256 流加密 + Encrypt-then-MAC），不引入第三方库。
struct ParsedServerConfig {
    QString server;
    QString invite;
    QString ticket;
    bool encrypted = false;
};

namespace ServerConfig {

// AppConfigLocation/server.conf（与 QStandardPaths 实际返回一致）
// Windows: %LOCALAPPDATA%\Starlingdesk\server.conf
// Linux:   ~/.config/Starlingdesk/server.conf
// macOS:   ~/Library/Preferences/Starlingdesk/server.conf
QString serverConfigPath();

// 规范化地址：去不可见字符/全角冒号、补 https://、去末尾斜杠，并对协议、host、
// userinfo、query/fragment 做严格校验（localhost/127.0.0.1 或 RD_INSECURE_SERVER 允许 http）
QString normalizeServerUrl(const QString &raw, QString *error);

// 展示用域名（host:port）；空配置返回空串
QString serverDisplay(const QString &url);

// 读取并检查待导入的文件：必须是普通文件且 1 B ~ 16 KB
bool inspectConfigFile(const QString &filePath, QByteArray *rawOut, bool *encrypted,
                       QString *error);

// 兼容单行 URL 与 server=/invite= 键值对两种明文格式
bool parsePlainConfig(const QByteArray &raw, ParsedServerConfig *out, QString *error);

// passphrase 为空导出明文；否则导出 STARLINGDESK-CONF-V1-ENC 加密块
QByteArray encryptConfig(const ParsedServerConfig &cfg, const QString &passphrase,
                         QString *error);
bool decryptConfig(const QByteArray &raw, const QString &passphrase, ParsedServerConfig *out,
                   QString *error);

// 分享口令（starlingdesk://v1/p_... 明文 或 starlingdesk://v1/e_... 加密）
// 支持从微信/QQ 整段聊天文字中自动提取口令
QString extractShareToken(const QString &text);
QString encodeShareToken(const ParsedServerConfig &cfg, const QString &passphrase,
                         QString *error);
bool inspectShareToken(const QString &text, QString *tokenOut, bool *encrypted, QString *error);
bool decodeShareToken(const QString &token, const QString &passphrase, ParsedServerConfig *out,
                      QString *error);

// 以本用户读写权限（0600）写入本机配置目录
bool saveLocalServerConfig(const ParsedServerConfig &cfg, QString *error);
// 只读本机 server.conf，未配置或损坏时返回空串
QString localServerUrl();

// 环境变量 → 本机 server.conf → 编译期注入（占位域名视为未配置）
QString loadConfiguredServerUrl();
bool isServerConfigured();

// 首次启动兜底：可执行程序同目录的 server.conf / starlingdesk.starling 自动导入到本机配置目录
void importBundledServerConfig();

} // namespace ServerConfig
