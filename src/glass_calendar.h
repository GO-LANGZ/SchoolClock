#ifndef GLASS_CALENDAR_H
#define GLASS_CALENDAR_H

#include <QDate>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>

#include "spring.h"

class GlassCalendarPopup;

// 日历每格日期数字下的小字（农历 / 节气 / 节日）；highlight = 用强调色（节日、节气）
struct GlassDayNote
{
    QString text;
    bool highlight = false;
};
using GlassDayAnnotator = std::function<GlassDayNote(const QDate &)>;

// ═════════════════════════════════════════════════════════════════════════════
// 玻璃日期框 + 自绘玻璃日历弹层（取代 QDateEdit / QCalendarWidget）
//
//  · 日期框：外观与玻璃输入框一致；点击 / 空格 / 回车 / Alt+↓ 打开日历。
//    没有任何“上下微调”：滚轮、方向键都不会改日期（交还给外层滚动）
//  · 日历：实时玻璃弹层（身后 = 所在玻璃窗此刻的样子），果冻下落入场；
//    日 / 月 / 年三级视图（点标题逐级上翻），换月左右滑动，选中是一片会滑行的有色玻璃；
//    “今天”一键回到今天；可选的农历 / 节气小字
// ═════════════════════════════════════════════════════════════════════════════
class GlassDateEdit : public QWidget
{
    Q_OBJECT

public:
    explicit GlassDateEdit(const QDate &date = QDate::currentDate(), QWidget *parent = nullptr);
    ~GlassDateEdit() override;

    QDate date() const { return m_date; }
    void setDate(const QDate &date);
    void setDateRange(const QDate &min, const QDate &max);
    QDate minimumDate() const { return m_min; }
    QDate maximumDate() const { return m_max; }
    void setDayAnnotator(GlassDayAnnotator annotator) { m_annotator = std::move(annotator); }
    const GlassDayAnnotator &dayAnnotator() const { return m_annotator; }
    bool isPopupVisible() const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void dateChanged(const QDate &date);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    friend class GlassCalendarPopup;
    void openPopup();
    void popupClosed();
    bool tick(double dt);

    QDate m_date;
    QDate m_min;
    QDate m_max;
    GlassDayAnnotator m_annotator;
    QPointer<GlassCalendarPopup> m_popup;
    qint64 m_closedAt = 0;
    Spring m_focus{380.0, 0.30, 0.0, 0.002};
    Spring m_hover{420.0, 0.55, 0.0, 0.003};
    Spring m_press{560.0, 0.30, 0.0, 0.001};
    Spring m_open{420.0, 0.42, 0.0, 0.002}; // 箭头随弹层开合翻转
    SpringDriver *m_driver = nullptr;
};

#endif // GLASS_CALENDAR_H
