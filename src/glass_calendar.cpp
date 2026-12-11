#include "glass_calendar.h"

#include <QDateTime>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>

#include "glass_backdrop.h"
#include "glass_widgets.h"
#include "liquid_lens.h"

#include "i18n.h"

namespace {

// 弹层几何（逻辑 px）。窗口 = 卡片 + 四周透明边（放投影）
constexpr double kSideMargin = 20.0;
constexpr double kTopMargin = 12.0;
constexpr double kBottomMargin = 28.0;
constexpr double kCardW = 316.0;
constexpr double kCardRadius = 16.0;
constexpr double kPad = 14.0;
constexpr double kHeaderY = 12.0;
constexpr double kWeekY = 52.0;
constexpr double kWeekH = 22.0;
constexpr double kGridY = 76.0;
constexpr int kRows = 6;
constexpr double kPopupFrostSigma = 14.0; // 与下拉弹层同款磨砂
constexpr double kSlideDist = 34.0;       // 换月时内容横移的距离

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

inline quint64 mixHash(quint64 h, quint64 v)
{
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h;
}

QString weekdayShort(int dayOfWeek)
{
    return I18n::weekdayShort(dayOfWeek - 1); // 周一 / 週一 / Mon
}

// 线条箭头：angle 0 = 朝右（›），180 = 朝左（‹），90 = 朝下（⌄）
void drawChevron(QPainter &p, const QPointF &c, double size, double angleDeg, const QColor &color, double width)
{
    p.save();
    p.translate(c);
    p.rotate(angleDeg);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath ch;
    ch.moveTo(-size * 0.35, -size * 0.7);
    ch.lineTo(size * 0.35, 0.0);
    ch.lineTo(-size * 0.35, size * 0.7);
    p.drawPath(ch);
    p.restore();
}

// 小日历图标（日期框左侧）
void drawCalendarGlyph(QPainter &p, const QRectF &r, const QColor &c)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double s = std::min(r.width(), r.height());
    const QPointF o = r.center();
    p.setPen(QPen(c, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const QRectF body(o.x() - s * 0.42, o.y() - s * 0.34, s * 0.84, s * 0.78);
    p.drawRoundedRect(body, s * 0.14, s * 0.14);
    p.drawLine(QPointF(body.left(), body.top() + s * 0.22), QPointF(body.right(), body.top() + s * 0.22));
    p.drawLine(QPointF(o.x() - s * 0.20, body.top() - s * 0.10), QPointF(o.x() - s * 0.20, body.top() + s * 0.08));
    p.drawLine(QPointF(o.x() + s * 0.20, body.top() - s * 0.10), QPointF(o.x() + s * 0.20, body.top() + s * 0.08));
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawEllipse(QPointF(o.x() + s * 0.16, body.top() + s * 0.48), s * 0.07, s * 0.07);
    p.restore();
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// GlassCalendarPopup：自绘玻璃日历弹层
// ═════════════════════════════════════════════════════════════════════════════
class GlassCalendarPopup : public QWidget
{
public:
    explicit GlassCalendarPopup(GlassDateEdit *field)
        : QWidget(field, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint)
        , m_field(field)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoMouseReplay); // 点外面关掉弹层的那一下不再重放给日期框（否则会立刻又弹开）
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        m_selected = field->date();
        m_year = m_selected.year();
        m_month = m_selected.month();
        m_yearBase = m_year - (m_year % 12);
        setFixedSize(qCeil(kCardW + 2 * kSideMargin), qCeil(cardHeight() + kTopMargin + kBottomMargin));
        m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
    }

    ~GlassCalendarPopup() override
    {
        detachOwner();
    }

    void popup()
    {
        m_owner = glassDialogOf(m_field);
        if (m_owner)
            m_owner->addOverlay(this); // 先登记：实时模式下上屏前就已对捕获不可见

        // 卡片左缘对齐日期框（框体左右各内缩 2px），放在框下方；下方放不下就翻到上方
        const QPoint fieldTop = m_field->mapToGlobal(QPoint(0, 0));
        const int fieldH = m_field->height();
        QPoint cardPos(fieldTop.x() + 2, fieldTop.y() + fieldH + 4);
        QRect avail(0, 0, 4000, 4000);
        if (QScreen *scr = m_field->screen())
            avail = scr->availableGeometry();
        const int ch = qCeil(cardHeight());
        if (cardPos.y() + ch > avail.bottom() - 6 && fieldTop.y() - 4 - ch >= avail.top() + 6)
            cardPos.setY(fieldTop.y() - 4 - ch);
        cardPos.setX(std::clamp(cardPos.x(), avail.left() + 6, std::max(avail.left() + 6, avail.right() - 6 - int(kCardW))));
        m_base = cardPos - QPoint(int(kSideMargin), int(kTopMargin));

        snapMarker();
        m_popY.snap(-8.0);
        m_popY.target = 0.0;
        m_popScale.snap(0.955);
        m_popScale.target = 1.0;
        m_opacity.start(0.0, 1.0, 0.14);
        setWindowOpacity(0.0);
        move(m_base + QPoint(0, -8));
        show();
        raise();
        activateWindow();
        setFocus(Qt::PopupFocusReason);
        if (m_owner) {
            m_owner->overlayMoved();
            m_conn = QObject::connect(m_owner, &GlassDialog::glassUpdated, this, [this] { refreshBackdrop(); });
        }
        refreshBackdrop();
        m_driver->kick();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const GlassTheme &t = glassThemeOf(m_field);
        const qreal dpr = devicePixelRatioF();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::TextAntialiasing);
        const QRectF c = card();
        // 入场：以卡片顶边中点为锚轻微放大回弹（果冻）
        const QPointF anchor(c.center().x(), c.top());
        p.translate(anchor);
        p.scale(m_popScale.x, m_popScale.x);
        p.translate(-anchor);

        // 投影 + 玻璃卡片
        qreal pad = 0;
        const QImage sh = LiquidLens::shadow(c.size(), kCardRadius, 7.0, QColor(0, 0, 0, t.dark ? 96 : 52), dpr, &pad);
        p.drawImage(c.topLeft() - QPointF(pad, pad - 5.0), sh);
        p.drawImage(c.topLeft(), glassImage(t));

        p.translate(c.topLeft());
        paintHeader(p, t);
        const QRectF clip(0.0, kWeekY - 2.0, kCardW, cardHeight() - kWeekY);
        p.save();
        p.setClipRect(clip);
        if (!m_zoomFrom.isNull()) {
            // 日 ⇄ 月 ⇄ 年：旧视图放大（或缩小）淡出，新视图从反方向收拢淡入
            const double f = clamp01(m_zoomFade.value);
            const QPointF zc(kCardW / 2.0, (kWeekY + cardHeight()) / 2.0);
            const double oldScale = m_zoomIn ? 1.0 + 0.10 * f : 1.0 - 0.08 * f;
            p.save();
            p.setOpacity(1.0 - f);
            p.translate(zc);
            p.scale(oldScale, oldScale);
            p.translate(-zc);
            p.drawImage(QPointF(0, 0), m_zoomFrom);
            p.restore();
            p.save();
            p.setOpacity(f);
            p.translate(zc);
            p.scale(m_zoom.x, m_zoom.x);
            p.translate(-zc);
            paintContent(p, t);
            p.restore();
        } else if (!m_slideFrom.isNull()) {
            // 换月：新内容从前进方向滑入，旧内容朝反方向滑出，二者交叉淡化
            const double off = m_slide.x;
            const double k = clamp01(std::abs(off) / kSlideDist);
            p.save();
            p.setOpacity(k);
            p.drawImage(QPointF(off - m_slideDir * kSlideDist, 0.0), m_slideFrom);
            p.restore();
            p.save();
            p.setOpacity(1.0 - k);
            p.translate(off, 0.0);
            paintContent(p, t);
            p.restore();
        } else {
            paintContent(p, t);
        }
        p.restore();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        int cell = -1;
        const Hot hot = hitTest(event->position() - card().topLeft(), &cell);
        if (hot != m_hot || cell != m_hotCell) {
            m_hot = hot;
            m_hotCell = cell;
            setCursor(hot == HotNone ? Qt::ArrowCursor : Qt::PointingHandCursor);
            update();
        }
    }

