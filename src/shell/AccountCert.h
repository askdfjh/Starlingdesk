#pragma once

#include <QString>

// 同账号统一客户端证书（与安卓 AccountCertGenerator.kt 字节级一致的确定性 RSA-2048 自签证书）。
// 纯本地整数运算（SHA-256 DRBG + 固定基 Miller-Rabin + Montgomery 模幂 + PKCS#1 v1.5 数学签名），
// 不启动外部 openssl/moonlight 进程，也不依赖 OpenSSL 库链接。
namespace AccountCert {

struct Identity {
    QString certPem;
    QString keyPem;
    bool ok = false;
};

Identity derive(const QString &pairKey);

} // namespace AccountCert
