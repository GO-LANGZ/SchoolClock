#include "schedule_editor.h"

#include <QDate>
#include <QDir>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>

#include "liquid_lens.h"
#include "spring.h"

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {

// 表格列宽（表头与每一行共用，保证上下对齐）
constexpr int kRowMarginL = 12;
constexpr int kRowMarginR = 6;
constexpr int kColSpacing = 8;
constexpr int kIndexW = 30;
constexpr int kTimeW = 66;
constexpr int kDurW = 58;
constexpr int kDeleteW = 30;
constexpr int kContentRight = 6; // 滚动内容右侧给滚动条留的空
constexpr int kScrollBarW = 8;   // 与玻璃样式表里的竖向滚动条宽度一致

QSizePolicy stretchPolicy()
{
    // 课程列：宽度只由伸缩系数决定（表头标签与输入框分到的宽度完全一样）
    QSizePolicy p(QSizePolicy::Ignored, QSizePolicy::Fixed);
    p.setHorizontalStretch(1);
    return p;
}

QTime parseHm(const QString &s)
{
    return QTime::fromString(s, QStringLiteral("H:mm"));
}

QString dayLabel(int d)
{
    return I18n::weekdayShort(d); // 周一 / 週一 / Mon
}

inline double clamp01(double v)
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

QColor withAlpha(QColor c, double a)
{
    c.setAlphaF(float(clamp01(a)));
    return c;
}

QColor mix(const QColor &a, const QColor &b, double t)
{
    t = clamp01(t);
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t),
                            float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t),
                            float(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
}