    void leaveEvent(QEvent *) override
    {
        m_hot = HotNone;
        m_hotCell = -1;
        update();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (!card().contains(event->position())) {
            hide(); // 点在卡片外（投影透明边）：与点弹层外面一样，直接关
            return;
        }
        if (event->button() != Qt::LeftButton)
            return;
        m_pressHot = hitTest(event->position() - card().topLeft(), &m_pressCell);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton || m_closing)
            return;
        int cell = -1;
        const Hot hot = hitTest(event->position() - card().topLeft(), &cell);
        const Hot pressed = m_pressHot;
        const int pressedCell = m_pressCell;
        m_pressHot = HotNone;
        m_pressCell = -1;
        if (hot == HotNone || hot != pressed || (hot == HotCell && cell != pressedCell))
            return;
        switch (hot) {
        case HotTitle:
            if (m_view == Days)
                setView(Months, false);
            else if (m_view == Months) {
                m_yearBase = m_year - (m_year % 12);
                setView(Years, false);
            }
            break;
        case HotToday: {
            const QDate today = QDate::currentDate();
            if (m_view != Days)
                setView(Days, true);
            showMonth(today.year(), today.month(), QDate(today.year(), today.month(), 1) < QDate(m_year, m_month, 1) ? -1 : 1);
            commit(today);
            break;
        }
        case HotPrev:
            step(-1);
            break;
        case HotNext:
            step(1);
            break;
        case HotCell:
            activateCell(cell);
            break;
        default:
            break;
        }
    }

    void wheelEvent(QWheelEvent *event) override
    {
        // 滚轮只翻日历的“页”（月 / 年 / 十二年），不改选中的日期
        m_wheel += event->angleDelta().y();
        while (m_wheel >= 120) {
            step(-1);
            m_wheel -= 120;
        }
        while (m_wheel <= -120) {
            step(1);
            m_wheel += 120;
        }
        event->accept();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        const int key = event->key();
        if (key == Qt::Key_Escape) {
            hide();
            return;
        }
        if (m_view != Days) {
            if (key == Qt::Key_Left || key == Qt::Key_Up || key == Qt::Key_PageUp)
                step(-1);
            else if (key == Qt::Key_Right || key == Qt::Key_Down || key == Qt::Key_PageDown)
                step(1);
            else if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space)
                setView(m_view == Years ? Months : Days, true);
            return;
        }
        int days = 0;
        switch (key) {
        case Qt::Key_Left:
            days = -1;
            break;
        case Qt::Key_Right:
            days = 1;
            break;
        case Qt::Key_Up:
            days = -7;
            break;
        case Qt::Key_Down:
            days = 7;
            break;
        case Qt::Key_PageUp:
            moveSelection(m_selected.addMonths(-1));
            return;
        case Qt::Key_PageDown:
            moveSelection(m_selected.addMonths(1));
            return;
        case Qt::Key_Home:
            moveSelection(QDate::currentDate());
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
            commit(m_selected);
            return;
        default:
            QWidget::keyPressEvent(event);
            return;
        }
        moveSelection(m_selected.addDays(days));
    }

    void hideEvent(QHideEvent *event) override
    {
        QWidget::hideEvent(event);
        m_driver->stop();
        detachOwner();
        if (m_field)
            m_field->popupClosed();
        deleteLater();
    }

