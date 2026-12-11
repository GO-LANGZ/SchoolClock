#include "glass_menu.h"

#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>

#include <algorithm>
#include <cmath>

#include "liquid_lens.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

constexpr int kMargin = 26;      // 窗口四周留给投影与弹开回弹的透明边（逻辑 px）
constexpr int kMinPanelW = 232;
constexpr double kPad = 6.0;     // 面板内边距
constexpr double kRadius = 16.0;
constexpr double kHeaderH = 28.0;
constexpr double kScreenW = 156.0; // 九宫格小屏幕
constexpr double kScreenH = 86.0;
constexpr double kGridH = 112.0;   // 小屏幕 + 底座 + 上下留白
constexpr double kItemH = 34.0;
constexpr double kSepH = 11.0;

QPainterPath rounded(const QRectF &r, qreal radius)
{
    QPainterPath p;
    const qreal rr = std::max<qreal>(0.0, std::min<qreal>(radius, std::min(r.width(), r.height()) / 2.0));
    p.addRoundedRect(r, rr, rr);
    return p;
}

QColor alpha(QColor c, double a)
{
    c.setAlphaF(float(std::clamp(a, 0.0, 1.0)));
    return c;
}

QFont uiFont(int px, QFont::Weight w)
{
    QFont f(QStringLiteral("Microsoft YaHei UI"));
    f.setPixelSize(px);
    f.setWeight(w);
    return f;
}

} // namespace

GlassMenu::GlassMenu(QWidget *owner)
    : QWidget(owner, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowStaysOnTopHint)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_theme = GlassTheme::make(false);
    m_opacity.snap(0.0);
    m_hotAlpha.snap(0.0);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

void GlassMenu::clear()
{
    m_entries.clear();
    m_keys.clear();
    m_labels.clear();
    m_gridTitle.clear();
    m_current.clear();
    m_onPick = nullptr;
    m_hot = m_hotCell = m_pressed = -1;
}

void GlassMenu::setAlignGrid(const QString &title, const QStringList &keys, const QStringList &labels,
                             const QString &current, std::function<void(const QString &)> onPick)
{
    m_gridTitle = title;
    m_keys = keys.mid(0, 9);
    m_labels = labels.mid(0, 9);
    m_current = current;
    m_onPick = std::move(onPick);
}

void GlassMenu::addItem(const QString &text, GlassGlyph glyph, bool enabled, bool danger, std::function<void()> action)
{
    Entry e;
    e.text = text;
    e.glyph = std::move(glyph);
    e.enabled = enabled;
    e.danger = danger;
    e.action = std::move(action);
    m_entries.append(e);
}

void GlassMenu::addSeparator()
{
    Entry e;
    e.separator = true;
    m_entries.append(e);
}

QSize GlassMenu::panelSize() const
{
    const QFontMetrics fm(uiFont(13, QFont::Normal));
    int w = kMinPanelW;
    for (const Entry &e : m_entries) {
        if (!e.separator)
            w = std::max(w, fm.horizontalAdvance(e.text) + 40 + 28);
    }
    double h = 2 * kPad;
    if (m_keys.size() == 9)
        h += kHeaderH + kGridH + (m_entries.isEmpty() ? 0.0 : kSepH);
    for (const Entry &e : m_entries)
        h += e.separator ? kSepH : kItemH;
    return QSize(w, int(std::ceil(h)));
}

QRectF GlassMenu::panelRect() const
{
    return QRectF(kMargin, kMargin, width() - 2 * kMargin, height() - 2 * kMargin);
}

void GlassMenu::layoutEntries()
{
    const QRectF panel = panelRect();
    double y = panel.top() + kPad;
    m_headerRect = QRectF();
    m_gridArea = QRectF();
    if (m_keys.size() == 9) {
        m_headerRect = QRectF(panel.left() + kPad, y, panel.width() - 2 * kPad, kHeaderH);
        y += kHeaderH;
        m_gridArea = QRectF(panel.center().x() - kScreenW / 2.0, y + 4.0, kScreenW, kScreenH);
        y += kGridH;
        if (!m_entries.isEmpty())
            y += kSepH;
    }
    for (Entry &e : m_entries) {
        const double h = e.separator ? kSepH : kItemH;
        e.rect = QRectF(panel.left() + kPad, y, panel.width() - 2 * kPad, h);
        y += h;
    }
}