QPainterPath roundedPath(const QRectF &r, qreal radius)
{
    QPainterPath p;
    const qreal rr = std::max<qreal>(0.0, std::min<qreal>(radius, std::min(r.width(), r.height()) / 2.0));
    p.addRoundedRect(r, rr, rr);
    return p;
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// DayTabs：周一 … 周日 分段选择（玻璃胶囊滑动；有课的日子下面一个小点）
// ═════════════════════════════════════════════════════════════════════════════
class DayTabs : public QWidget
{
public:
    explicit DayTabs(QWidget *parent)
        : QWidget(parent)
    {
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(40);
        m_driver = new SpringDriver(this, [this](double dt) {
            const bool moving = m_x.step(dt);
            update();
            return moving;
        });
    }

    std::function<void(int)> onPicked;

    void setCurrent(int day, bool animate)
    {
        if (day < 0 || day > 6)
            return;
        m_cur = day;
        const double target = segRect(day).center().x();
        if (animate && isVisible()) {
            m_x.target = target;
            m_driver->kick();
        } else {
            m_x.snap(target);
        }
        update();
    }

    void setMarked(int day, bool on)
    {
        if (day < 0 || day > 6 || m_marked[day] == on)
            return;
        m_marked[day] = on;
        update();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_x.snap(segRect(m_cur).center().x());
    }

    void paintEvent(QPaintEvent *) override
    {
        const GlassTheme &t = glassThemeOf(this);
        const qreal dpr = devicePixelRatioF();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF track = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const QPainterPath trackPath = roundedPath(track, track.height() / 2.0);
        p.fillPath(trackPath, t.groupFill);
        p.setPen(QPen(t.groupStroke, 1.0 / dpr));
        p.setBrush(Qt::NoBrush);
        p.drawPath(trackPath);
        if (m_hover >= 0 && m_hover != m_cur) {
            const QRectF hr = segRect(m_hover).adjusted(4.0, 5.0, -4.0, -5.0);
            p.fillPath(roundedPath(hr, hr.height() / 2.0), t.hoverFill);
        }

        // 选中：一片会滑动的玻璃（与导航胶囊同款），快速滑过时沿方向拉长一点
        const QRectF seg = segRect(m_cur);
        const double restW = seg.width() - 6.0, h = seg.height() - 8.0;
        const double stretch = 1.0 + std::min(0.30, std::abs(m_x.v) / 2800.0);
        const QRectF pill(m_x.x - restW * stretch / 2.0, seg.center().y() - h / 2.0, restW * stretch, h);
        qreal pad = 0;
        const QImage sh = LiquidLens::shadow(QSizeF(restW, h), h / 2.0, 3.0, QColor(0, 0, 0, t.dark ? 80 : 36), dpr, &pad);
        p.drawImage(QRectF(pill.left() - pad * stretch, pill.top() - pad + 1.5, (restW + 2 * pad) * stretch, h + 2 * pad), sh);
        LiquidLens::Style st;
        st.radius = h / 2.0;
        st.bevel = std::min(9.0, h * 0.32);
        st.tint = t.dark ? QColor(255, 255, 255, 34) : QColor(255, 255, 255, 170);
        st.tintRimFade = 0.4;
        st.milk = 0.0;
        st.specular = t.specular * 0.9;
        st.fresnel = 0.10;
        st.edgeShade = t.dark ? 0.10 : 0.05;
        p.drawImage(pill.topLeft(), LiquidLens::renderStatic(pill.size(), st, dpr));

        for (int d = 0; d < 7; ++d) {
            const QRectF r = segRect(d);
            QFont f = font();
            f.setPixelSize(13);
            f.setWeight(d == m_cur ? QFont::DemiBold : QFont::Normal);
            p.setFont(f);
            QColor c = d >= 5 ? mix(t.text, t.red, 0.6) : t.text;
            if (!m_marked[d] && d != m_cur)
                c = withAlpha(c, c.alphaF() * 0.55); // 没排课的日子淡一点
            p.setPen(c);
            p.drawText(r.adjusted(0.0, -3.0, 0.0, -3.0), Qt::AlignCenter, dayLabel(d));
            if (m_marked[d]) {
                p.setPen(Qt::NoPen);
                p.setBrush(withAlpha(t.accent, 0.85));
                p.drawEllipse(QPointF(r.center().x(), r.bottom() - 8.5), 1.9, 1.9);
            }
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        const int d = segAt(event->position().x());
        if (d >= 0 && d != m_cur && onPicked)
            onPicked(d);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int d = segAt(event->position().x());
        if (d != m_hover) {
            m_hover = d;
            update();
        }
    }

    void leaveEvent(QEvent *) override
    {
        m_hover = -1;
        update();
    }

private:
    double segW() const { return width() / 7.0; }
    QRectF segRect(int d) const { return QRectF(d * segW(), 0.0, segW(), height()); }
    int segAt(double x) const
    {
        const int d = int(std::floor(x / segW()));
        return (d >= 0 && d < 7) ? d : -1;
    }

    Spring m_x{420.0, 0.34, 0.0, 0.05};
    SpringDriver *m_driver = nullptr;
    int m_cur = 0;
    int m_hover = -1;
    bool m_marked[7] = {};
};

// ═════════════════════════════════════════════════════════════════════════════
// ScheduleEditorDialog
// ═════════════════════════════════════════════════════════════════════════════
ScheduleEditorDialog::ScheduleEditorDialog(QWidget *parent)
    : GlassDialog(parent, QSize(760, 570), 28)
{
    setWindowTitle(TR("编辑课程表"));
    auto *layout = new QVBoxLayout(card());
    layout->setContentsMargins(22, 10, 16, 18);
    layout->setSpacing(0);

    // 标题栏（拖动区）
    auto *bar = new QWidget(card());
    bar->setFixedHeight(42);
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    auto *title = new QLabel(TR("编辑课程表"), bar);
    title->setObjectName(QStringLiteral("dialogTitle"));
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *close = new GlassCloseButton(bar);
    connect(close, &QAbstractButton::clicked, this, &QDialog::reject);
    barLayout->addWidget(title);
    barLayout->addStretch(1);
    barLayout->addWidget(close);
    setDragHandle(bar);
    layout->addWidget(bar);

    auto *hint = new QLabel(TR("按星期分别设置每天各节课的上课、下课时间和课程；周六、周日留空即为休息。"
                               "“时间套用到其他天”“复制本日到…”可以快速填写，保存后时钟立即生效。"),
                            card());
    hint->setObjectName(QStringLiteral("pageHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addSpacing(5);
    QFont small = font();
    small.setPixelSize(11);
    auto *path = new QLabel(card());
    path->setObjectName(QStringLiteral("settingDesc"));
    path->setText(QFontMetrics(small).elidedText(
        TR("文件：") + QDir::toNativeSeparators(Schedule::editTargetPath()), Qt::ElideMiddle, 680));
    path->setToolTip(QDir::toNativeSeparators(Schedule::editTargetPath()));
    layout->addWidget(path);
    layout->addSpacing(12);

    // 星期分段
    m_tabs = new DayTabs(card());
    layout->addWidget(m_tabs);
    layout->addSpacing(12);

    // 表头：与每一行同样的列宽
    m_header = new QWidget(card());
    auto *head = new QHBoxLayout(m_header);
    head->setContentsMargins(kRowMarginL, 0, kRowMarginR + kContentRight, 5);
    head->setSpacing(kColSpacing);
    const auto headLabel = [this](const QString &text, int width) {
        auto *l = new QLabel(text, m_header);
        l->setObjectName(QStringLiteral("sectionHeader"));
        l->setAlignment(Qt::AlignCenter);
        if (width > 0)
            l->setFixedWidth(width);
        return l;
    };
    head->addWidget(headLabel(TR("节次"), kIndexW));
    head->addWidget(headLabel(TR("上课"), kTimeW));
    head->addWidget(headLabel(TR("下课"), kTimeW));
    head->addWidget(headLabel(TR("时长"), kDurW));
    QLabel *hName = headLabel(TR("课程"), 0);
    hName->setSizePolicy(stretchPolicy());
    head->addWidget(hName, 1);
    head->addSpacing(kDeleteW);
    layout->addWidget(m_header);

    // 这一天的各节：一块玻璃分组，组内细分隔线；放进滚动区
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("scrollContent"));
    content->setAutoFillBackground(false);
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, kContentRight, 0);
    contentLayout->setSpacing(0);
    m_group = new GlassGroup(content);
    contentLayout->addWidget(m_group);
    m_empty = new QLabel(content);
    m_empty->setObjectName(QStringLiteral("emptyHint"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setMinimumHeight(90);
    contentLayout->addWidget(m_empty);
    contentLayout->addStretch(1);
    m_scroll = new QScrollArea(card());
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    m_scroll->setWidget(content);
    layout->addWidget(m_scroll, 1);
    // 竖向滚动条出现 / 消失时表头右边距跟着变，列始终对齐
    connect(m_scroll->verticalScrollBar(), &QScrollBar::rangeChanged, this, [this] { syncHeaderMargin(); });
    layout->addSpacing(12);

    auto *buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 6, 0);
    buttons->setSpacing(6);
    auto *add = new GlassButton(TR("添加一节"), GlassButton::Ghost, card());
    add->setGlyph(GlassGlyphs::plus());
    connect(add, &QPushButton::clicked, this, [this] {
        addRow(suggestNext(), true);
        QTimer::singleShot(0, this, [this] {
            m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum());
            if (!m_rows.isEmpty())
                m_rows.last().name->setFocus();
        });
    });
    buttons->addWidget(add);
    auto *apply = new GlassButton(TR("时间套用到其他天"), GlassButton::Subtle, card());
    apply->setToolTip(TR("按节次把这一天的上课 / 下课时间套用到其他有课的日子，课程不变"));
    connect(apply, &QPushButton::clicked, this, [this] { applyTimesToOtherDays(); });
    buttons->addWidget(apply);
    m_copyCombo = new GlassCombo(card());
    m_copyCombo->setAccessibleName(TR("复制本日到"));
    m_copyCombo->setFixedWidth(150);
    m_copyCombo->setPopupMinWidth(200);
    connect(m_copyCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        const int target = m_copyCombo->itemData(index).toInt();
        if (target < 0)
            return;
        copyDayTo(target);
        QTimer::singleShot(0, this, [this] { refreshCopyCombo(); }); // 回到“复制本日到…”
    });
    buttons->addWidget(m_copyCombo);
    buttons->addStretch(1);
    auto *cancel = new GlassButton(TR("取消"), GlassButton::Subtle, card());
    auto *ok = new GlassButton(TR("保存"), GlassButton::Primary, card());
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, [this] { save(); });
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    layout->addLayout(buttons);

    auto *saveShortcut = new QShortcut(QKeySequence::Save, this);
    connect(saveShortcut, &QShortcut::activated, this, [this] { save(); });

    m_week = Schedule::loadWeek();
    m_week.resize(7);
    // 默认打开今天；今天是没排课的周末就打开周一
    m_day = QDate::currentDate().dayOfWeek() - 1;
    if (m_day >= 5 && m_week[m_day].isEmpty())
        m_day = 0;
    m_tabs->onPicked = [this](int d) { showDay(d); };
    m_tabs->setCurrent(m_day, false);
    rebuildRows();
    refreshMarks();
    refreshCopyCombo();

    if (parent)
        move(parent->frameGeometry().center() - QPoint(width() / 2, height() / 2));
}

