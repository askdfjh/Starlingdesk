#include "PlatformPermissions.h"

#include <QDesktopServices>
#include <QString>
#include <QUrl>

#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>

namespace PlatformPermissions {

Status query()
{
    Status s;
    if (@available(macOS 10.15, *)) {
        s.screenRecording = CGPreflightScreenCaptureAccess();
    } else {
        s.screenRecording = true;
    }
    s.accessibility = AXIsProcessTrusted();
    return s;
}

void requestScreenRecording()
{
    if (@available(macOS 10.15, *)) {
        CGRequestScreenCaptureAccess();
    }
    QDesktopServices::openUrl(QUrl(QStringLiteral(
        "x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture")));
}

void openAccessibilitySettings()
{
    QDesktopServices::openUrl(QUrl(QStringLiteral(
        "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")));
}

void openNetworkSettings()
{
    if (!QDesktopServices::openUrl(QUrl(QStringLiteral(
            "x-apple.systempreferences:com.apple.Network-Settings.extension")))) {
        QDesktopServices::openUrl(QUrl(QStringLiteral(
            "x-apple.systempreferences:com.apple.preference.network")));
    }
}

} // namespace PlatformPermissions