private:
    enum View { Days, Months, Years };
    enum Hot { HotNone, HotTitle, HotToday, HotPrev, HotNext, HotCell };

    bool annotated() const { return bool(m_field && m_field->dayAnnotator()); }
    double cellH() const { return annotated() ? 42.0 : 34.0; }
    double cardHeight() const { return kGridY + kRows * cellH() + 12.0; }
    QRectF card() const
    {
        return QRectF(kSideMargin, kTopMargin, kCardW, cardHeight());
    }

    QFont uiFont(int px, QFont::Weight weight = QFont::Normal) const
    {
        QFont f = m_field ? m_field->font() : QWidget::font();
        f.setPixelSize(px);
        f.setWeight(weight);
        return f;
    }

    QString titleText() const
    {
        if (m_view == Days)
            return I18n::isEnglish() ? I18n::monthLong(m_month) + u' ' + QString::number(m_year)
                                     : QStringLiteral("%1年%2月").arg(m_year).arg(m_month);
        if (m_view == Months)
            return I18n::isEnglish() ? QString::number(m_year) : QStringLiteral("%1年").arg(m_year);
        return QStringLiteral("%1 – %2").arg(m_yearBase).arg(m_yearBase + 11);
    }

    QRectF nextRect() const { return QRectF(kCardW - kPad - 28.0, kHeaderY + 3.0, 28.0, 28.0); }
    QRectF prevRect() const { return nextRect().translated(-32.0, 0.0); }
    QRectF todayRect() const { return QRectF(prevRect().left() - 56.0, kHeaderY + 4.0, 48.0, 26.0); }
    QRectF titleRect() const
    {
        const double w = QFontMetricsF(uiFont(16, QFont::DemiBold)).horizontalAdvance(titleText());
        return QRectF(kPad - 8.0, kHeaderY + 1.0, w + (m_view == Years ? 16.0 : 34.0), 32.0);
    }

    // 当前视图的格子
    int cellCount() const { return m_view == Days ? 7 * kRows : 12; }
    QRectF gridArea() const
    {
        if (m_view == Days)
            return QRectF(kPad, kGridY, kCardW - 2.0 * kPad, kRows * cellH());
        const double top = kWeekY + 4.0;
        return QRectF(kPad, top, kCardW - 2.0 * kPad, kGridY + kRows * cellH() - top);
    }
    QRectF cellRect(int i) const
    {
        const QRectF a = gridArea();
        const int cols = m_view == Days ? 7 : 3;
        const int rows = m_view == Days ? kRows : 4;
        const double w = a.width() / cols, h = a.height() / rows;
        return QRectF(a.left() + (i % cols) * w, a.top() + (i / cols) * h, w, h);
    }
    // 格子里那块“药丸”（悬停底 / 今天描边 / 选中玻璃片的形状）
    QRectF pillRect(int i) const
    {
        const QRectF r = cellRect(i);
        if (m_view == Days) {
            const double w = std::min(r.width() - 5.0, 38.0), h = r.height() - 4.0;
            return QRectF(r.center().x() - w / 2.0, r.center().y() - h / 2.0, w, h);
        }
        return r.adjusted(6.0, 6.0, -6.0, -6.0);
    }
    int cellAt(const QPointF &pos) const
    {
        if (!gridArea().contains(pos))
            return -1;
        for (int i = 0; i < cellCount(); ++i) {
            if (cellRect(i).contains(pos))
                return i;
        }
        return -1;
    }
    QDate gridStart() const
    {
        const QDate first(m_year, m_month, 1);
        return first.addDays(-(first.dayOfWeek() - 1));
    }
    bool inRange(const QDate &d) const
    {
        return d.isValid() && d >= m_field->minimumDate() && d <= m_field->maximumDate();
    }

    Hot hitTest(const QPointF &pos, int *cell) const
    {
        *cell = -1;
        if (nextRect().contains(pos))
            return HotNext;
        if (prevRect().contains(pos))
            return HotPrev;
        if (todayRect().contains(pos))
            return HotToday;
        if (m_view != Years && titleRect().contains(pos))
            return HotTitle;
        const int c = cellAt(pos);
        if (c < 0)
            return HotNone;
        if (m_view == Days && !inRange(gridStart().addDays(c)))
            return HotNone;
        *cell = c;
        return HotCell;
    }

    GlassDayNote noteFor(const QDate &d)
    {
        if (!annotated())
            return {};
        const qint64 key = d.toJulianDay();
        auto it = m_notes.constFind(key);
        if (it != m_notes.constEnd())
            return it.value();
        const GlassDayNote n = m_field->dayAnnotator()(d);
        m_notes.insert(key, n);
        return n;
    }

    // —— 动作 ——
    void step(int dir)
    {
        if (m_view == Days) {
            const QDate first = QDate(m_year, m_month, 1).addMonths(dir);
            showMonth(first.year(), first.month(), dir);
        } else if (m_view == Months) {
            beginSlide(dir);
            m_year += dir;
        } else {
            beginSlide(dir);
            m_yearBase += 12 * dir;
        }
        update();
    }

    void beginSlide(int dir)
    {
        if (!isVisible() || dir == 0)
            return;
        m_zoomFrom = QImage();
        m_slideFrom = snapshotContent();
        m_slideDir = dir > 0 ? 1 : -1;
        m_slide.snap(m_slideDir * kSlideDist);
        m_slide.target = 0.0;
        m_driver->kick();
    }

    void showMonth(int year, int month, int slideDir)
    {
        if (year == m_year && month == m_month)
            return;
        beginSlide(slideDir);
        m_year = year;
        m_month = month;
        snapMarker();
        update();
    }

    void setView(View v, bool zoomIn)
    {
        if (v == m_view)
            return;
        m_slideFrom = QImage();
        m_zoomFrom = isVisible() ? snapshotContent() : QImage();
        m_zoomIn = zoomIn;
        m_view = v;
        m_zoom.snap(zoomIn ? 0.90 : 1.08);
        m_zoom.target = 1.0;
        m_zoomFade.start(0.0, 1.0, 0.20);
        m_hot = HotNone;
        m_hotCell = -1;
        snapMarker();
        m_driver->kick();
        update();
    }

    void activateCell(int cell)
    {
        if (m_view == Days) {
            const QDate d = gridStart().addDays(cell);
            if (!inRange(d))
                return;
            if (d.month() != m_month || d.year() != m_year)
                showMonth(d.year(), d.month(), d < QDate(m_year, m_month, 1) ? -1 : 1);
            commit(d);
        } else if (m_view == Months) {
            m_month = cell + 1;
            setView(Days, true);
        } else {
            m_year = m_yearBase + cell;
            setView(Months, true);
        }
    }

    // 方向键 / 翻页键移动选中（跨月时日历跟着滑过去），不关闭
    void moveSelection(const QDate &d)
    {
        if (!inRange(d))
            return;
        if (d.year() != m_year || d.month() != m_month)
            showMonth(d.year(), d.month(), d < QDate(m_year, m_month, 1) ? -1 : 1);
        select(d);
    }

    void select(const QDate &d)
    {
        const bool wasVisible = markerVisible(m_selected);
        m_selected = d;
        QPointF to;
        if (!markerCenter(d, &to))
            return;
        if (!wasVisible) {
            m_selX.snap(to.x());
            m_selY.snap(to.y());
        } else {
            m_selX.target = to.x();
            m_selY.target = to.y();
        }
        m_selPop.v += 2.2; // 落位时 Q 弹一下
        m_driver->kick();
        update();
    }

    // 点选 / 回车：日期框立刻更新，选中玻璃片滑到位后弹层再淡出
    void commit(const QDate &d)
    {
        if (!inRange(d) || m_closing)
            return;
        select(d);
        if (m_field)
            m_field->setDate(d);
        m_closing = true;
        QTimer::singleShot(170, this, [this] {
            m_opacity.start(m_opacity.value, 0.0, 0.12);
            m_popY.target = -5.0;
            m_driver->kick();
        });
    }

    bool markerVisible(const QDate &d) const
    {
        QPointF c;
        return markerCenter(d, &c);
    }

    bool markerCenter(const QDate &d, QPointF *c) const
    {
        if (!d.isValid())
            return false;
        if (m_view == Days) {
            const qint64 i = gridStart().daysTo(d);
            if (i < 0 || i >= 7 * kRows)
                return false;
            *c = pillRect(int(i)).center();
            return true;
        }
        if (m_view == Months) {
            if (d.year() != m_year)
                return false;
            *c = pillRect(d.month() - 1).center();
            return true;
        }
        const int i = d.year() - m_yearBase;
        if (i < 0 || i >= 12)
            return false;
        *c = pillRect(i).center();
        return true;
    }

    void snapMarker()
    {
        QPointF c;
        if (markerCenter(m_selected, &c)) {
            m_selX.snap(c.x());
            m_selY.snap(c.y());
        }
    }

    void refreshBackdrop()
    {
        if (!m_owner || !isVisible())
            return;
        const qreal dpr = devicePixelRatioF();
        const int pad = qRound(24 * dpr);
        const QRect region = GlassBackdrop::windowRectPhys(this).adjusted(-pad, -pad, pad, pad);
        m_backdrop.setFrame(m_owner->frameForOverlay(region, kPopupFrostSigma * dpr));
        update();
    }

    void detachOwner()
    {
        if (m_conn)
            QObject::disconnect(m_conn);
        m_conn = QMetaObject::Connection();
        if (m_owner)
            m_owner->removeOverlay(this);
        m_owner = nullptr;
    }

    bool tick(double dt)
    {
        bool moving = m_popY.step(dt);
        moving |= m_popScale.step(dt);
        moving |= m_opacity.step(dt);
        moving |= m_selX.step(dt);
        moving |= m_selY.step(dt);
        moving |= m_selPop.step(dt);
        if (!m_slideFrom.isNull()) {
            if (!m_slide.step(dt))
                m_slideFrom = QImage();
            moving = true;
        }
        if (!m_zoomFrom.isNull()) {
            const bool z = m_zoom.step(dt);
            const bool f = m_zoomFade.step(dt);
            if (!z && !f)
                m_zoomFrom = QImage();
            moving = true;
        }
        move(m_base + QPoint(0, qRound(m_popY.x)));
        setWindowOpacity(clamp01(m_opacity.value));
        update();
        if (m_closing && !m_opacity.active && m_opacity.value <= 0.001) {
            hide();
            return false;
        }
        return moving || m_closing;
    }

    // —— 绘制 ——
    const QImage &glassImage(const GlassTheme &t)
    {
        const qreal dpr = devicePixelRatioF();
        const QRect wr = GlassBackdrop::windowRectPhys(this);
        const LiveCapture::Frame &f = m_backdrop.frame();
        quint64 key = mixHash(1469598103934665603ull, f.seq);
        key = mixHash(key, (quint64(quint32(f.regionPhys.x())) << 32) | quint32(f.regionPhys.y()));
        key = mixHash(key, (quint64(quint32(wr.x())) << 32) | quint32(wr.y()));
        key = mixHash(key, quint64(qRound(dpr * 100.0)));
        key = mixHash(key, t.dark ? 2u : 1u);
        key = mixHash(key, quint64(qRound(cardHeight())));
        if (key == m_glassKey && !m_glass.isNull())
            return m_glass;
        m_glassKey = key;
        LiquidLens::Source src;
        if (m_backdrop.isValid()) {
            const QRectF c = card();
            src.image = f.frost;
            src.pxPerLogical = f.scale * dpr;
            src.origin = QPointF((f.regionPhys.x() - wr.x()) / dpr - c.left(), (f.regionPhys.y() - wr.y()) / dpr - c.top());
        }
        LiquidLens::Style st;
        st.radius = kCardRadius;
        st.bevel = 12.0;
        st.refraction = 9.0;
        st.dispersion = 0.12;
        st.tint = src.isNull() ? (t.dark ? QColor(32, 34, 40, 248) : QColor(248, 249, 251, 248)) : t.popupTint;
        st.tintRimFade = 0.3;
        st.milk = t.dark ? 0.0 : 0.04;
        st.specular = t.specular;
        st.fresnel = 0.08;
        st.edgeShade = t.dark ? 0.14 : 0.07;
        m_glass = LiquidLens::render(src, card().size(), st, dpr);
        return m_glass;
    }

    // 选中玻璃片（有色玻璃，与主按钮同款）
    const QImage &markerImage(const GlassTheme &t, const QSizeF &size)
    {
        const qreal dpr = devicePixelRatioF();
        quint64 key = mixHash(qRound(size.width() * 8.0), qRound(size.height() * 8.0));
        key = mixHash(key, quint64(qRound(dpr * 100.0)));
        key = mixHash(key, t.accent.rgba());
        if (key == m_markerKey && !m_marker.isNull())
            return m_marker;
        m_markerKey = key;
        LiquidLens::Style st;
        st.radius = std::min(size.width(), size.height()) * 0.36;
        st.bevel = std::min(8.0, size.height() * 0.30);
        st.refraction = 4.0;
        st.magnify = 1.0;
        st.tint = withAlpha(t.accent, 0.94);
        st.tintRimFade = 0.16;
        st.milk = 0.0;
        st.specular = t.specular * 1.05;
        st.fresnel = 0.10;
        st.edgeShade = t.dark ? 0.12 : 0.05;
        m_marker = LiquidLens::renderStatic(size, st, dpr);
        return m_marker;
    }

    void paintHeader(QPainter &p, const GlassTheme &t)
    {
        // 标题（可点：日 → 月 → 年）
        const QRectF tr = titleRect();
        const bool titleHot = m_hot == HotTitle;
        if (titleHot)
            p.fillPath(roundedPath(tr, 9.0), t.hoverFill);
        p.setFont(uiFont(16, QFont::DemiBold));
        p.setPen(t.text);
        p.drawText(tr.adjusted(8.0, 0.0, 0.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft, titleText());
        if (m_view != Years) {
            const double w = QFontMetricsF(uiFont(16, QFont::DemiBold)).horizontalAdvance(titleText());
            drawChevron(p, QPointF(tr.left() + 8.0 + w + 11.0, tr.center().y() + 0.5), 5.5, 90.0,
                        titleHot ? t.text : t.textSecondary, 1.6);
        }

        // 今天
        const QRectF td = todayRect();
        if (m_hot == HotToday)
            p.fillPath(roundedPath(td, td.height() / 2.0), withAlpha(t.accent, t.dark ? 0.22 : 0.12));
        p.setFont(uiFont(13, QFont::DemiBold));
        p.setPen(t.accentText);
        p.drawText(td, Qt::AlignCenter, TR("今天"));

        // ‹ ›
        for (int i = 0; i < 2; ++i) {
            const QRectF r = i == 0 ? prevRect() : nextRect();
            const bool hot = m_hot == (i == 0 ? HotPrev : HotNext);
            if (hot)
                p.fillPath(roundedPath(r, r.height() / 2.0), t.hoverFill);
            drawChevron(p, r.center(), 6.0, i == 0 ? 180.0 : 0.0, hot ? t.text : t.textSecondary, 1.8);
        }
    }

    void paintContent(QPainter &p, const GlassTheme &t)
    {
        const QDate today = QDate::currentDate();
        if (m_view == Days) {
            // 星期行（周一起；六日偏红，与旧日历一致）
            p.setFont(uiFont(12, QFont::Medium));
            const QRectF a = gridArea();
            const double w = a.width() / 7.0;
            for (int i = 0; i < 7; ++i) {
                p.setPen(i >= 5 ? withAlpha(t.red, 0.85) : t.textSecondary);
                p.drawText(QRectF(a.left() + i * w, kWeekY, w, kWeekH), Qt::AlignCenter, I18n::weekdayShort(i));
            }
        }

        // 选中玻璃片：先画（字压在它上面），位置是会滑行的弹簧
        const bool selVisible = markerVisible(m_selected);
        int selIndex = -1;
        if (selVisible) {
            if (m_view == Days)
                selIndex = int(gridStart().daysTo(m_selected));
            else if (m_view == Months)
                selIndex = m_selected.month() - 1;
            else
                selIndex = m_selected.year() - m_yearBase;
            const QRectF pr = pillRect(std::max(0, selIndex));
            const double s = std::clamp(m_selPop.x, 0.75, 1.25);
            const QSizeF size(pr.width() * s, pr.height() * s);
            const QPointF c(m_selX.x, m_selY.x);
            const QRectF r(c.x() - size.width() / 2.0, c.y() - size.height() / 2.0, size.width(), size.height());
            qreal pad = 0;
            const QImage sh = LiquidLens::shadow(pr.size(), std::min(pr.width(), pr.height()) * 0.36, 3.5,
                                                 QColor(0, 0, 0, t.dark ? 90 : 46), devicePixelRatioF(), &pad);
            p.drawImage(QRectF(r.left() - pad * s, r.top() - pad * s + 2.0, (pr.width() + 2 * pad) * s,
                               (pr.height() + 2 * pad) * s),
                        sh);
            p.drawImage(r, markerImage(t, pr.size()));
        }

        const int n = cellCount();
        const QPointF markerC(m_selX.x, m_selY.x);
        for (int i = 0; i < n; ++i) {
            const QRectF cr = cellRect(i);
            const QRectF pr = pillRect(i);
            // 字变白的程度跟着滑行中的玻璃片走：玻璃片滑到哪一格，哪一格的字才变白
            // （选中瞬间就变白的话，玻璃片还没到，白字落在浅底上会“消失”一下）
            const double cover = selVisible
                ? clamp01(1.0 - std::hypot(pr.center().x() - markerC.x(), pr.center().y() - markerC.y()) / (pr.width() * 0.8))
                : 0.0;
            const bool selected = cover > 0.5;
            const bool hot = m_hot == HotCell && m_hotCell == i && i != selIndex;
            QString label;
            bool isToday = false, dim = false, disabled = false, weekend = false;
            GlassDayNote note;
            if (m_view == Days) {
                const QDate d = gridStart().addDays(i);
                label = QString::number(d.day());
                isToday = d == today;
                dim = d.month() != m_month;
                disabled = !inRange(d);
                weekend = d.dayOfWeek() >= 6;
                note = noteFor(d);
            } else if (m_view == Months) {
                label = I18n::monthShort(i + 1);
                isToday = today.year() == m_year && today.month() == i + 1;
            } else {
                label = QString::number(m_yearBase + i);
                isToday = today.year() == m_yearBase + i;
            }
            if (hot)
                p.fillPath(roundedPath(pr, std::min(pr.width(), pr.height()) * 0.36), t.hoverFill);
            if (isToday && cover < 0.99) {
                p.setPen(QPen(withAlpha(t.accent, 0.85 * (1.0 - cover)), 1.4));
                p.setBrush(Qt::NoBrush);
                p.drawPath(roundedPath(pr.adjusted(0.7, 0.7, -0.7, -0.7), std::min(pr.width(), pr.height()) * 0.36));
            }
            QColor fg = t.text;
            if (disabled)
                fg = t.textDisabled;
            else if (dim)
                fg = t.textTertiary;
            else if (isToday)
                fg = t.accentText;
            else if (weekend)
                fg = mix(t.text, t.red, 0.70);
            fg = mix(fg, QColor(Qt::white), cover);
            const bool strong = selected || isToday;
            if (m_view == Days && !note.text.isEmpty()) {
                p.setFont(uiFont(15, strong ? QFont::DemiBold : QFont::Normal));
                p.setPen(fg);
                p.drawText(QRectF(cr.left(), cr.top() + 3.0, cr.width(), cr.height() * 0.56), Qt::AlignHCenter | Qt::AlignBottom,
                           label);
                QColor nc = note.highlight ? t.accentText : t.textSecondary;
                if (dim || disabled)
                    nc = t.textTertiary;
                nc = mix(nc, withAlpha(QColor(Qt::white), 0.86), cover);
                p.setFont(uiFont(10, note.highlight ? QFont::DemiBold : QFont::Normal));
                p.setPen(nc);
                const QRectF nr(cr.left() + 1.0, cr.top() + cr.height() * 0.56 + 1.0, cr.width() - 2.0, cr.height() * 0.40);
                p.drawText(nr, Qt::AlignHCenter | Qt::AlignTop,
                           QFontMetrics(p.font()).elidedText(note.text, Qt::ElideRight, int(nr.width())));
            } else {
                p.setFont(uiFont(15, strong ? QFont::DemiBold : QFont::Normal));
                p.setPen(fg);
                p.drawText(cr, Qt::AlignCenter, label);
            }
        }
    }

    QImage snapshotContent()
    {
        const GlassTheme &t = glassThemeOf(m_field);
        const qreal dpr = devicePixelRatioF();
        QImage img(std::max(1, qCeil(kCardW * dpr)), std::max(1, qCeil(cardHeight() * dpr)),
                   QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        img.setDevicePixelRatio(dpr);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::TextAntialiasing);
        paintContent(p, t);
        return img;
    }

    GlassDateEdit *m_field;
    QPointer<GlassDialog> m_owner;
    QMetaObject::Connection m_conn;
    GlassBackdrop m_backdrop;
    QImage m_glass;
    quint64 m_glassKey = 0;
    QImage m_marker;
    quint64 m_markerKey = 0;
    View m_view = Days;
    int m_year = 2000;
    int m_month = 1;
    int m_yearBase = 2000;
    QDate m_selected;
    Hot m_hot = HotNone;
    int m_hotCell = -1;
    Hot m_pressHot = HotNone;
    int m_pressCell = -1;
    QHash<qint64, GlassDayNote> m_notes;
    QPoint m_base;
    bool m_closing = false;
    int m_wheel = 0;
    Spring m_popY{420.0, 0.34, 0.0, 0.05};
    Spring m_popScale{380.0, 0.42, 1.0, 0.0005};
    Tween m_opacity;
    Spring m_slide{420.0, 0.86, 0.0, 0.2};
    QImage m_slideFrom;
    int m_slideDir = 0;
    Spring m_zoom{380.0, 0.80, 1.0, 0.0005};
    Tween m_zoomFade;
    QImage m_zoomFrom;
    bool m_zoomIn = true;
    Spring m_selX{520.0, 0.62, 0.0, 0.05};
    Spring m_selY{520.0, 0.62, 0.0, 0.05};
    Spring m_selPop{600.0, 0.30, 1.0, 0.0005};
    SpringDriver *m_driver = nullptr;
};

