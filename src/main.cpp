#include "clock_widget.h"

#include <QApplication>
#include <QIcon>
#include <QLockFile>
#include <QMessageBox>
#include <QDir>
#include <QGuiApplication>
#include <QScreen>
#include <QStandardPaths>
#include <QSysInfo>

#include "appsettings.h"
#include "logger.h"
#include "updater.h"

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

#ifndef SCHOOLCLOCK_VERSION
#define SCHOOLCLOCK_VERSION "dev"
#endif

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("SchoolClock"));
    QApplication::setApplicationVersion(QStringLiteral(SCHOOLCLOCK_VERSION));
#ifdef SCHOOLCLOCK_UPDATE_TEST
    // 自检构建：设置与单实例锁改用独立的键 / 文件，不碰正式安装
    if (!qEnvironmentVariableIsEmpty("SCHOOLCLOCK_TEST_SETTINGS"))
        AppSettings::setSettingsKeyForTesting(qEnvironmentVariable("SCHOOLCLOCK_TEST_SETTINGS"));
#endif
    // 日志最先打开（之后的设置迁移、启动过程都记得下来）；旧版设置一次性迁移到新键
    Log::init();
    AppSettings::migrate();
    // 程序图标（液态玻璃表盘）：多尺寸，任务栏 / 标题栏 / 高 DPI 各取最合适的一张
    QIcon appIcon;
    for (int size : {16, 24, 32, 48, 64, 128, 256})
        appIcon.addFile(QStringLiteral(":/assets/icon/app_%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(appIcon);
    // 时钟本体是 Tool 窗口，关闭设置对话框不应触发“最后一个窗口关闭即退出”
    QApplication::setQuitOnLastWindowClosed(false);
    // 下拉弹层的入场动画由玻璃下拉框自己做（果冻下落），关掉 Qt 自带的卷帘效果，
    // 两者叠加会让弹层先卷出来再被挪位
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo, false);

    // 单实例保护：锁文件放 TEMP；已存在实例（含僵尸锁）时提示并退出。
    // removeStaleLockFile 清理崩溃残留的锁，无需手动善后
    QString lockName = QStringLiteral("SchoolClockTest.lock");
#ifdef SCHOOLCLOCK_UPDATE_TEST
    if (!qEnvironmentVariableIsEmpty("SCHOOLCLOCK_TEST_LOCK"))
        lockName = qEnvironmentVariable("SCHOOLCLOCK_TEST_LOCK");
#endif
    const QString lockPath = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(lockName);
    QLockFile lock(lockPath);
    // 刚自动更新完由旧版本拉起：旧进程还在退出途中，多等它一会儿放开锁
    const bool afterUpdate = QCoreApplication::arguments().contains(QStringLiteral("--after-update"));
    if (!lock.tryLock(afterUpdate ? 20000 : 100)) {
        Log::info("app", QStringLiteral("another instance is already running; exiting"));
        QMessageBox::information(nullptr, QStringLiteral("SchoolClock"), TR("时钟已在运行。"));
        Log::shutdown();
        return 0;
    }

    // 上次更新时改名留下的旧 exe / DLL（当时正被占用）：现在可以删了
    Updater::cleanupAfterUpdate();
    if (afterUpdate)
        Log::info("app", QStringLiteral("started after update to %1").arg(QCoreApplication::applicationVersion()));

    if (QScreen *scr = QGuiApplication::primaryScreen())
        Log::info("app", QStringLiteral("start: %1 %2, screen %3x%4 @%5, language %6")
                             .arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion())
                             .arg(scr->geometry().width())
                             .arg(scr->geometry().height())
                             .arg(scr->devicePixelRatio())
                             .arg(AppSettings::language()));
    int rc = 0;
    {
        SchoolClock clock;
#ifdef SCHOOLCLOCK_UPDATE_TEST
        // 自检：不经界面走一遍 检查 → 下载 → 安装 → 重启
        Updater *selfTest = nullptr;
        if (QCoreApplication::arguments().contains(QStringLiteral("--selftest-update"))) {
            selfTest = new Updater(&app);
            QObject::connect(selfTest, &Updater::updateAvailable, selfTest, [selfTest] { selfTest->download(); });
            QObject::connect(selfTest, &Updater::changed, selfTest, [selfTest] {
                Log::info("selftest", QStringLiteral("state %1 %2/%3 %4")
                                          .arg(int(selfTest->state()))
                                          .arg(selfTest->received())
                                          .arg(selfTest->total())
                                          .arg(selfTest->errorText()));
                if (selfTest->state() == Updater::Failed || selfTest->state() == Updater::UpToDate)
                    QCoreApplication::exit(3);
            });
            selfTest->check();
        }
#endif
        rc = app.exec();
    }
    Log::info("app", QStringLiteral("exit (%1)").arg(rc));
    Log::shutdown();
    return rc;
}
