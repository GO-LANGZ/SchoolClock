#ifndef SCHEDULE_EDITOR_H
#define SCHEDULE_EDITOR_H

#include <QVector>

#include "glass_widgets.h"
#include "schedule.h"

class QLabel;
class QScrollArea;
class DayTabs;

// ═════════════════════════════════════════════════════════════════════════════
// 课程表编辑器（液态玻璃子窗口）：按星期分页（周一 … 周日），每天各节课的上课 / 下课
// 时间与课程都单独设置。“时间套用到其他天”“复制本日到…”快速填写。
// 保存时逐天校验（时间格式、上课早于下课、同一天各节不重叠），每天按时间排序后写回
// schedule.csv（旧表备份为 .bak）；时钟随即重读
// ═════════════════════════════════════════════════════════════════════════════
class ScheduleEditorDialog : public GlassDialog
{
public:
    explicit ScheduleEditorDialog(QWidget *parent);

    // 时间输入宽松解析："7:50" "07:50" "7：50" "7.50" "750" "0750" "8" → "H:mm"；空串返回空且 ok=true
    static QString normalizeTime(const QString &text, bool *ok);

    int currentDay() const { return m_day; }
    void showDay(int day); // 切到某一天（先把当前页收进数据）

private:
    struct RowWidgets
    {
        GlassRow *row = nullptr;
        QLabel *index = nullptr;
        GlassLineEdit *start = nullptr;
        GlassLineEdit *end = nullptr;
        QLabel *duration = nullptr;
        GlassLineEdit *name = nullptr;
    };

    void commitDay();   // 当前页的输入框 → m_week[m_day]
    void rebuildRows(); // m_week[m_day] → 输入框
    void addRow(const ScheduleEntry &entry, bool animate);
    void removeRow(GlassRow *row);
    void renumber();
    void refreshDuration(const RowWidgets &w);
    void refreshMarks();
    void refreshCopyCombo();
    ScheduleEntry suggestNext() const;
    void applyTimesToOtherDays();
    void copyDayTo(int target);
    void save();
    void focusBelow(QLineEdit *edit);
    void syncHeaderMargin();
    static void setInvalid(QLineEdit *edit, bool invalid);
    GlassLineEdit *makeCell(QWidget *parent, const QString &text, bool time);

    DayTabs *m_tabs = nullptr;
    QWidget *m_header = nullptr;
    GlassGroup *m_group = nullptr;
    QScrollArea *m_scroll = nullptr;
    QLabel *m_empty = nullptr;
    GlassCombo *m_copyCombo = nullptr;
    QVector<RowWidgets> m_rows;
    ScheduleWeek m_week;
    int m_day = 0;
};

#endif // SCHEDULE_EDITOR_H