// ═════════════════════════════════════════════════════════════════════════════
// GlassDateEdit
// ═════════════════════════════════════════════════════════════════════════════
GlassDateEdit::GlassDateEdit(const QDate &date, QWidget *parent)
    : QWidget(parent)
    , m_date(date.isValid() ? date : QDate::currentDate())
    , m_min(1900, 1, 1)
    , m_max(2199, 12, 31)
{
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

GlassDateEdit::~GlassDateEdit() = default;

void GlassDateEdit::setDate(const QDate &date)
{
    if (!date.isValid())
        return;
    const QDate d = std::clamp(date, m_min, m_max);
    if (d == m_date)
        return;
    m_date = d;
    update();
    emit dateChanged(d);
}

void GlassDateEdit::setDateRange(const QDate &min, const QDate &max)
{
    if (!min.isValid() || !max.isValid() || max < min)
        return;
    m_min = min;
    m_max = max;
    setDate(std::clamp(m_date, m_min, m_max));
}

bool GlassDateEdit::isPopupVisible() const
{
    return m_popup && m_popup->isVisible();
}

QSize GlassDateEdit::sizeHint() const
{
    return QSize(210, 34);
}

QSize GlassDateEdit::minimumSizeHint() const
{
    return QSize(150, 34);
}

bool GlassDateEdit::tick(double dt)
{
    bool moving = m_focus.step(dt);
    moving |= m_hover.step(dt);
    moving |= m_press.step(dt);
    moving |= m_open.step(dt);
    update();
    return moving;
}

void GlassDateEdit::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    const bool enabled = isEnabled();
    const double hov = enabled ? clamp01(m_hover.x) : 0.0;
    const double open = clamp01(m_open.x);
    // 按下：轻轻一缩，松手回弹
    const double s = 1.0 - 0.025 * m_press.x;
    const QPointF c = QRectF(rect()).center();
    p.translate(c);
    p.scale(s, s);
    p.translate(-c);

    // 与玻璃输入框同一套外观：圆角 8、半透明底、1px 细边（聚焦 / 展开时为强调色）
    const QRectF body = QRectF(rect()).adjusted(2.5, 2.5, -2.5, -2.5);
    QColor fill = enabled ? t.fieldFill : t.fieldFillDisabled;
    if (enabled && hov > 0.0)
        fill = mix(fill, mix(fill, t.dark ? QColor(255, 255, 255, 60) : QColor(255, 255, 255, 255), 0.5), hov * 0.6);
    p.fillPath(roundedPath(body, 8.0), fill);
    const double focus = std::max(clamp01(m_focus.x), open);
    p.setPen(QPen(mix(t.fieldBorder, t.fieldFocus, focus), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawPath(roundedPath(body, 8.0));
    if (focus > 0.01) {
        // 聚焦光环：与玻璃输入框同款
        const double grow = std::clamp(1.0 - m_focus.x, -0.6, 1.0) * 3.0;
        const QRectF r = QRectF(rect()).adjusted(1.0 + grow, 1.0 + grow, -1.0 - grow, -1.0 - grow);
        p.setPen(QPen(withAlpha(t.fieldFocus, 0.34 * focus), 2.4));
        p.drawPath(roundedPath(r, 9.5));
    }

    const QColor fg = enabled ? t.text : t.textDisabled;
    const QColor fg2 = enabled ? t.textSecondary : t.textDisabled;
    drawCalendarGlyph(p, QRectF(body.left() + 9.0, body.center().y() - 8.0, 16.0, 16.0), fg2);
    QFont f = font();
    f.setPixelSize(13);
    p.setFont(f);
    const QString main = m_date.toString(QStringLiteral("yyyy-MM-dd"));
    const QFontMetricsF fm(f);
    const double x0 = body.left() + 32.0;
    p.setPen(fg);
    p.drawText(QRectF(x0, body.top(), fm.horizontalAdvance(main) + 4.0, body.height()), Qt::AlignVCenter | Qt::AlignLeft,
               main);
    p.setPen(fg2);
    p.drawText(QRectF(x0 + fm.horizontalAdvance(main) + 8.0, body.top(), 60.0, body.height()),
               Qt::AlignVCenter | Qt::AlignLeft, weekdayShort(m_date.dayOfWeek()));

    // 右侧箭头：展开时翻转朝上
    drawChevron(p, QPointF(body.right() - 15.0, body.center().y() + (1.0 - 2.0 * open) * 0.8), 4.6,
                90.0 - 180.0 * open, mix(fg2, t.fieldFocus, open), 1.6);
}

void GlassDateEdit::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    m_press.target = 1.0;
    m_driver->kick();
    // 这一下正是关掉弹层的那次点击（弹层刚收起）：不立刻再弹开
    if (QDateTime::currentMSecsSinceEpoch() - m_closedAt < 220)
        return;
    openPopup();
}

void GlassDateEdit::mouseReleaseEvent(QMouseEvent *event)
{
    m_press.target = 0.0;
    m_press.v -= 3.0; // 松手鼓一下再回弹
    m_driver->kick();
    QWidget::mouseReleaseEvent(event);
}

void GlassDateEdit::keyPressEvent(QKeyEvent *event)
{
    const int key = event->key();
    if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_F4
        || (key == Qt::Key_Down && (event->modifiers() & Qt::AltModifier))) {
        openPopup();
        return;
    }
    // 不做上下微调：方向键 / 翻页键原样交给外层（旧日期框会悄悄把年份往上翻）
    event->ignore();
}

