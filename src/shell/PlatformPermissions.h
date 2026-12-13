#pragma once

#include <QtGlobal>

namespace PlatformPermissions {

// 仅 macOS 需要系统 TCC 权限检查；Win/Linux 恒返回 false
inline bool needsSystemPermissionCheck()
{
#ifdef Q_OS_MACOS
    return true;
#else
    return false;
#endif
}

struct Status {
    bool screenRecording = true;
    bool accessibility = true;
};

Status query();
void requestScreenRecording();
void openAccessibilitySettings();
void openNetworkSettings();

#ifndef Q_OS_MACOS
inline Status query() { return {}; }
inline void requestScreenRecording() {}
inline void openAccessibilitySettings() {}
inline void openNetworkSettings() {}
#endif

} // namespace PlatformPermissions