GlassLineEdit *ScheduleEditorDialog::makeCell(QWidget *parent, const QString &text, bool time)
{
    auto *e = new GlassLineEdit(parent);
    e->setObjectName(QStringLiteral("tableCell"));
    e->setAlignment(Qt::AlignCenter);
    e->setText(text);
    if (time) {
        e->setFixedWidth(kTimeW);
        e->setMaxLength(8);
        e->setPlaceholderText(QStringLiteral("8:00"));
        connect(e, &QLineEdit::editingFinished, this, [e] {
            bool ok = false;
            const QString n = normalizeTime(e->text(), &ok);
            if (ok && !n.isEmpty() && n != e->text())
                e->setText(n);
            setInvalid(e, !ok);
        });
        connect(e, &QLineEdit::textEdited, this, [e] { setInvalid(e, false); });
    } else {
        e->setMaxLength(16);
        e->setSizePolicy(stretchPolicy());
        e->setMinimumWidth(80);
        e->setPlaceholderText(TR("课程名"));
    }
    connect(e, &QLineEdit::returnPressed, this, [this, e] { focusBelow(e); });
    return e;
}

void ScheduleEditorDialog::addRow(const ScheduleEntry &entry, bool animate)
{
    RowWidgets w;
    w.row = new GlassRow(m_group);
    auto *lay = new QHBoxLayout(w.row);
    lay->setContentsMargins(kRowMarginL, 5, kRowMarginR, 5);
    lay->setSpacing(kColSpacing);
    w.index = new QLabel(w.row);
    w.index->setObjectName(QStringLiteral("courseTime"));
    w.index->setAlignment(Qt::AlignCenter);
    w.index->setFixedWidth(kIndexW);
    w.start = makeCell(w.row, entry.start, true);
    w.end = makeCell(w.row, entry.end, true);
    w.duration = new QLabel(w.row);
    w.duration->setObjectName(QStringLiteral("courseTime"));
    w.duration->setAlignment(Qt::AlignCenter);
    w.duration->setFixedWidth(kDurW);
    w.name = makeCell(w.row, entry.name, false);
    auto *del = new GlassCloseButton(w.row);
    del->setToolTip(TR("删除这一节"));
    lay->addWidget(w.index);
    lay->addWidget(w.start);
    lay->addWidget(w.end);
    lay->addWidget(w.duration);
    lay->addWidget(w.name, 1);
    lay->addWidget(del, 0, Qt::AlignVCenter);

    GlassRow *rowPtr = w.row;
    connect(del, &QAbstractButton::clicked, this, [this, rowPtr] { removeRow(rowPtr); });
    const RowWidgets copy = w;
    connect(w.start, &QLineEdit::editingFinished, this, [this, copy] { refreshDuration(copy); });
    connect(w.end, &QLineEdit::editingFinished, this, [this, copy] { refreshDuration(copy); });
    connect(w.name, &QLineEdit::textChanged, this, [this] {
        bool any = false;
        for (const RowWidgets &r : m_rows)
            any = any || !r.name->text().trimmed().isEmpty();
        m_tabs->setMarked(m_day, any);
    });
    m_group->addRow(w.row);
    m_rows.append(w);
    refreshDuration(w);
    m_group->show();
    m_empty->hide();
    renumber();
    if (animate && isVisible())
        jellyIn(w.row, -12.0, 0.9);
}

