#include "schedule.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringConverter>
#include <QStringDecoder>

#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {

QString decodeText(const QByteArray &raw)
{
    if (raw.isEmpty())
        return QString();

    QByteArray data = raw;
    if (data.startsWith("\xEF\xBB\xBF"))
        data.remove(0, 3);

    // 依次尝试 utf-8-sig / gbk / utf-8
    QStringDecoder utf8(QStringConverter::Utf8);
    QString text = utf8.decode(data);
    if (!utf8.hasError())
        return text;

#ifdef Q_OS_WIN
    const int gbkLen = MultiByteToWideChar(936, 0,
                                           data.constData(), data.size(), nullptr, 0);
    if (gbkLen > 0) {
        QString gbk(gbkLen, Qt::Uninitialized);
        MultiByteToWideChar(936, 0, data.constData(), data.size(),
                            reinterpret_cast<wchar_t *>(gbk.data()), gbkLen);
        return gbk;
    }
#endif
    return QString::fromUtf8(data);
}

QTime parseTime(const QString &s)
{
    QString t = s.trimmed();
    if (t.isEmpty())
        return QTime();
    t.replace(QStringLiteral("："), QStringLiteral(":")); // 全角冒号（中文输入法下常见）

    // H（而非 HH）兼容单位数小时："7:30" 与 "07:30" 均可解析
    const QTime hm = QTime::fromString(t, "H:mm");
    if (hm.isValid())
        return hm;
    return QTime::fromString(t, "H:mm:ss");
}

// 候选课程表文件（按优先级）
QStringList candidatePaths()
{
    static const QStringList names = {
        QStringLiteral("schedule.csv"),
        QStringLiteral("课程表.xlsx - Sheet1.csv"),
        QStringLiteral("课程表.csv"),
    };
    const QString dir = QCoreApplication::applicationDirPath();
    QStringList paths;
    for (const QString &name : names)
        paths.append(dir + QDir::separator() + name);
    return paths;
}

bool readText(const QString &path, QString &text)
{
    if (!QFileInfo::exists(path))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    text = decodeText(file.readAll());
    return true;
}

// CSV 字段：含逗号 / 引号 / 换行时加引号（引号写两遍）
QString csvField(const QString &s)
{
    if (s.contains(u',') || s.contains(u'"') || s.contains(u'\n') || s.contains(u'\r')) {
        QString q = s;
        q.replace(QStringLiteral("\""), QStringLiteral("\"\""));
        return QStringLiteral("\"") + q + QStringLiteral("\"");
    }
    return s;
}

const QStringList &dayNames()
{
    static const QStringList names = {
        QStringLiteral("星期一"), QStringLiteral("星期二"), QStringLiteral("星期三"), QStringLiteral("星期四"),
        QStringLiteral("星期五"), QStringLiteral("星期六"), QStringLiteral("星期日"),
    };
    return names;
}

// 行首标签 → 星期（0=周一 … 6=周日，认不出返回 -1）。
// 认“星期一 / 周一 / 礼拜一 / Monday / Mon”，星期日也认“星期天 / 周天”
int weekdayFromLabel(const QString &raw)
{
    QString s = raw.trimmed().toLower();
    s.remove(u' ');
    if (s.isEmpty())
        return -1;
    static const QStringList english = {
        QStringLiteral("monday"),   QStringLiteral("tuesday"), QStringLiteral("wednesday"), QStringLiteral("thursday"),
        QStringLiteral("friday"),   QStringLiteral("saturday"), QStringLiteral("sunday"),
    };
    for (int d = 0; d < 7; ++d) {
        if (s == english[d] || s == english[d].left(3))
            return d;
    }
    static const QStringList prefixes = {QStringLiteral("星期"), QStringLiteral("礼拜"), QStringLiteral("周")};
    for (const QString &prefix : prefixes) {
        if (s.size() != prefix.size() + 1 || !s.startsWith(prefix))
            continue;
        const QChar c = s.at(prefix.size());
        if (c == u'天')
            return 6;
        const int idx = QStringLiteral("一二三四五六日").indexOf(c);
        if (idx >= 0)
            return idx;
    }
    return -1;
}

// 表格结构：第 2 行（行首不是星期名时）是各节的默认时间；行首是星期名的行是那一天。
// 一行都没有星期名的旧表按位置读：第 3 行起依次为周一、周二……
struct Layout
{
    const QStringList *shared = nullptr;
    const QStringList *day[7] = {};
    bool any() const
    {
        for (const QStringList *d : day) {
            if (d)
                return true;
        }
        return false;
    }
};