QRectF GlassMenu::itemRect(int item) const
{
    int n = 0;
    for (const Entry &e : m_entries) {
        if (e.separator)
            continue;
        if (n++ == item)
            return e.rect;
    }
    return QRectF();
}

// 九宫格第 cell 格的点击范围（小屏幕均分 3×3）
QRectF GlassMenu::cellRect(int cell) const
{
    if (m_gridArea.isEmpty() || cell < 0 || cell > 8)
        return QRectF();
    const double cw = m_gridArea.width() / 3.0, ch = m_gridArea.height() / 3.0;
    return QRectF(m_gridArea.left() + (cell % 3) * cw, m_gridArea.top() + (cell / 3) * ch, cw, ch);
}

int GlassMenu::entryAt(const QPointF &pos) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_entries[i].separator && m_entries[i].rect.contains(pos))
            return i;
    }
    return -1;
}

int GlassMenu::cellAt(const QPointF &pos) const
{
    for (int c = 0; c < 9 && !m_gridArea.isEmpty(); ++c) {
        if (cellRect(c).contains(pos))
            return c;
    }
    return -1;
}

void GlassMenu::renderGlass()
{
    const qreal dpr = devicePixelRatioF();
    const QRectF panel = panelRect();
    LiquidLens::Source src;
    if (m_backdrop.isValid()) {
        const LiveCapture::Frame &f = m_backdrop.frame();
        const QRect wr = GlassBackdrop::windowRectPhys(this);
        src.image = f.frost;
        src.pxPerLogical = f.scale * dpr;
        src.origin = QPointF((f.regionPhys.x() - wr.x()) / dpr - panel.left(), (f.regionPhys.y() - wr.y()) / dpr - panel.top());
    }
    const bool dark = m_theme.dark;
    LiquidLens::Style st;
    st.radius = kRadius;
    st.bevel = 14.0;
    st.refraction = 10.0;
    st.magnify = 1.0;
    st.dispersion = 0.12;
    // 着色要足够浓：菜单可能叠在任何桌面上，字必须清楚
    st.tint = src.isNull() ? (dark ? QColor(34, 36, 42, 250) : QColor(246, 247, 250, 250))
                           : (dark ? QColor(26, 28, 34, 168) : QColor(255, 255, 255, 170));
    st.tintRimFade = 0.3;
    st.milk = dark ? 0.0 : 0.04;
    st.specular = m_theme.specular;
    st.backLight = 0.62;
    st.fresnel = 0.08;
    st.edgeShade = dark ? 0.14 : 0.07;
    m_glass = LiquidLens::render(src, panel.size(), st, dpr);
    m_shadow = LiquidLens::shadow(panel.size(), kRadius, 14.0, QColor(0, 0, 0, dark ? 120 : 70), dpr, &m_shadowPad);
}

