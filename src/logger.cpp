#include "logger.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QSysInfo>

#include "appsettings.h"

namespace {

constexpr qint64 kMaxFileBytes = 8 * 1024 * 1024;
constexpr int kRetentionDays = 14;

struct State
{
    QMutex mutex;
    bool initialized = false;
    int level = Log::Info;
    QString dir;      // 实际写入的目录
    QString fallback; // 退回系统目录的原因
    QFile file;
    QDate day;
    int part = 1;
    QtMessageHandler previous = nullptr;
};

State &state()
{
    static State s;
    return s;
}

thread_local bool t_inWrite = false; // 写日志时 Qt 又报警告：直接丢掉，免得递归

const char *levelName(int level)
{
    switch (level) {
    case Log::Error:
        return "ERROR";
    case Log::Warning:
        return "WARN ";
    case Log::Info:
        return "INFO ";
    default:
        return "DEBUG";
    }
}

QString systemDir()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation); // %LOCALAPPDATA%
    if (base.isEmpty())
        base = QDir::homePath();
    return QDir(base).filePath(QStringLiteral("SchoolClock/Logs"));
}

bool ensureWritable(const QString &dir)
{
    if (dir.isEmpty() || !QDir().mkpath(dir))
        return false;
    QFile probe(QDir(dir).filePath(QStringLiteral(".write_test")));
    if (!probe.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    probe.close();
    probe.remove();
    return true;
}

QString fileFor(const QString &dir, const QDate &day, int part)
{
    const QString base = QStringLiteral("SchoolClock_%1").arg(day.toString(QStringLiteral("yyyy-MM-dd")));
    return QDir(dir).filePath(part <= 1 ? base + QStringLiteral(".log") : base + QStringLiteral("_%1.log").arg(part));
}

// 删掉超过保留期的旧日志（只动本程序的文件）
void prune(const QString &dir)
{
    const QDateTime cutoff = QDateTime::currentDateTime().addDays(-kRetentionDays);
    const QFileInfoList old =
        QDir(dir).entryInfoList({QStringLiteral("SchoolClock_*.log")}, QDir::Files, QDir::Time | QDir::Reversed);
    for (const QFileInfo &fi : old) {
        if (fi.lastModified() < cutoff)
            QFile::remove(fi.absoluteFilePath());
    }
}

// 调用方持锁
void openLocked(State &s)
{
    s.file.close();
    if (s.level == Log::Off || s.dir.isEmpty())
        return;
    s.day = QDate::currentDate();
    s.part = 1;
    for (;;) {
        s.file.setFileName(fileFor(s.dir, s.day, s.part));
        if (!s.file.exists() || s.file.size() < kMaxFileBytes || s.part >= 99)
            break;
        ++s.part;
    }
    if (!s.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    const QByteArray header = QStringLiteral("──── %1  SchoolClock %2  (Qt %3, %4)\n")
                                  .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                                       QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion()),
                                       QSysInfo::prettyProductName())
                                  .toUtf8();
    s.file.write(header);
    s.file.flush();
}

void resolveLocked(State &s)
{
    s.level = AppSettings::logLevel();
    const int mode = AppSettings::logDirMode();
    const QString want = Log::directoryFor(mode, AppSettings::logCustomDir());
    s.fallback.clear();
    if (s.level == Log::Off) {
        s.dir = want;
        return;
    }
    if (ensureWritable(want)) {
        s.dir = want;
    } else {
        s.dir = systemDir();
        s.fallback = want.isEmpty() ? QStringLiteral("no folder chosen") : QStringLiteral("cannot write to %1").arg(QDir::toNativeSeparators(want));
        ensureWritable(s.dir);
    }
    prune(s.dir);
}

void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    int level = Log::Debug;
    switch (type) {
    case QtInfoMsg:
        level = Log::Info;
        break;
    case QtWarningMsg:
        level = Log::Warning;
        break;
    case QtCriticalMsg:
    case QtFatalMsg:
        level = Log::Error;
        break;
    default:
        break;
    }
    const char *cat = context.category && qstrcmp(context.category, "default") != 0 ? context.category : "qt";
    Log::write(Log::Level(level), cat, msg);
    if (QtMessageHandler prev = state().previous)
        prev(type, context, msg);
}

} // namespace

namespace Log {

void init()
{
    State &s = state();
    {
        QMutexLocker lock(&s.mutex);
        if (s.initialized)
            return;
        s.initialized = true;
        resolveLocked(s);
        openLocked(s);
    }
    s.previous = qInstallMessageHandler(messageHandler);
    if (!s.fallback.isEmpty())
        warning("log", QStringLiteral("log folder unusable (%1); writing to %2").arg(s.fallback, QDir::toNativeSeparators(s.dir)));
}

void reconfigure()
{
    State &s = state();
    QString fallback, dir;
    int level = Off;
    {
        QMutexLocker lock(&s.mutex);
        if (!s.initialized)
            return;
        resolveLocked(s);
        openLocked(s);
        fallback = s.fallback;
        dir = s.dir;
        level = s.level;
    }
    info("log", QStringLiteral("log settings: level %1, folder %2").arg(level).arg(QDir::toNativeSeparators(dir)));
    if (!fallback.isEmpty())
        warning("log", QStringLiteral("log folder unusable (%1); writing to %2").arg(fallback, QDir::toNativeSeparators(dir)));
}

void shutdown()
{
    State &s = state();
    if (s.previous || s.initialized)
        qInstallMessageHandler(s.previous);
    QMutexLocker lock(&s.mutex);
    s.file.close();
    s.initialized = false;
}

bool isEnabled(Level level)
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.initialized && level != Off && level <= s.level;
}

void write(Level level, const char *category, const QString &message)
{
    if (level == Off || t_inWrite)
        return;
    State &s = state();
    t_inWrite = true;
    {
        QMutexLocker lock(&s.mutex);
        if (s.initialized && level <= s.level) {
            if (s.day != QDate::currentDate()) {
                openLocked(s); // 过了零点：换成新一天的文件
            } else if (s.file.isOpen() && s.file.size() >= kMaxFileBytes && s.part < 99) {
                s.file.close(); // 当天的文件写满了：续写下一个
                ++s.part;
                s.file.setFileName(fileFor(s.dir, s.day, s.part));
                if (!s.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
                    s.file.close(); // 打不开就不写（下面 isOpen 为假），下次换天再试
            }
            if (s.file.isOpen()) {
                const QString line = QStringLiteral("%1 %2 [%3] %4\n")
                                         .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
                                              QLatin1String(levelName(level)), QLatin1String(category), message);
                s.file.write(line.toUtf8());
                s.file.flush();
            }
        }
    }
    t_inWrite = false;
}

QString directoryFor(int mode, const QString &customDir)
{
    switch (mode) {
    case AppSettings::LogDirApp:
        return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("Logs"));
    case AppSettings::LogDirCustom:
        return customDir.isEmpty() ? QString() : QDir::cleanPath(customDir);
    default:
        return systemDir();
    }
}

QString currentDirectory()
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.dir;
}

QString currentFile()
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.file.isOpen() ? s.file.fileName() : QString();
}

QString fallbackReason()
{
    State &s = state();
    QMutexLocker lock(&s.mutex);
    return s.fallback;
}

int retentionDays()
{
    return kRetentionDays;
}

} // namespace Log