void ScheduleEditorDialog::refreshDuration(const RowWidgets &w)
{
    bool okS = false, okE = false;
    const QTime s = parseHm(normalizeTime(w.start->text(), &okS));
    const QTime e = parseHm(normalizeTime(w.end->text(), &okE));
    if (okS && okE && s.isValid() && e.isValid() && s < e)
        w.duration->setText(TR("%1 分钟").arg(s.secsTo(e) / 60));
    else
        w.duration->setText(QString());
}

void ScheduleEditorDialog::removeRow(GlassRow *row)
{
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows[i].row != row)
            continue;
        m_group->rows()->removeWidget(row);
        row->hide();
        row->deleteLater(); // 删除按钮的点击信号还在调用栈上：延后析构
        m_rows.removeAt(i);
        break;
    }
    renumber();
    m_group->setVisible(!m_rows.isEmpty());
    m_empty->setVisible(m_rows.isEmpty());
    m_group->update();
    bool any = false;
    for (const RowWidgets &r : m_rows)
        any = any || !r.name->text().trimmed().isEmpty();
    m_tabs->setMarked(m_day, any);
}

void ScheduleEditorDialog::renumber()
{
    for (int i = 0; i < m_rows.size(); ++i)
        m_rows[i].index->setText(QString::number(i + 1));
}