void GlassMenu::popup(const QPoint &globalPos)
{
    if (isVisible())
        hide();
    m_closing = false;
    m_after = nullptr;
    QScreen *scr = QGuiApplication::screenAt(globalPos);
    if (!scr)
        scr = QGuiApplication::primaryScreen();
    const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);
    const QSize ps = panelSize();
    // 默认在光标右下方展开；放不下就翻到左边 / 上边（锚点始终是光标那一角）
    QPoint tl(globalPos.x() + 2, globalPos.y() + 2);
    if (tl.x() + ps.width() > avail.right() + 1)
        tl.setX(globalPos.x() - 2 - ps.width());
    if (tl.y() + ps.height() > avail.bottom() + 1)
        tl.setY(globalPos.y() - 2 - ps.height());
    tl.setX(std::clamp(tl.x(), avail.left(), std::max(avail.left(), avail.right() + 1 - ps.width())));
    tl.setY(std::clamp(tl.y(), avail.top(), std::max(avail.top(), avail.bottom() + 1 - ps.height())));
    setGeometry(QRect(tl - QPoint(kMargin, kMargin), ps + QSize(2 * kMargin, 2 * kMargin)));
    layoutEntries();
    const QRectF panel = panelRect();
    const QPointF local = QPointF(globalPos - geometry().topLeft());
    m_anchor = QPointF(std::clamp(local.x(), panel.left(), panel.right()), std::clamp(local.y(), panel.top(), panel.bottom()));

    // 身后：抓一次桌面磨砂（时钟窗口常驻对捕获不可见，抓到的就是桌面）；按身后明暗选浅 / 深色玻璃
    winId();
    const qreal dpr = devicePixelRatioF();
    const QRect wr = GlassBackdrop::windowRectPhys(this);
    const int pad = qRound(24 * dpr);
    m_backdrop.clear();
    m_backdrop.capture(wr.adjusted(-pad, -pad, pad, pad), {}, 18.0 * dpr);
    double mean = 160.0, sd = 0.0;
    if (m_backdrop.isValid()) {
        const QRect panelPhys(wr.x() + qRound(panel.left() * dpr), wr.y() + qRound(panel.top() * dpr),
                              qRound(panel.width() * dpr), qRound(panel.height() * dpr));
        m_backdrop.lumaStats(panelPhys, mean, sd);
    }
    m_theme = GlassTheme::make(mean < 118.0);
    renderGlass();

#ifdef Q_OS_WIN
    // 时钟对截图 / 录屏不可见时，它的菜单也一样
    if (QWidget *o = parentWidget()) {
        DWORD affinity = WDA_NONE;
        if (o->internalWinId() && GetWindowDisplayAffinity(reinterpret_cast<HWND>(o->internalWinId()), &affinity))
            GlassBackdrop::setExcludedFromCapture(this, affinity == WDA_EXCLUDEFROMCAPTURE);
    }
#endif

    m_hot = m_hotCell = m_pressed = -1;
    m_hotAlpha.snap(0.0);
    m_cellPulse.snap(0.0);
    m_scale.setParams(430.0, 0.40);
    m_scale.x = 0.84;
    m_scale.v = 0.0;
    m_scale.target = 1.0;
    m_wobble.snap(0.0);
    m_wobble.v = 0.7;
    m_opacity.start(0.0, 1.0, 0.12);
    show();
    raise();
    activateWindow();
    setFocus(Qt::PopupFocusReason);
    m_driver->kick();
}

void GlassMenu::setHot(int entry, bool animate)
{
    if (entry >= 0 && (m_entries[entry].separator || !m_entries[entry].enabled))
        entry = -1;
    if (entry == m_hot) {
        if (entry >= 0 && m_hotAlpha.to < 1.0)
            m_hotAlpha.start(m_hotAlpha.value, 1.0, 0.10);
        return;
    }
    if (entry < 0) {
        m_hotAlpha.start(m_hotAlpha.value, 0.0, 0.14);
    } else {
        const double cy = m_entries[entry].rect.center().y();
        if (!animate || m_hotAlpha.value < 0.05) {
            m_hotY.snap(cy); // 从无到有：直接在这一项亮起，不从远处滑过来
        } else {
            m_hotY.target = cy;
        }
        m_hotAlpha.start(m_hotAlpha.value, 1.0, 0.10);
    }
    m_hot = entry;
    m_driver->kick();
    update();
}

void GlassMenu::setHotCell(int cell)
{
    if (cell == m_hotCell)
        return;
    m_hotCell = cell;
    if (cell >= 0) {
        m_cellPulse.x = 0.0;
        m_cellPulse.v = 7.0; // 鼓一下
        m_cellPulse.target = 0.0;
        setHot(-1);
    }
    m_driver->kick();
    update();
}

void GlassMenu::moveHot(int step)
{
    QVector<int> enabled;
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_entries[i].separator && m_entries[i].enabled)
            enabled.append(i);
    }
    if (enabled.isEmpty())
        return;
    int at = enabled.indexOf(m_hot);
    if (at < 0)
        at = step > 0 ? -1 : int(enabled.size());
    at = (at + step + int(enabled.size())) % int(enabled.size());
    setHotCell(-1);
    setHot(enabled[at]);
}

