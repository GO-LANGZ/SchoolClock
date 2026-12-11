#ifndef SCHEDULE_H
#define SCHEDULE_H

#include <QString>
#include <QTime>
#include <QVector>

struct ClassPeriod
{
    QTime start;
    QTime end;
    QString name;
};

// 课程表编辑器里某一天的一节课（文字原样：编辑中可能还不是合法时间）
struct ScheduleEntry
{
    QString start; // "H:mm"
    QString end;
    QString name;  // 空 = 这一天这节没课（时间仍保留在表里）
};
using ScheduleWeek = QVector<QVector<ScheduleEntry>>; // 7 天：0=周一 … 6=周日

// 课程表：从程序所在目录加载 schedule.csv（兼容若干备选文件名）。
//
// 格式（与 Python 版兼容，见 README）：第 1 行表头；第 2 行“起止时间”是各节的默认
// 上课 / 下课时间（成对出现）；其后每行一天，行首是星期名（星期一 … 星期日，周六、周日
// 两行可省略），其后每节占两列：课程名 + 当天这节的时间（如 “7:50-8:45”）。
// 当天的时间格留空就用第 2 行的默认时间——旧表（时间格全空）读出来与以前完全一样；
// 旧程序只读第 2 行时间与课程名列，也照样能用新表
class Schedule
{
public:
    Schedule();

    bool isValid() const { return m_valid; }
    // weekday：0=周一 … 6=周日；没有的天返回空表
    const QVector<ClassPeriod> &day(int weekday) const;

    // 时钟正在用的课程表文件（候选文件名中第一个能成功载入的）；都不可用时为空
    static QString activeFilePath();
    // 编辑器读写的目标文件：正在用的那个；没有可用的就用第一个存在的候选（让用户修好它）；
    // 一个都没有则是程序目录下的 schedule.csv（保存时新建）
    static QString editTargetPath();
    // 编辑器：按天读出整张表（文件不存在 / 读不出时七天都为空）
    static ScheduleWeek loadWeek();
    // 编辑器：写回 editTargetPath()（UTF-8 带 BOM，Excel 打开中文不乱码）。每天每节都写明
    // 当天的时间；第 2 行写各节在各天最常见的时间（给只认它的旧程序用）。
    // 覆盖前把旧文件备份为同名 .bak。失败返回 false 并给出原因
    static bool saveWeek(const ScheduleWeek &week, QString *error = nullptr);
    // “上课-下课”一格文字（"7:50-8:45"，也认 ~ ～ – — 至 到，冒号可全角）
    static bool parseRange(const QString &text, QTime *start, QTime *end);

private:
    struct NoScan {};
    explicit Schedule(NoScan);  // 空表（不读文件），给探测某份文本能否载入用
    void parse(const QString &text);
    static QVector<QStringList> readCsv(const QString &text);

    QVector<QVector<ClassPeriod>> m_days; // 7 天：0=周一 … 6=周日
    bool m_valid = false;
};

#endif // SCHEDULE_H