Layout classify(const QVector<QStringList> &rows)
{
    Layout l;
    bool labelled = false;
    for (int r = 1; r < rows.size(); ++r) {
        const int d = weekdayFromLabel(rows[r].value(0));
        if (d < 0)
            continue;
        labelled = true;
        if (!l.day[d])
            l.day[d] = &rows[r];
    }
    if (rows.size() >= 2 && weekdayFromLabel(rows[1].value(0)) < 0)
        l.shared = &rows[1];
    if (!labelled) {
        for (int d = 0; d < 7 && 2 + d < rows.size(); ++d)
            l.day[d] = &rows[2 + d];
    }
    return l;
}

int periodCount(const Layout &l)
{
    const auto pairs = [](const QStringList *r) { return r ? int(r->size()) / 2 : 0; }; // (列数 − 1 + 1) / 2
    int n = pairs(l.shared);
    for (const QStringList *d : l.day)
        n = std::max(n, pairs(d));
    return n;
}

// 某一天的第 j 节：课名在 1+2j 列；当天的时间在 2+2j 列（"7:50-8:45"），没写就用默认时间行
struct Slot
{
    QString name;
    QString own;   // 当天时间格的原文
    QTime start;
    QTime end;
    bool timed = false;
};

Slot slotAt(const Layout &l, const QStringList &day, int j)
{
    Slot s;
    s.name = day.value(1 + 2 * j).trimmed();
    s.own = day.value(2 + 2 * j).trimmed();
    if (Schedule::parseRange(s.own, &s.start, &s.end)) {
        s.timed = true;
    } else if (l.shared) {
        const QTime a = parseTime(l.shared->value(1 + 2 * j));
        const QTime b = parseTime(l.shared->value(2 + 2 * j));
        if (a.isValid() && b.isValid()) {
            s.start = a;
            s.end = b;
            s.timed = true;
        }
    }
    return s;
}

} // namespace

Schedule::Schedule()
    : m_days(7)
{
    for (const QString &path : candidatePaths()) {
        QString text;
        if (!readText(path, text))
            continue;
        parse(text);
        if (isValid())
            return;
    }
    m_days = QVector<QVector<ClassPeriod>>(7);
    m_valid = false;
}

Schedule::Schedule(NoScan)
    : m_days(7)
{
}

const QVector<ClassPeriod> &Schedule::day(int weekday) const
{
    static const QVector<ClassPeriod> empty;
    return (weekday >= 0 && weekday < m_days.size()) ? m_days[weekday] : empty;
}

bool Schedule::parseRange(const QString &text, QTime *start, QTime *end)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return false;
    static const QRegularExpression sep(QStringLiteral("\\s*(?:-|~|～|–|—|至|到)\\s*"));
    const QStringList parts = t.split(sep, Qt::SkipEmptyParts);
    if (parts.size() != 2)
        return false;
    const QTime a = parseTime(parts[0]);
    const QTime b = parseTime(parts[1]);
    if (!a.isValid() || !b.isValid())
        return false;
    if (start)
        *start = a;
    if (end)
        *end = b;
    return true;
}

QString Schedule::activeFilePath()
{
    for (const QString &path : candidatePaths()) {
        QString text;
        if (!readText(path, text))
            continue;
        Schedule probe{NoScan{}};
        probe.parse(text);
        if (probe.isValid())
            return path;
    }
    return QString();
}

QString Schedule::editTargetPath()
{
    const QString active = activeFilePath();
    if (!active.isEmpty())
        return active;
    const QStringList paths = candidatePaths();
    for (const QString &path : paths) {
        if (QFileInfo::exists(path))
            return path;
    }
    return paths.first();
}

ScheduleWeek Schedule::loadWeek()
{
    ScheduleWeek week(7);
    QString text;
    if (!readText(editTargetPath(), text))
        return week;
    const QVector<QStringList> rows = readCsv(text);
    const Layout l = classify(rows);
    if (!l.any())
        return week;
    const int n = periodCount(l);
    for (int d = 0; d < 7; ++d) {
        if (!l.day[d])
            continue;
        for (int j = 0; j < n; ++j) {
            const Slot s = slotAt(l, *l.day[d], j);
            // 有课名，或这一天单独写了这节的时间，才算这一天的一节
            // （旧表周五没课的第 11、12 节不会凭空出现在周五里）
            if (s.name.isEmpty() && s.own.isEmpty())
                continue;
            ScheduleEntry e;
            e.name = s.name;
            if (s.timed) {
                e.start = s.start.toString(QStringLiteral("H:mm"));
                e.end = s.end.toString(QStringLiteral("H:mm"));
            } else if (!s.own.isEmpty()) {
                e.start = s.own; // 写坏了的时间：原样交给编辑器，让用户改
            }
            week[d].append(e);
        }
    }
    return week;
}