void ScheduleEditorDialog::commitDay()
{
    if (m_day < 0 || m_day >= m_week.size())
        return;
    QVector<ScheduleEntry> list;
    for (const RowWidgets &w : m_rows) {
        ScheduleEntry e;
        e.start = w.start->text().trimmed();
        e.end = w.end->text().trimmed();
        e.name = w.name->text().trimmed();
        list.append(e);
    }
    m_week[m_day] = list;
}

void ScheduleEditorDialog::rebuildRows()
{
    for (const RowWidgets &w : m_rows) {
        m_group->rows()->removeWidget(w.row);
        w.row->hide();
        w.row->deleteLater();
    }
    m_rows.clear();
    for (const ScheduleEntry &e : m_week[m_day])
        addRow(e, false);
    renumber();
    m_group->setVisible(!m_rows.isEmpty());
    m_empty->setVisible(m_rows.isEmpty());
    m_empty->setText(m_day >= 5 ? TR("%1没有课（休息日）。要补课就点“添加一节”").arg(dayLabel(m_day))
                                : TR("%1还没有课程，点“添加一节”开始").arg(dayLabel(m_day)));
    m_group->update();
}

void ScheduleEditorDialog::showDay(int day)
{
    if (day < 0 || day > 6 || day == m_day)
        return;
    commitDay();
    m_day = day;
    m_tabs->setCurrent(day, true);
    rebuildRows();
    refreshMarks();
    refreshCopyCombo();
    m_scroll->verticalScrollBar()->setValue(0);
    if (isVisible())
        jellyIn(m_rows.isEmpty() ? static_cast<QWidget *>(m_empty) : static_cast<QWidget *>(m_group), 10.0, 0.975);
}

void ScheduleEditorDialog::refreshMarks()
{
    for (int d = 0; d < 7; ++d) {
        bool any = false;
        if (d == m_day) {
            for (const RowWidgets &r : m_rows)
                any = any || !r.name->text().trimmed().isEmpty();
        } else {
            for (const ScheduleEntry &e : m_week[d])
                any = any || !e.name.trimmed().isEmpty();
        }
        m_tabs->setMarked(d, any);
    }
}

void ScheduleEditorDialog::refreshCopyCombo()
{
    const QSignalBlocker blocker(m_copyCombo);
    m_copyCombo->clear();
    m_copyCombo->addItem(TR("复制本日到…"), -1);
    for (int d = 0; d < 7; ++d) {
        if (d != m_day)
            m_copyCombo->addItem(dayLabel(d), d);
    }
    m_copyCombo->addItem(TR("其他工作日（周一至周五）"), 7);
    m_copyCombo->setCurrentIndex(0);
}