void GlassDateEdit::wheelEvent(QWheelEvent *event)
{
    event->ignore(); // 滚轮不改日期：交还给外层（滚动区）
}

void GlassDateEdit::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    m_focus.target = 1.0;
    m_driver->kick();
}

void GlassDateEdit::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    if (isPopupVisible())
        return; // 焦点只是暂时交给弹层
    m_focus.target = 0.0;
    m_driver->kick();
}

void GlassDateEdit::enterEvent(QEnterEvent *event)
{
    m_hover.target = 1.0;
    m_driver->kick();
    QWidget::enterEvent(event);
}

void GlassDateEdit::leaveEvent(QEvent *event)
{
    m_hover.target = 0.0;
    m_press.target = 0.0;
    m_driver->kick();
    QWidget::leaveEvent(event);
}

void GlassDateEdit::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange) {
        setCursor(isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::changeEvent(event);
}

void GlassDateEdit::openPopup()
{
    if (!isEnabled() || m_popup)
        return;
    m_popup = new GlassCalendarPopup(this);
    m_popup->popup();
    m_open.target = 1.0;
    m_focus.target = 1.0;
    m_driver->kick();
}

void GlassDateEdit::popupClosed()
{
    m_closedAt = QDateTime::currentMSecsSinceEpoch();
    m_popup = nullptr;
    m_open.target = 0.0;
    m_press.target = 0.0;
    if (!hasFocus())
        m_focus.target = 0.0;
    m_driver->kick();
}
