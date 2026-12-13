#pragma once

#include <QFile>
#include <QFileInfo>
#include <QString>

// 日志超过上限就保留一份 .1，避免长期运行把磁盘撑爆
inline void rotateIfLarge(const QString &path, qint64 maxBytes)
{
    if (QFileInfo(path).size() < maxBytes)
        return;
    const QString backup = path + QStringLiteral(".1");
    QFile::remove(backup);
    QFile::rename(path, backup);
}