void GlassMenu::dismiss(std::function<void()> then)
{
    if (m_closing)
        return;
    m_closing = true;
    m_after = std::move(then);
    m_scale.setParams(520.0, 0.70);
    m_scale.target = 0.94;
    m_opacity.start(m_opacity.value, 0.0, 0.12);
    m_driver->kick();
}

bool GlassMenu::tick(double dt)
{
    bool moving = m_scale.step(dt);
    moving |= m_wobble.step(dt);
    moving |= m_opacity.step(dt);
    moving |= m_hotY.step(dt);
    // 胶囊滑得快时纵向略微拉长（液体被拖着走）
    m_hotH.target = kItemH - 4.0 + std::min(10.0, std::abs(m_hotY.v) / 140.0);
    moving |= m_hotH.step(dt);
    moving |= m_hotAlpha.step(dt);
    moving |= m_cellPulse.step(dt);
    update();
    if (m_closing && !m_opacity.active) {
        hide();
        return false;
    }
    return moving;
}

void GlassMenu::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_driver->stop();
    const bool wasClosing = m_closing;
    m_closing = false;
    std::function<void()> after = std::move(m_after);
    m_after = nullptr;
    emit closed();
    // 菜单已经收起：再执行所选的操作（可能打开模态的设置窗口）
    if (wasClosing && after)
        QTimer::singleShot(0, this, after);
}

void GlassMenu::mouseMoveEvent(QMouseEvent *event)
{
    if (m_closing)
        return;
    const QPointF pos = event->position();
    const int cell = cellAt(pos);
    setHotCell(cell);
    if (cell < 0)
        setHot(entryAt(pos));
}

void GlassMenu::leaveEvent(QEvent *event)
{
    setHotCell(-1);
    setHot(-1);
    QWidget::leaveEvent(event);
}

void GlassMenu::mousePressEvent(QMouseEvent *event)
{
    if (m_closing)
        return;
    const QPointF pos = event->position();
    // 面板外（含窗口四周的透明边）= 点了菜单外面：收起，什么都不做
    if (!rounded(panelRect(), kRadius).contains(pos)) {
        dismiss(nullptr);
        return;
    }
    m_pressed = cellAt(pos) >= 0 ? 100 + cellAt(pos) : entryAt(pos);
}

void GlassMenu::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_closing || event->button() != Qt::LeftButton)
        return;
    const QPointF pos = event->position();
    const int cell = cellAt(pos);
    if (cell >= 0 && m_onPick && cell < m_keys.size()) {
        const QString key = m_keys[cell];
        auto pick = m_onPick;
        m_current = key; // 收起动画里就点亮新位置
        update();
        dismiss([pick, key] { pick(key); });
        return;
    }
    const int e = entryAt(pos);
    if (e >= 0 && m_entries[e].enabled) {
        dismiss(m_entries[e].action);
        return;
    }
    m_pressed = -1;
}

void GlassMenu::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Escape:
        dismiss(nullptr);
        return;
    case Qt::Key_Down:
    case Qt::Key_Tab:
        moveHot(1);
        return;
    case Qt::Key_Up:
    case Qt::Key_Backtab:
        moveHot(-1);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        if (m_hot >= 0 && m_entries[m_hot].enabled)
            dismiss(m_entries[m_hot].action);
        return;
    default:
        QWidget::keyPressEvent(event);
    }
}