// “添加一节”的建议时间：别的天同一节有时间就照搬（排周六补课时直接给出平日的时间），
// 否则接在本日最后一节后面（课间 10 分钟，时长沿用上一节，没有就 45 分钟）
ScheduleEntry ScheduleEditorDialog::suggestNext() const
{
    ScheduleEntry e;
    const int index = int(m_rows.size());
    QTime lastStart, lastEnd;
    if (!m_rows.isEmpty()) {
        bool ok1 = false, ok2 = false;
        lastStart = parseHm(normalizeTime(m_rows.last().start->text(), &ok1));
        lastEnd = parseHm(normalizeTime(m_rows.last().end->text(), &ok2));
    }
    for (int k = 0; k < 7; ++k) {
        if (k == m_day || index >= m_week[k].size())
            continue;
        const QTime s = parseHm(m_week[k][index].start), t = parseHm(m_week[k][index].end);
        if (s.isValid() && t.isValid() && s < t && (!lastEnd.isValid() || !(s < lastEnd))) {
            e.start = m_week[k][index].start;
            e.end = m_week[k][index].end;
            return e;
        }
    }
    QTime start(8, 0), end(8, 45);
    if (lastEnd.isValid()) {
        const int dur = (lastStart.isValid() && lastStart < lastEnd) ? lastStart.secsTo(lastEnd) : 45 * 60;
        start = lastEnd.addSecs(10 * 60);
        end = start.addSecs(dur);
        if (end < start) // 跨过午夜就别自动推算了
            end = start;
    }
    e.start = start.toString(QStringLiteral("H:mm"));
    e.end = end.toString(QStringLiteral("H:mm"));
    return e;
}

void ScheduleEditorDialog::applyTimesToOtherDays()
{
    commitDay();
    const QVector<ScheduleEntry> src = m_week[m_day];
    if (src.isEmpty()) {
        toast(TR("%1还没有课程").arg(dayLabel(m_day)), true);
        return;
    }
    int days = 0;
    for (int d = 0; d < 7; ++d) {
        if (d == m_day || m_week[d].isEmpty())
            continue; // 没排课的日子（如周末）不动
        const int n = std::min(int(src.size()), int(m_week[d].size()));
        for (int i = 0; i < n; ++i) {
            m_week[d][i].start = src[i].start;
            m_week[d][i].end = src[i].end;
        }
        ++days;
    }
    if (days == 0)
        toast(TR("其他天还没有课程"), true);
    else
        toast(I18n::textN(QStringLiteral("已按节次把时间套用到其他 %1 天（课程不变）"), days).arg(days));
}

void ScheduleEditorDialog::copyDayTo(int target)
{
    commitDay();
    const QVector<ScheduleEntry> src = m_week[m_day];
    for (int d = 0; d < 7; ++d) {
        if (d == m_day)
            continue;
        if (target == 7 ? d <= 4 : d == target)
            m_week[d] = src;
    }
    refreshMarks();
    toast(target == 7 ? TR("已复制到其他工作日") : TR("已复制到%1").arg(dayLabel(target)));
}

void ScheduleEditorDialog::syncHeaderMargin()
{
    const bool bar = m_scroll->verticalScrollBar()->maximum() > 0;
    m_header->layout()->setContentsMargins(kRowMarginL, 0, kRowMarginR + kContentRight + (bar ? kScrollBarW : 0), 5);
}

// 回车：跳到下一节的同一列（像表格一样往下填）
void ScheduleEditorDialog::focusBelow(QLineEdit *edit)
{
    for (int i = 0; i < m_rows.size(); ++i) {
        const RowWidgets &w = m_rows[i];
        QLineEdit *cols[3] = {w.start, w.end, w.name};
        for (int c = 0; c < 3; ++c) {
            if (cols[c] != edit)
                continue;
            if (i + 1 < m_rows.size()) {
                const RowWidgets &n = m_rows[i + 1];
                QLineEdit *next[3] = {n.start, n.end, n.name};
                next[c]->setFocus();
                next[c]->selectAll();
                m_scroll->ensureWidgetVisible(next[c], 0, 12);
            }
            return;
        }
    }
}

void ScheduleEditorDialog::setInvalid(QLineEdit *edit, bool invalid)
{
    if (!edit || edit->property("invalid").toBool() == invalid)
        return;
    edit->setProperty("invalid", invalid);
    edit->style()->unpolish(edit);
    edit->style()->polish(edit);
    edit->update();
}

