#ifndef LOGGER_H
#define LOGGER_H

#include <QString>

// ═════════════════════════════════════════════════════════════════════════════
// 日志：按天一个文件（SchoolClock_2026-12-11.log，UTF-8），单个文件超过 8 MB 续写 _2、_3…，
// 只保留最近 14 天。目录与级别在设置“日志”页选择（AppSettings::logDirMode / logLevel）：
//   系统      %LOCALAPPDATA%\SchoolClock\Logs
//   程序文件夹 exe 旁边的 Logs（装在只读位置写不进去时自动退回系统目录，并说明原因）
//   自定义    用户选的文件夹（同上，写不进去就退回系统目录）
// 线程安全：取帧线程、鼠标钩子线程也可以写。Qt 自己的 qDebug / qWarning 也记进来
// ═════════════════════════════════════════════════════════════════════════════
namespace Log {

enum Level { Off = 0, Error = 1, Warning = 2, Info = 3, Debug = 4 };

void init();        // 启动时调用一次（QApplication 之后）
void reconfigure(); // 日志目录 / 级别改了：按新设置重新打开
void shutdown();

bool isEnabled(Level level);
void write(Level level, const char *category, const QString &message);
inline void error(const char *category, const QString &message) { write(Error, category, message); }
inline void warning(const char *category, const QString &message) { write(Warning, category, message); }
inline void info(const char *category, const QString &message) { write(Info, category, message); }
inline void debug(const char *category, const QString &message) { write(Debug, category, message); }

// 某种目录设置对应的文件夹（不创建）
QString directoryFor(int mode, const QString &customDir);
// 当前实际写入的文件夹 / 文件（级别为“关闭”时文件为空）
QString currentDirectory();
QString currentFile();
// 所选目录写不进去、退回系统目录的原因（空 = 正常）
QString fallbackReason();
int retentionDays();

} // namespace Log

#endif // LOGGER_H