void GlassMenu::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = m_theme;
    const QRectF panel = panelRect();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setOpacity(std::clamp(m_opacity.value, 0.0, 1.0));
    // 果冻弹开：以光标那一角为锚整体缩放，横竖交替挤压
    const double s = m_scale.x, w = m_wobble.x;
    p.translate(m_anchor);
    p.scale(s * (1.0 + w * 0.5), s * (1.0 - w * 0.5));
    p.translate(-m_anchor);

    if (!m_shadow.isNull())
        p.drawImage(panel.topLeft() - QPointF(m_shadowPad, m_shadowPad - 5.0), m_shadow);
    if (!m_glass.isNull())
        p.drawImage(panel.topLeft(), m_glass);
    if (t.dark) {
        p.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(rounded(panel.adjusted(0.5, 0.5, -0.5, -0.5), kRadius - 0.5));
    }

    // —— 快速对齐：一块小屏幕，九个位置 ——
    if (m_keys.size() == 9) {
        p.setFont(uiFont(12, QFont::DemiBold));
        p.setPen(t.textSecondary);
        const QRectF hr = m_headerRect.adjusted(8.0, 0.0, -8.0, 0.0);
        p.drawText(hr, Qt::AlignVCenter | Qt::AlignLeft, m_gridTitle);
        // 右侧：悬停的格子（没有悬停时是时钟此刻所在的格子）的名字
        const int shownCell = m_hotCell >= 0 ? m_hotCell : int(m_keys.indexOf(m_current));
        if (shownCell >= 0 && shownCell < m_labels.size()) {
            p.setPen(t.accentText);
            p.drawText(hr, Qt::AlignVCenter | Qt::AlignRight, m_labels[shownCell]);
        }
        // 屏幕：圆角边框 + 底座
        const QRectF scr = m_gridArea;
        p.setPen(Qt::NoPen);
        p.setBrush(t.dark ? QColor(255, 255, 255, 18) : QColor(255, 255, 255, 120));
        p.drawPath(rounded(scr, 9.0));
        p.setPen(QPen(t.dark ? QColor(255, 255, 255, 60) : QColor(0, 0, 0, 46), 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawPath(rounded(scr.adjusted(0.7, 0.7, -0.7, -0.7), 8.5));
        QPainterPath stand;
        const double cx = scr.center().x();
        stand.moveTo(cx - 7.0, scr.bottom() + 1.0);
        stand.lineTo(cx + 7.0, scr.bottom() + 1.0);
        stand.lineTo(cx + 10.0, scr.bottom() + 8.0);
        stand.lineTo(cx - 10.0, scr.bottom() + 8.0);
        stand.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(t.dark ? QColor(255, 255, 255, 40) : QColor(0, 0, 0, 32));
        p.drawPath(stand);
        p.drawPath(rounded(QRectF(cx - 20.0, scr.bottom() + 8.0, 40.0, 3.0), 1.5));
        // 九个位置：小胶囊（像屏幕上的一块小时钟）；当前所在 = 强调色，悬停 = 半透明强调色 + 鼓一下
        const double inset = 9.0, pw = 30.0, ph = 13.0;
        const QRectF inner = scr.adjusted(inset, inset, -inset, -inset);
        for (int c = 0; c < 9; ++c) {
            const double x = inner.left() + (c % 3) * (inner.width() - pw) / 2.0;
            const double y = inner.top() + (c / 3) * (inner.height() - ph) / 2.0;
            QRectF pill(x, y, pw, ph);
            const bool current = m_keys[c] == m_current;
            const bool hot = c == m_hotCell;
            if (hot) {
                const double k = 1.0 + std::clamp(m_cellPulse.x, -0.2, 0.35) * 0.35;
                const QPointF o = pill.center();
                pill = QRectF(o.x() - pw * k / 2.0, o.y() - ph * k / 2.0, pw * k, ph * k);
            }
            QColor fill;
            if (current)
                fill = t.accent;
            else if (hot)
                fill = alpha(t.accent, t.dark ? 0.55 : 0.45);
            else
                fill = t.dark ? QColor(255, 255, 255, 46) : QColor(60, 60, 67, 46);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawPath(rounded(pill, 4.5));
            if (current || hot) {
                // 胶囊里两道细线：一眼看出是“时钟”的位置
                p.setPen(QPen(QColor(255, 255, 255, current ? 230 : 200), 1.3, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(pill.left() + 6.0, pill.center().y() - 1.6), QPointF(pill.right() - 6.0, pill.center().y() - 1.6));
                p.drawLine(QPointF(pill.left() + 6.0, pill.center().y() + 2.0), QPointF(pill.center().x() + 2.0, pill.center().y() + 2.0));
            }
        }
        if (!m_entries.isEmpty()) {
            const double y = std::floor(m_gridArea.bottom() + kGridH - kScreenH - 4.0 + kSepH / 2.0) + 0.5;
            p.setPen(QPen(t.separator, 1.0));
            p.drawLine(QPointF(panel.left() + 14.0, y), QPointF(panel.right() - 14.0, y));
        }
    }

    // —— 高亮胶囊（弹簧跟随）——
    if (m_hotAlpha.value > 0.01 && m_hot >= 0) {
        const Entry &he = m_entries[m_hot];
        const double h = m_hotH.x;
        const QRectF pill(he.rect.left(), m_hotY.x - h / 2.0, he.rect.width(), h);
        // 颜色随位置渐变：胶囊盖住“退出”多少就有多红（从“设置”滑向“退出”时不会一下子变红）
        double danger = 0.0;
        for (const Entry &e : m_entries) {
            if (!e.separator && e.danger) {
                const double overlap = std::max(0.0, std::min(pill.bottom(), e.rect.bottom()) - std::max(pill.top(), e.rect.top()));
                danger = std::max(danger, std::clamp(overlap / std::max(1.0, e.rect.height() - 4.0), 0.0, 1.0));
            }
        }
        const QColor a = t.accent, r = t.red;
        const QColor fill = QColor::fromRgbF(float(a.redF() + (r.redF() - a.redF()) * danger),
                                             float(a.greenF() + (r.greenF() - a.greenF()) * danger),
                                             float(a.blueF() + (r.blueF() - a.blueF()) * danger));
        p.setPen(Qt::NoPen);
        p.setBrush(alpha(fill, std::clamp(m_hotAlpha.value, 0.0, 1.0)));
        p.drawPath(rounded(pill, 8.0));
    }

    // —— 条目 ——
    const QFont itemFont = uiFont(13, QFont::Normal);
    for (int i = 0; i < m_entries.size(); ++i) {
        const Entry &e = m_entries[i];
        if (e.separator) {
            const double y = std::floor(e.rect.center().y()) + 0.5;
            p.setPen(QPen(t.separator, 1.0));
            p.drawLine(QPointF(panel.left() + 14.0, y), QPointF(panel.right() - 14.0, y));
            continue;
        }
        // 胶囊盖住这一项多少，文字就多白（胶囊滑过时逐渐变色，不是一下跳）
        double cover = 0.0;
        if (m_hot >= 0 && m_hotAlpha.value > 0.01) {
            const double h = m_hotH.x;
            const double top = m_hotY.x - h / 2.0, bottom = m_hotY.x + h / 2.0;
            const double overlap = std::max(0.0, std::min(bottom, e.rect.bottom()) - std::max(top, e.rect.top()));
            cover = std::clamp(overlap / e.rect.height(), 0.0, 1.0) * std::clamp(m_hotAlpha.value, 0.0, 1.0);
        }
        QColor base = e.danger ? t.red : t.text;
        if (!e.enabled)
            base = t.textDisabled;
        const QColor fg = e.enabled ? QColor::fromRgbF(float(base.redF() + (1.0 - base.redF()) * cover),
                                                       float(base.greenF() + (1.0 - base.greenF()) * cover),
                                                       float(base.blueF() + (1.0 - base.blueF()) * cover), base.alphaF())
                                    : base;
        QColor glyphColor = fg;
        if (e.enabled && !e.danger && cover < 0.5)
            glyphColor = t.accent; // 图标平时是强调色，被胶囊盖住时变白
        if (e.glyph)
            e.glyph(p, QRectF(e.rect.left() + 10.0, e.rect.center().y() - 8.0, 16.0, 16.0), glyphColor);
        p.setFont(itemFont);
        p.setPen(fg);
        p.drawText(QRectF(e.rect.left() + 36.0, e.rect.top(), e.rect.width() - 44.0, e.rect.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, e.text);
    }
}
