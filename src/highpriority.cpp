#include "highpriority.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QSettings>
#include <QString>

#include "appsettings.h"
#include "autostart.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

const QString kTaskName = QStringLiteral("SchoolClockHighPriority");
const QString kBeforeHighPriorityValue = QStringLiteral("AutoStartBeforeHighPriority");

bool taskExists()
{
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(QStringLiteral("schtasks.exe"),
               {QStringLiteral("/Query"), QStringLiteral("/TN"), kTaskName});
    if (!proc.waitForFinished(8000))
        return false;
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

// 以管理员身份执行并等待结束；返回进程退出码，-1 表示 UAC 被取消或启动失败
int runElevated(const QString &file, const QString &arguments)
{
#ifdef Q_OS_WIN
    const QString nativeFile = QDir::toNativeSeparators(file);
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = reinterpret_cast<LPCWSTR>(nativeFile.utf16());
    sei.lpParameters = arguments.isEmpty()
                           ? nullptr
                           : reinterpret_cast<LPCWSTR>(arguments.utf16());
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei))
        return -1;

    DWORD code = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 60000);
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
    }
    return static_cast<int>(code);
#else
    Q_UNUSED(file)
    Q_UNUSED(arguments)
    return -1;
#endif
}

QString taskXml()
{
    const QString exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const QString user = qEnvironmentVariable("USERDOMAIN") + QLatin1Char('\\')
                         + qEnvironmentVariable("USERNAME");

    return QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <RegistrationInfo>\n"
        "    <Description>SchoolClock 高优先级启动</Description>\n"
        "  </RegistrationInfo>\n"
        "  <Triggers>\n"
        "    <LogonTrigger>\n"
        "      <Enabled>true</Enabled>\n"
        "    </LogonTrigger>\n"
        "  </Triggers>\n"
        "  <Principals>\n"
        "    <Principal id=\"Author\">\n"
        "      <UserId>%1</UserId>\n"
        "      <LogonType>InteractiveToken</LogonType>\n"
        "      <RunLevel>HighestAvailable</RunLevel>\n"
        "    </Principal>\n"
        "  </Principals>\n"
        "  <Settings>\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n"
        "    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n"
        "    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n"
        "    <AllowHardTerminate>true</AllowHardTerminate>\n"
        "    <StartWhenAvailable>false</StartWhenAvailable>\n"
        "    <RunOnlyIfNetworkAvailable>false</RunOnlyIfNetworkAvailable>\n"
        "    <IdleSettings>\n"
        "      <StopOnIdleEnd>false</StopOnIdleEnd>\n"
        "      <RestartOnIdle>false</RestartOnIdle>\n"
        "    </IdleSettings>\n"
        "    <AllowStartOnDemand>true</AllowStartOnDemand>\n"
        "    <Enabled>true</Enabled>\n"
        "    <Hidden>false</Hidden>\n"
        "    <RunOnlyIfIdle>false</RunOnlyIfIdle>\n"
        "    <WakeToRun>false</WakeToRun>\n"
        "    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n"
        "  </Settings>\n"
        "  <Actions Context=\"Author\">\n"
        "    <Exec>\n"
        "      <Command>%2</Command>\n"
        "    </Exec>\n"
        "  </Actions>\n"
        "</Task>\n").arg(user.toHtmlEscaped(), exe.toHtmlEscaped());
}

bool createTask()
{
    const QString xmlPath = QDir::tempPath() + QStringLiteral("/SchoolClockHighPriority.xml");
    QFile file(xmlPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;

    // 计划任务 XML 必须是带 BOM 的 UTF-16LE
    const QString xml = taskXml();
    QByteArray payload;
    payload.append('\xFF');
    payload.append('\xFE');
    payload.append(reinterpret_cast<const char *>(xml.utf16()), xml.size() * 2);
    file.write(payload);
    file.close();

    const QString args = QStringLiteral("/Create /TN \"%1\" /XML \"%2\" /F")
                             .arg(kTaskName, QDir::toNativeSeparators(xmlPath));
    const int code = runElevated(QStringLiteral("schtasks.exe"), args);
    QFile::remove(xmlPath);
    return code == 0 && taskExists();
}

bool deleteTask()
{
    const QString args = QStringLiteral("/Delete /TN \"%1\" /F").arg(kTaskName);
    const int code = runElevated(QStringLiteral("schtasks.exe"), args);
    return code == 0 || !taskExists();
}

} // namespace

bool isHighPriorityEnabled()
{
    return taskExists();
}

bool enableHighPriority()
{
    QSettings appSettings(AppSettings::settingsKey(), QSettings::NativeFormat);

    // 高优先级任务接管登录启动：先记下普通自启动的意图并移除 Run 键，避免启动两个实例
    appSettings.setValue(kBeforeHighPriorityValue, isAutoStartEnabled() ? 1 : 0);
    setAutoStartEnabled(false);
    if (!createTask()) {
        if (appSettings.value(kBeforeHighPriorityValue).toInt() == 1)
            setAutoStartEnabled(true);
        appSettings.remove(kBeforeHighPriorityValue);
        return false;
    }
    return true;
}

bool disableHighPriority(bool restoreAutoStart)
{
    if (!deleteTask())
        return false;

    QSettings appSettings(AppSettings::settingsKey(), QSettings::NativeFormat);
    if (restoreAutoStart && appSettings.value(kBeforeHighPriorityValue, 0).toInt() == 1)
        setAutoStartEnabled(true);
    appSettings.remove(kBeforeHighPriorityValue);
    return true;
}
