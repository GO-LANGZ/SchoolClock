#include "autostart.h"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>

namespace {
// 开机自启动注册在当前用户的 Run 键，随登录自动启动
const QString kAutoStartKey = QStringLiteral(
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString kAutoStartValueName = QStringLiteral("SchoolClock");
} // namespace

bool isAutoStartEnabled()
{
    const QSettings settings(kAutoStartKey, QSettings::NativeFormat);
    return settings.contains(kAutoStartValueName);
}

void setAutoStartEnabled(bool enabled)
{
    QSettings settings(kAutoStartKey, QSettings::NativeFormat);
    if (enabled) {
        // Run 键由资源管理器交给 CreateProcess，路径必须是原生反斜杠且带引号（含空格）
        const QString exePath = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        settings.setValue(kAutoStartValueName, QStringLiteral("\"%1\"").arg(exePath));
    } else {
        settings.remove(kAutoStartValueName);
    }
}