bool Schedule::saveWeek(const ScheduleWeek &week, QString *error)
{
    int n = 0;
    for (int d = 0; d < 7; ++d)
        n = std::max(n, int(week.value(d).size()));

    QStringList header{QStringLiteral("课程")};
    QStringList shared{QStringLiteral("起止时间")};
    for (int j = 0; j < n; ++j) {
        header << QStringLiteral("第%1节").arg(j + 1) << QStringLiteral("时间");
        // 默认时间行（只认它的旧程序 / Python 版用）：这一节在各天最常见的时间，并列取靠前的一天
        QHash<QString, int> count;
        QString best;
        int bestCount = 0;
        for (int d = 0; d < 7; ++d) {
            if (j >= week.value(d).size())
                continue;
            const ScheduleEntry &e = week[d][j];
            if (e.start.trimmed().isEmpty() || e.end.trimmed().isEmpty())
                continue;
            const QString key = e.start.trimmed() + u'|' + e.end.trimmed();
            const int c = ++count[key];
            if (c > bestCount) {
                bestCount = c;
                best = key;
            }
        }
        const QStringList be = best.split(u'|');
        shared << csvField(be.value(0)) << csvField(be.value(1));
    }

    QStringList lines;
    lines << header.join(u',') << shared.join(u',');
    for (int d = 0; d < 7; ++d) {
        QStringList line{dayNames()[d]};
        for (int j = 0; j < n; ++j) {
            if (j < week.value(d).size()) {
                const ScheduleEntry &e = week[d][j];
                const QString s = e.start.trimmed(), t = e.end.trimmed();
                const QString range = (s.isEmpty() && t.isEmpty()) ? QString() : s + u'-' + t;
                line << csvField(e.name.trimmed()) << csvField(range);
            } else {
                line << QString() << QString();
            }
        }
        lines << line.join(u',');
    }
    const QString text = lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");

    const QString path = editTargetPath();
    // 覆盖前留一份旧表（同名 .bak，只保留最近一次）
    if (QFileInfo::exists(path)) {
        const QString bak = path + QStringLiteral(".bak");
        QFile::remove(bak);
        QFile::copy(path, bak);
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = TR("无法写入 %1：%2").arg(QFileInfo(path).fileName(), file.errorString());
        return false;
    }
    file.write("\xEF\xBB\xBF");
    file.write(text.toUtf8());
    if (!file.commit()) {
        if (error)
            *error = TR("保存失败：%1").arg(file.errorString());
        return false;
    }
    return true;
}

QVector<QStringList> Schedule::readCsv(const QString &text)
{
    QVector<QStringList> rows;

    // 简易 CSV 解析：支持双引号包裹的字段与引号内逗号
    QString curField;
    QStringList curRow;
    bool inQuotes = false;

    auto endField = [&] {
        curRow.append(curField);
        curField.clear();
    };
    auto endRow = [&] {
        endField();
        rows.append(curRow);
        curRow.clear();
    };

    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (inQuotes) {
            if (c == u'"') {
                if (i + 1 < text.size() && text.at(i + 1) == u'"') {
                    curField += u'"';
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                curField += c;
            }
        } else if (c == u'"' && curField.isEmpty()) {
            inQuotes = true;
        } else if (c == u',') {
            endField();
        } else if (c == u'\r') {
            // 忽略，交给 \n 处理
        } else if (c == u'\n') {
            endRow();
        } else {
            curField += c;
        }
    }
    if (!curField.isEmpty() || !curRow.isEmpty())
        endRow();

    return rows;
}

void Schedule::parse(const QString &text)
{
    m_days = QVector<QVector<ClassPeriod>>(7);
    m_valid = false;
    const QVector<QStringList> rows = readCsv(text);
    if (rows.size() < 2)
        return;
    const Layout l = classify(rows);
    if (!l.any())
        return;
    const int n = periodCount(l);
    for (int d = 0; d < 7; ++d) {
        if (!l.day[d])
            continue;
        QVector<ClassPeriod> list;
        for (int j = 0; j < n; ++j) {
            const Slot s = slotAt(l, *l.day[d], j);
            if (s.name.isEmpty() || !s.timed)
                continue;
            list.append({s.start, s.end, s.name});
        }
        // 各天时间独立：按上课时间排好（判断“正在上课 / 下节课”依赖顺序）
        std::stable_sort(list.begin(), list.end(),
                         [](const ClassPeriod &a, const ClassPeriod &b) { return a.start < b.start; });
        m_days[d] = list;
    }
    m_valid = true;
}