QString ScheduleEditorDialog::normalizeTime(const QString &text, bool *ok)
{
    QString t = text.trimmed();
    t.replace(QStringLiteral("："), QStringLiteral(":"));
    t.replace(QStringLiteral("."), QStringLiteral(":"));
    t.replace(QStringLiteral("。"), QStringLiteral(":"));
    if (ok)
        *ok = true;
    if (t.isEmpty())
        return QString();
    int h = -1, m = -1;
    bool okH = false, okM = false;
    if (t.contains(u':')) {
        const QStringList parts = t.split(u':');
        if (parts.size() >= 2) {
            h = parts[0].trimmed().toInt(&okH);
            m = parts[1].trimmed().toInt(&okM);
            if (parts[1].trimmed().size() > 2)
                okM = false;
        }
    } else {
        bool digits = true;
        for (const QChar c : t)
            digits = digits && c.isDigit();
        if (digits && t.size() <= 2) {
            h = t.toInt(&okH);
            m = 0;
            okM = true;
        } else if (digits && (t.size() == 3 || t.size() == 4)) {
            h = t.left(t.size() - 2).toInt(&okH);
            m = t.right(2).toInt(&okM);
        }
    }
    const QTime time(h, m);
    if (!okH || !okM || !time.isValid()) {
        if (ok)
            *ok = false;
        return t;
    }
    return time.toString(QStringLiteral("H:mm"));
}

void ScheduleEditorDialog::save()
{
    commitDay();
    // 逐天校验；第一处错误：切到那一天、把格子描红、提示并摇头
    struct Problem
    {
        int day = -1;
        int row = -1;
        bool endField = false;
        QString message;
    } problem;
    ScheduleWeek out(7);
    for (int d = 0; d < 7 && problem.day < 0; ++d) {
        QVector<ScheduleEntry> list;
        QVector<int> source; // list[k] 来自这一天的第 source[k] 行
        for (int i = 0; i < m_week[d].size(); ++i) {
            ScheduleEntry e = m_week[d][i];
            e.start = e.start.trimmed();
            e.end = e.end.trimmed();
            e.name = e.name.trimmed();
            if (e.start.isEmpty() && e.end.isEmpty() && e.name.isEmpty())
                continue; // 整行都空：当没有这一节
            bool okS = false, okE = false;
            const QString s = normalizeTime(e.start, &okS);
            const QString t = normalizeTime(e.end, &okE);
            if (!okS || s.isEmpty()) {
                problem = {d, i, false, TR("%1第 %2 节的上课时间不正确（例如 8:00）").arg(dayLabel(d)).arg(i + 1)};
                break;
            }
            if (!okE || t.isEmpty()) {
                problem = {d, i, true, TR("%1第 %2 节的下课时间不正确（例如 8:45）").arg(dayLabel(d)).arg(i + 1)};
                break;
            }
            if (!(parseHm(s) < parseHm(t))) {
                problem = {d, i, true, TR("%1第 %2 节的下课时间要晚于上课时间").arg(dayLabel(d)).arg(i + 1)};
                break;
            }
            e.start = s;
            e.end = t;
            list.append(e);
            source.append(i);
        }
        if (problem.day >= 0)
            break;
        // 同一天按上课时间排序，相邻两节不能重叠
        std::vector<int> order(size_t(list.size()));
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(),
                         [&](int a, int b) { return parseHm(list[a].start) < parseHm(list[b].start); });
        for (size_t k = 1; k < order.size(); ++k) {
            if (parseHm(list[order[k]].start) < parseHm(list[order[k - 1]].end)) {
                const int a = source[order[k - 1]], b = source[order[k]];
                problem = {d, b, false,
                           TR("%1第 %2 节和第 %3 节的时间重叠了").arg(dayLabel(d)).arg(std::min(a, b) + 1).arg(std::max(a, b) + 1)};
                break;
            }
        }
        if (problem.day >= 0)
            break;
        for (int idx : order)
            out[d].append(list[idx]);
    }
    bool any = false;
    for (const auto &day : out)
        any = any || !day.isEmpty();
    if (problem.day < 0 && !any)
        problem.message = TR("至少需要一节课");
    if (!problem.message.isEmpty()) {
        if (problem.day >= 0) {
            showDay(problem.day);
            if (problem.row >= 0 && problem.row < m_rows.size()) {
                QLineEdit *field = problem.endField ? m_rows[problem.row].end : m_rows[problem.row].start;
                setInvalid(field, true);
                field->setFocus();
                m_scroll->ensureWidgetVisible(field, 0, 12);
            }
        }
        toast(problem.message, true);
        shake();
        return;
    }
    QString saveError;
    if (!Schedule::saveWeek(out, &saveError)) {
        toast(saveError, true);
        shake();
        return;
    }
    accept();
}
