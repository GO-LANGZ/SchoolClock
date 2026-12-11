#include "glass_widgets.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QHideEvent>
#include <QIcon>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLayout>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QShowEvent>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>

#include "i18n.h"

namespace {

constexpr int kShadowMargin = 48;         // 玻璃窗四周留给投影 / 果冻形变的透明边（逻辑 px）
constexpr double kFrostSigma = 24.0;      // 窗口磨砂 σ（逻辑 px）：控制中心那种浓雾
constexpr double kChildFrostSigma = 16.0; // 叠在设置窗口上的子玻璃窗
constexpr double kPopupFrostSigma = 14.0; // 下拉弹层
constexpr double kOverlayScale = 0.25;    // 弹层 / 子窗口身后的合成分辨率（物理像素的 1/4）
constexpr double kRegionPad = 40.0;       // 取帧区域比窗口外扩（逻辑 px）：模糊核 + 拖动余量
constexpr double kRegionSlack = 56.0;     // 再多留一圈：拖动时不必每动一下都改取帧区域

inline double clamp01(double v)
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

inline double smoothstep01(double t)
{
    t = clamp01(t);
    return t * t * (3.0 - 2.0 * t);
}

QColor rgba(int r, int g, int b, double a)
{
    QColor c(r, g, b);
    c.setAlphaF(float(clamp01(a)));
    return c;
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

// 两层“着色”叠加后的等效单层：先叠 under 再叠 top ⇔ 一次叠这个颜色
QColor overColor(const QColor &under, const QColor &top)
{
    const double ua = under.alphaF(), ta = top.alphaF();
    const double a = 1.0 - (1.0 - ua) * (1.0 - ta);
    if (a <= 1e-6)
        return QColor(0, 0, 0, 0);
    const auto ch = [&](double u, double t) { return float(clamp01((u * ua * (1.0 - ta) + t * ta) / a)); };
    return QColor::fromRgbF(ch(under.redF(), top.redF()), ch(under.greenF(), top.greenF()),
                            ch(under.blueF(), top.blueF()), float(a));
}

QString css(const QColor &c)
{
    return QStringLiteral("rgba(%1,%2,%3,%4)")
        .arg(c.red())
        .arg(c.green())
        .arg(c.blue())
        .arg(QString::number(c.alphaF(), 'f', 3));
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

inline quint64 qz(double v)
{
    return quint64(qint64(std::llround(v * 512.0)));
}

quint64 styleHash(const LiquidLens::Style &s)
{
    quint64 h = 1469598103934665603ull;
    for (double v : {double(s.radius), double(s.bevel), double(s.refraction), double(s.magnify),
                     double(s.dispersion), double(s.tintRimFade), double(s.milk), double(s.specular),
                     double(s.backLight), double(s.fresnel), double(s.edgeShade), s.light.x(), s.light.y()})
        h = mixHash(h, qz(v));
    h = mixHash(h, s.underTint.rgba());
    h = mixHash(h, s.tint.rgba());
    return h;
}

// 控件身后那一小块画面的指纹（body 为控件本地逻辑坐标）：视频只在屏幕一角播放时，
// 远处控件的指纹不变，透镜直接复用缓存
quint64 sourceHash(const LiquidLens::Source &src, const QRectF &body)
{
    if (src.isNull())
        return 0x5bd1e995ull;
    const double k = src.pxPerLogical;
    QRect r(int(std::floor((body.left() - src.origin.x()) * k)) - 2,
            int(std::floor((body.top() - src.origin.y()) * k)) - 2, int(std::ceil(body.width() * k)) + 5,
            int(std::ceil(body.height() * k)) + 5);
    r = r.intersected(src.image.rect());
    quint64 h = 1469598103934665603ull;
    h = mixHash(h, (quint64(quint32(r.x())) << 32) | quint32(r.y()));
    h = mixHash(h, (quint64(quint32(r.width())) << 32) | quint32(r.height()));
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(src.image.constScanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            h ^= line[x];
            h *= 1099511628211ull;
        }
    }
    return h;
}

// 胶囊控件（按钮 / 下拉）共用的玻璃参数
LiquidLens::Style capsuleStyle(const GlassTheme &t, const QRectF &body, const QWidget *w, bool enabled,
                               double hov, double lift, const QColor &tint)
{
    LiquidLens::Style st;
    st.radius = body.height() / 2.0;
    st.bevel = std::min(9.0, body.height() * 0.32);
    st.refraction = 3.5 + 4.5 * lift;
    st.magnify = 1.0 + 0.06 * lift;
    st.dispersion = 0.12;
    st.underTint = glassUnderTintFor(w);
    st.tint = tint;
    st.tintRimFade = 0.3;
    st.milk = 0.0;
    st.specular = t.specular * (enabled ? (1.0 + 0.18 * hov) : 0.45);
    st.backLight = 0.62;
    st.fresnel = t.dark ? 0.08 : 0.10;
    st.edgeShade = t.dark ? 0.12 : 0.05;
    return st;
}

// 只留在形状外面的柔和投影（静止态玻璃是半透明的，投影透进来会把它压脏）。
// 按固定颜色缓存，强弱只用绘制透明度调：按压动画逐帧变化也不会反复重算模糊
void drawRingShadow(QPainter &p, const QRectF &body, qreal radius, qreal blur, const QColor &color, qreal dy,
                    qreal dpr, double strength)
{
    if (strength <= 0.02)
        return;
    struct Ring
    {
        quint64 key;
        QImage img;
        qreal pad;
    };
    static std::vector<Ring> cache;
    quint64 key = mixHash(qz(body.width()), qz(body.height()));
    for (double v : {double(radius), double(blur), double(dy), double(dpr)})
        key = mixHash(key, qz(v));
    key = mixHash(key, color.rgba());
    const Ring *hit = nullptr;
    for (const Ring &r : cache) {
        if (r.key == key) {
            hit = &r;
            break;
        }
    }
    if (!hit) {
        qreal pad = 0;
        QImage ring = LiquidLens::shadow(body.size(), radius, blur, color, dpr, &pad).copy();
        {
            QPainter rp(&ring);
            rp.setRenderHint(QPainter::Antialiasing);
            rp.setCompositionMode(QPainter::CompositionMode_DestinationOut);
            rp.fillPath(roundedPath(QRectF(pad, pad - dy, body.width(), body.height()), radius), QColor(0, 0, 0, 255));
        }
        if (cache.size() > 48)
            cache.erase(cache.begin());
        cache.push_back({key, ring, pad});
        hit = &cache.back();
    }
    const qreal old = p.opacity();
    p.setOpacity(old * std::min(1.0, strength));
    p.drawImage(body.topLeft() - QPointF(hit->pad, hit->pad - dy), hit->img);
    p.setOpacity(old);
}

void drawCapsuleShadow(QPainter &p, const QRectF &body, const GlassTheme &t, qreal dpr, double strength)
{
    drawRingShadow(p, body, body.height() / 2.0, 2.0, QColor(0, 0, 0, t.dark ? 70 : 30), 1.0, dpr, strength);
}

// 侧栏图标方块的颜色（Apple 系统色，浅 / 深色各一套）
QColor navIconColor(int icon, bool dark)
{
    switch (icon) {
    case GlassNav::IconPower:
        return dark ? QColor(0x30, 0xD1, 0x58) : QColor(0x34, 0xC7, 0x59);
    case GlassNav::IconClock:
        return dark ? QColor(0x0A, 0x84, 0xFF) : QColor(0x00, 0x7A, 0xFF);
    case GlassNav::IconAppearance:
        return dark ? QColor(0x5E, 0x5C, 0xE6) : QColor(0x58, 0x56, 0xD6);
    case GlassNav::IconDrop:
        return dark ? QColor(0x40, 0xC8, 0xF0) : QColor(0x32, 0xAD, 0xE6);
    case GlassNav::IconCalendar:
        return dark ? QColor(0xFF, 0x45, 0x3A) : QColor(0xFF, 0x3B, 0x30);
    case GlassNav::IconHourglass:
        return dark ? QColor(0xFF, 0x9F, 0x0A) : QColor(0xFF, 0x95, 0x00);
    case GlassNav::IconText:
        return dark ? QColor(0xBF, 0x5A, 0xF2) : QColor(0xAF, 0x52, 0xDE);
    case GlassNav::IconGear:
    case GlassNav::IconInfo:
        return dark ? QColor(0x98, 0x98, 0x9D) : QColor(0x8E, 0x8E, 0x93);
    case GlassNav::IconGlass:
        return dark ? QColor(0x63, 0xD5, 0xE0) : QColor(0x00, 0xB5, 0xC8);
    case GlassNav::IconLog:
        return dark ? QColor(0xAC, 0x8E, 0x68) : QColor(0xA2, 0x84, 0x5E);
    case GlassNav::IconReset:
        return dark ? QColor(0xFF, 0x37, 0x5F) : QColor(0xFF, 0x2D, 0x55);
    default:
        return QColor(0x8E, 0x8E, 0x93);
    }
}

void drawNavGlyph(QPainter &p, int icon, const QRectF &r, const QColor &c)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double s = std::min(r.width(), r.height());
    const QPointF o = r.center();
    p.setPen(QPen(c, std::max(1.3, s * 0.12), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    switch (icon) {
    case GlassNav::IconPower: {
        const QRectF a(o.x() - s * 0.36, o.y() - s * 0.30, s * 0.72, s * 0.72);
        p.drawArc(a, 130 * 16, 280 * 16);
        p.drawLine(QPointF(o.x(), o.y() - s * 0.44), QPointF(o.x(), o.y() - s * 0.02));
        break;
    }
    case GlassNav::IconClock: {
        p.drawEllipse(QRectF(o.x() - s * 0.42, o.y() - s * 0.42, s * 0.84, s * 0.84));
        p.drawLine(o, QPointF(o.x(), o.y() - s * 0.24));
        p.drawLine(o, QPointF(o.x() + s * 0.18, o.y() + s * 0.10));
        break;
    }
    case GlassNav::IconAppearance: {
        const QRectF a(o.x() - s * 0.40, o.y() - s * 0.40, s * 0.80, s * 0.80);
        p.drawEllipse(a);
        QPainterPath half;
        half.moveTo(o.x(), a.top());
        half.arcTo(a, 90, 180);
        half.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(half);
        break;
    }
    case GlassNav::IconDrop: {
        QPainterPath d;
        d.moveTo(o.x(), o.y() - s * 0.46);
        d.cubicTo(o.x() + s * 0.08, o.y() - s * 0.30, o.x() + s * 0.34, o.y() - s * 0.06, o.x() + s * 0.34,
                  o.y() + s * 0.12);
        d.arcTo(QRectF(o.x() - s * 0.34, o.y() - s * 0.22, s * 0.68, s * 0.68), 0, -180);
        d.cubicTo(o.x() - s * 0.34, o.y() - s * 0.06, o.x() - s * 0.08, o.y() - s * 0.30, o.x(), o.y() - s * 0.46);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(d);
        break;
    }
    case GlassNav::IconCalendar: {
        const QRectF a(o.x() - s * 0.40, o.y() - s * 0.32, s * 0.80, s * 0.74);
        p.drawRoundedRect(a, s * 0.12, s * 0.12);
        p.drawLine(QPointF(a.left(), a.top() + s * 0.22), QPointF(a.right(), a.top() + s * 0.22));
        p.drawLine(QPointF(o.x() - s * 0.18, a.top() - s * 0.10), QPointF(o.x() - s * 0.18, a.top() + s * 0.06));
        p.drawLine(QPointF(o.x() + s * 0.18, a.top() - s * 0.10), QPointF(o.x() + s * 0.18, a.top() + s * 0.06));
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        const double dr = s * 0.06;
        for (int i = 0; i < 3; ++i)
            p.drawEllipse(QPointF(a.left() + s * (0.20 + 0.20 * i), a.top() + s * 0.46), dr, dr);
        break;
    }
    case GlassNav::IconHourglass: {
        const double w = s * 0.27, h = s * 0.40;
        p.drawLine(QPointF(o.x() - w - s * 0.06, o.y() - h), QPointF(o.x() + w + s * 0.06, o.y() - h));
        p.drawLine(QPointF(o.x() - w - s * 0.06, o.y() + h), QPointF(o.x() + w + s * 0.06, o.y() + h));
        QPainterPath g;
        g.moveTo(o.x() - w, o.y() - h);
        g.lineTo(o.x() + w, o.y() - h);
        g.lineTo(o.x() + s * 0.05, o.y());
        g.lineTo(o.x() + w, o.y() + h);
        g.lineTo(o.x() - w, o.y() + h);
        g.lineTo(o.x() - s * 0.05, o.y());
        g.closeSubpath();
        p.drawPath(g);
        QPainterPath sand;
        sand.moveTo(o.x() - w * 0.62, o.y() + h);
        sand.lineTo(o.x() + w * 0.62, o.y() + h);
        sand.lineTo(o.x(), o.y() + h * 0.40);
        sand.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(sand);
        break;
    }
    case GlassNav::IconText: {
        // “Aa”：大写 A（线条）+ 小写 a（实心圆肚）
        const QPointF a0(o.x() - s * 0.46, o.y() + s * 0.36), a1(o.x() - s * 0.18, o.y() - s * 0.38),
            a2(o.x() + s * 0.10, o.y() + s * 0.36);
        QPainterPath A;
        A.moveTo(a0);
        A.lineTo(a1);
        A.lineTo(a2);
        p.drawPath(A);
        p.drawLine(QPointF(o.x() - s * 0.35, o.y() + s * 0.08), QPointF(o.x() - s * 0.01, o.y() + s * 0.08));
        const QRectF bowl(o.x() + s * 0.12, o.y() - s * 0.02, s * 0.30, s * 0.38);
        p.drawEllipse(bowl);
        p.drawLine(QPointF(bowl.right(), bowl.top() + s * 0.02), QPointF(bowl.right(), o.y() + s * 0.37));
        break;
    }
    case GlassNav::IconGear: {
        p.drawEllipse(o, s * 0.17, s * 0.17);
        p.drawEllipse(o, s * 0.31, s * 0.31);
        for (int i = 0; i < 8; ++i) {
            const double a = qDegreesToRadians(i * 45.0 + 22.5);
            p.drawLine(o + QPointF(std::cos(a) * s * 0.31, std::sin(a) * s * 0.31),
                       o + QPointF(std::cos(a) * s * 0.45, std::sin(a) * s * 0.45));
        }
        break;
    }
    case GlassNav::IconGlass: {
        // 一块玻璃：圆角方片 + 左上一道高光 + 右下一点反光
        const QRectF a(o.x() - s * 0.40, o.y() - s * 0.40, s * 0.80, s * 0.80);
        p.drawRoundedRect(a, s * 0.20, s * 0.20);
        p.drawLine(QPointF(a.left() + s * 0.18, a.top() + s * 0.42), QPointF(a.left() + s * 0.42, a.top() + s * 0.18));
        p.drawLine(QPointF(a.right() - s * 0.20, a.bottom() - s * 0.32), QPointF(a.right() - s * 0.32, a.bottom() - s * 0.20));
        break;
    }
    case GlassNav::IconLog: {
        // 一页文档：右上折角 + 三行字
        QPainterPath doc;
        doc.moveTo(o.x() - s * 0.32, o.y() - s * 0.44);
        doc.lineTo(o.x() + s * 0.12, o.y() - s * 0.44);
        doc.lineTo(o.x() + s * 0.32, o.y() - s * 0.24);
        doc.lineTo(o.x() + s * 0.32, o.y() + s * 0.44);
        doc.lineTo(o.x() - s * 0.32, o.y() + s * 0.44);
        doc.closeSubpath();
        p.drawPath(doc);
        for (int i = 0; i < 3; ++i) {
            const double y = o.y() - s * 0.08 + i * s * 0.18;
            p.drawLine(QPointF(o.x() - s * 0.16, y), QPointF(o.x() + (i == 2 ? s * 0.04 : s * 0.16), y));
        }
        break;
    }
    case GlassNav::IconReset: {
        // 逆时针回转箭头
        const QRectF a(o.x() - s * 0.36, o.y() - s * 0.36, s * 0.72, s * 0.72);
        p.drawArc(a, 120 * 16, 270 * 16);
        QPainterPath tip;
        const QPointF end(o.x() + std::cos(qDegreesToRadians(120.0)) * s * 0.36,
                          o.y() - std::sin(qDegreesToRadians(120.0)) * s * 0.36);
        tip.moveTo(end + QPointF(-s * 0.22, -s * 0.06));
        tip.lineTo(end + QPointF(s * 0.06, s * 0.02));
        tip.lineTo(end + QPointF(-s * 0.10, s * 0.24));
        tip.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(tip);
        break;
    }
    case GlassNav::IconInfo: {
        p.drawEllipse(QRectF(o.x() - s * 0.42, o.y() - s * 0.42, s * 0.84, s * 0.84));
        p.drawLine(QPointF(o.x(), o.y() - s * 0.04), QPointF(o.x(), o.y() + s * 0.22));
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QPointF(o.x(), o.y() - s * 0.20), s * 0.065, s * 0.065);
        break;
    }
    default:
        break;
    }
    p.restore();
}

bool liveCaptureAvailable()
{
#ifdef GLASS_TEST_HOOKS
    if (GlassBackdrop::hasTestBackdrop())
        return false; // 预览工程：用假屏幕，不碰真实桌面
#endif
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

// 实时模式下，本程序弹出的菜单 / 提示框也设为对捕获不可见——它们浮在玻璃之上，
// 不该被抓进玻璃“身后”（否则玻璃里会出现一团自己菜单的倒影）
class PopupWatcher : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const QEvent::Type type = event->type();
        if ((type == QEvent::Show || type == QEvent::Hide) && watched->isWidgetType()) {
            auto *w = static_cast<QWidget *>(watched);
            if (w->isWindow() && (w->windowType() == Qt::Popup || w->windowType() == Qt::ToolTip))
                GlassBackdrop::setExcludedFromCapture(w, type == QEvent::Show);
        }
        return false;
    }
};

// 下拉弹层的条目：悬停 = 系统蓝圆角底 + 白字；当前项左侧打勾（macOS 弹出菜单）
class GlassPopupDelegate : public QStyledItemDelegate
{
public:
    explicit GlassPopupDelegate(QComboBox *combo)
        : QStyledItemDelegate(combo)
        , m_combo(combo)
    {
    }

    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const GlassTheme &t = glassThemeOf(m_combo);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(opt.rect).adjusted(1.0, 1.0, -1.0, -1.0);
        const bool hot = opt.state & (QStyle::State_Selected | QStyle::State_MouseOver);
        if (hot)
            p->fillPath(roundedPath(r, 7.0), t.accent);
        const QColor fg = hot ? QColor(Qt::white) : t.text;
        if (index.row() == m_combo->currentIndex()) {
            p->setPen(QPen(fg, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p->setBrush(Qt::NoBrush);
            const QPointF o(r.left() + 13.0, r.center().y());
            QPainterPath ck;
            ck.moveTo(o + QPointF(-4.2, 0.3));
            ck.lineTo(o + QPointF(-1.2, 3.3));
            ck.lineTo(o + QPointF(4.4, -3.6));
            p->drawPath(ck);
        }
        QFont f = itemFont(index);
        p->setFont(f);
        p->setPen(fg);
        QRectF tr = r.adjusted(27.0, 0.0, -8.0, 0.0);
        // 条目带图标（如语言前的旗帜）：画在勾号列之后、文字之前
        const QIcon icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        if (!icon.isNull()) {
            const QSize is = m_combo->iconSize();
            icon.paint(p, QRect(qRound(tr.left()), qRound(r.center().y() - is.height() / 2.0), is.width(), is.height()));
            tr.setLeft(tr.left() + is.width() + 8.0);
        }
        p->drawText(tr, Qt::AlignVCenter | Qt::AlignLeft,
                    QFontMetrics(f).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight,
                                               int(tr.width())));
        p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        const QFont f = itemFont(index);
        const bool hasIcon = !qvariant_cast<QIcon>(index.data(Qt::DecorationRole)).isNull();
        const int iconW = hasIcon ? m_combo->iconSize().width() + 8 : 0;
        return QSize(QFontMetrics(f).horizontalAdvance(index.data(Qt::DisplayRole).toString()) + 44 + iconW, 30);
    }

private:
    // 条目字体：默认用下拉框字体；条目带 Qt::FontRole（字体选择下拉）时用它的字族预览
    QFont itemFont(const QModelIndex &index) const
    {
        QFont f = m_combo->font();
        const QVariant fv = index.data(Qt::FontRole);
        if (fv.isValid() && fv.canConvert<QFont>())
            f.setFamilies(fv.value<QFont>().families());
        f.setPixelSize(13);
        return f;
    }

    QComboBox *m_combo;
};

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 主题（配色取 Apple 系统色：标签黑/白 + 62% 次级，系统蓝/绿/红）
// ═════════════════════════════════════════════════════════════════════════════
GlassTheme GlassTheme::make(bool dark)
{
    GlassTheme t;
    t.dark = dark;
    if (!dark) {
        t.tintColor = QColor(255, 255, 255);
        t.text = QColor(0x1D, 0x1D, 0x1F);
        t.textSecondary = rgba(60, 60, 67, 0.62);
        t.textTertiary = rgba(60, 60, 67, 0.32);
        t.textDisabled = rgba(60, 60, 67, 0.30);
        t.accent = QColor(0x00, 0x7A, 0xFF);
        t.accentText = QColor(0x00, 0x66, 0xD6);
        t.green = QColor(0x34, 0xC7, 0x59);
        t.red = QColor(0xFF, 0x3B, 0x30);
        t.separator = rgba(60, 60, 67, 0.14);
        t.groupFill = rgba(255, 255, 255, 0.46);
        t.groupStroke = rgba(0, 0, 0, 0.045);
        t.controlTint = rgba(255, 255, 255, 0.66);
        t.hoverFill = rgba(0, 0, 0, 0.05);
        t.fieldFill = rgba(255, 255, 255, 0.74);
        t.fieldFillDisabled = rgba(255, 255, 255, 0.30);
        t.fieldBorder = rgba(0, 0, 0, 0.10);
        t.fieldFocus = QColor(0x00, 0x7A, 0xFF);
        t.switchOff = rgba(120, 120, 128, 0.22);
        t.shadow = rgba(0, 0, 0, 0.26);
        t.popupTint = rgba(255, 255, 255, 0.56);
        t.scroll = rgba(0, 0, 0, 0.24);
        t.scrollHover = rgba(0, 0, 0, 0.40);
        t.specular = 0.90;
    } else {
        t.tintColor = QColor(18, 20, 26);
        t.text = QColor(0xFF, 0xFF, 0xFF);
        t.textSecondary = rgba(235, 235, 245, 0.62);
        t.textTertiary = rgba(235, 235, 245, 0.30);
        t.textDisabled = rgba(235, 235, 245, 0.30);
        t.accent = QColor(0x0A, 0x84, 0xFF);
        t.accentText = QColor(0x40, 0x9C, 0xFF);
        t.green = QColor(0x30, 0xD1, 0x58);
        t.red = QColor(0xFF, 0x45, 0x3A);
        t.separator = rgba(255, 255, 255, 0.10);
        t.groupFill = rgba(255, 255, 255, 0.075);
        t.groupStroke = rgba(255, 255, 255, 0.06);
        t.controlTint = rgba(255, 255, 255, 0.14);
        t.hoverFill = rgba(255, 255, 255, 0.07);
        t.fieldFill = rgba(0, 0, 0, 0.24);
        t.fieldFillDisabled = rgba(0, 0, 0, 0.10);
        t.fieldBorder = rgba(255, 255, 255, 0.12);
        t.fieldFocus = QColor(0x0A, 0x84, 0xFF);
        t.switchOff = rgba(120, 120, 128, 0.36);
        t.shadow = rgba(0, 0, 0, 0.45);
        t.popupTint = rgba(30, 32, 38, 0.56);
        t.scroll = rgba(255, 255, 255, 0.24);
        t.scrollHover = rgba(255, 255, 255, 0.40);
        t.specular = 0.70;
    }
    return t;
}

QString glassStyleSheet(const GlassTheme &t)
{
    const QString text = css(t.text), text2 = css(t.textSecondary), dis = css(t.textDisabled);
    const QString accent = css(t.accent), accentText = css(t.accentText);
    const QString accentSoft = css(withAlpha(t.accent, t.dark ? 0.24 : 0.13));
    const QString field = css(t.fieldFill), fieldDis = css(t.fieldFillDisabled);
    const QString fb = css(t.fieldBorder), focus = css(t.fieldFocus);

    QString s;
    s += QStringLiteral("QLabel { background: transparent; color: %1; }").arg(text);
    s += QStringLiteral("QLabel:disabled { color: %1; }").arg(dis);
    s += QStringLiteral("QLabel#dialogTitle { font-size: 15px; font-weight: 600; }");
    s += QStringLiteral("QLabel#pageTitle { font-size: 22px; font-weight: 700; }");
    s += QStringLiteral("QLabel#pageHint { color: %1; font-size: 12px; }").arg(text2);
    s += QStringLiteral("QLabel#sectionHeader { color: %1; font-size: 12px; font-weight: 600; }").arg(text2);
    s += QStringLiteral("QLabel#settingName { font-size: 13px; }");
    s += QStringLiteral("QLabel#settingDesc { color: %1; font-size: 11px; }").arg(text2);
    s += QStringLiteral("QLabel#settingDesc:disabled { color: %1; }").arg(dis);
    s += QStringLiteral("QLabel#emptyHint { color: %1; font-size: 13px; }").arg(text2);
    s += QStringLiteral("QLabel#courseName { font-size: 13px; font-weight: 600; }");
    s += QStringLiteral("QLabel#courseNameNow { font-size: 13px; font-weight: 700; color: %1; }").arg(accentText);
    s += QStringLiteral("QLabel#courseTime { color: %1; font-size: 11px; }").arg(text2);
    s += QStringLiteral("QLabel#badge { color: %1; background: %2; border-radius: 9px;"
                        " padding: 1px 8px; font-size: 11px; font-weight: 600; }")
             .arg(accentText, accentSoft);
    s += QStringLiteral("QLineEdit { background: %1; color: %2; border: 1px solid %3;"
                        " border-radius: 8px; padding: 4px 9px; margin: 2px; font-size: 13px;"
                        " selection-background-color: %4; selection-color: #FFFFFF; }")
             .arg(field, text, fb, accent);
    s += QStringLiteral("QLineEdit:focus { border-color: %1; }").arg(focus);
    s += QStringLiteral("QLineEdit:disabled { color: %1; background: %2; }").arg(dis, fieldDis);
    // 课程表编辑器的紧凑单元格；校验不通过的格子描红
    s += QStringLiteral("QLineEdit#tableCell { padding: 3px 5px; margin: 1px; border-radius: 7px; }");
    s += QStringLiteral("QLineEdit[invalid=\"true\"] { border: 1px solid %1; background: %2; }")
             .arg(css(t.red), css(withAlpha(t.red, t.dark ? 0.16 : 0.08)));
    s += QStringLiteral("QScrollArea { background: transparent; border: none; }"
                        "QScrollArea > QWidget#qt_scrollarea_viewport { background: transparent; }"
                        "QWidget#scrollContent { background: transparent; }");
    s += QStringLiteral("QScrollBar:vertical { background: transparent; width: 8px; margin: 2px 0px 2px 0px; }"
                        "QScrollBar::handle:vertical { background: %1; border-radius: 3px; min-height: 28px;"
                        " margin: 0px 1px; }"
                        "QScrollBar::handle:vertical:hover { background: %2; }"
                        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px;"
                        " border: none; background: none; }"
                        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }")
             .arg(css(t.scroll), css(t.scrollHover));
    // 下拉弹层：背景由 GlassCombo 画成真玻璃、条目由委托绘制，这里只留边距
    s += QStringLiteral("QAbstractItemView#glassPopup { background: transparent; color: %1; border: none;"
                        " padding: 5px; outline: none; font-size: 13px; }")
             .arg(text);
    // 日期选择不再用 QCalendarWidget（旧弹层偶发整片黑底），改为自绘玻璃日历（glass_calendar.cpp）
    const QString solidPopup = t.dark ? QStringLiteral("rgba(32,34,40,0.98)") : QStringLiteral("rgba(250,250,252,0.98)");
    s += QStringLiteral("QToolTip { background: %1; color: %2; border: 1px solid %3; border-radius: 6px;"
                        " padding: 4px 8px; }")
             .arg(solidPopup, text, fb);
    return s;
}

GlassDialog *glassDialogOf(const QWidget *w)
{
    for (const QWidget *p = w; p; p = p->parentWidget()) {
        if (const auto *d = qobject_cast<const GlassDialog *>(p))
            return const_cast<GlassDialog *>(d);
    }
    return nullptr;
}

const GlassTheme &glassThemeOf(const QWidget *w)
{
    static const GlassTheme fallback = GlassTheme::make(false);
    if (const GlassDialog *d = glassDialogOf(w))
        return d->theme();
    return fallback;
}

LiquidLens::Source glassBackdropFor(const QWidget *w, quint64 *version)
{
    if (version)
        *version = 0;
    GlassDialog *d = glassDialogOf(w);
    if (!d || w->window() != d)
        return {};
    if (version)
        *version = d->glassVersion();
    return d->backdropFor(w);
}

QColor glassUnderTintFor(const QWidget *w)
{
    GlassDialog *d = glassDialogOf(w);
    if (!d)
        return QColor(0, 0, 0, 0);
    QColor c = d->panelTint();
    for (const QWidget *p = w->parentWidget(); p && p != d; p = p->parentWidget()) {
        if (dynamic_cast<const GlassGroup *>(p)) {
            c = overColor(c, d->theme().groupFill);
            break;
        }
    }
    return c;
}

const QImage &LensCache::render(const QWidget *w, const QRectF &body, const LiquidLens::Style &style)
{
    const qreal dpr = w->devicePixelRatioF();
    if (style.magnify <= 1.0005) {
        // 静止态：半透明叠在已画好的磨砂面板上，不采样身后——身后实时变化也不用重算
        quint64 key = mixHash(styleHash(style), 0x51A71Cull);
        key = mixHash(key, qz(body.width()));
        key = mixHash(key, qz(body.height()));
        key = mixHash(key, qz(dpr));
        if (key != m_key || m_img.isNull()) {
            m_img = LiquidLens::renderStatic(body.size(), style, dpr);
            m_key = key;
        }
        return m_img;
    }
    // 按下 / 抬起：真透镜（折射 + 放大身后）
    LiquidLens::Source src = glassBackdropFor(w);
    src.origin -= body.topLeft();
    quint64 key = styleHash(style);
    key = mixHash(key, sourceHash(src, QRectF(QPointF(0, 0), body.size())));
    key = mixHash(key, qz(src.origin.x()));
    key = mixHash(key, qz(src.origin.y()));
    key = mixHash(key, qz(src.pxPerLogical));
    key = mixHash(key, qz(body.width()));
    key = mixHash(key, qz(body.height()));
    key = mixHash(key, qz(dpr));
    if (key != m_key || m_img.isNull()) {
        m_img = LiquidLens::render(src, body.size(), style, dpr);
        m_key = key;
    }
    return m_img;
}

// ═════════════════════════════════════════════════════════════════════════════
// 矢量图标
// ═════════════════════════════════════════════════════════════════════════════
GlassGlyph GlassGlyphs::refresh()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF tl(r.center().x() - s / 2.0, r.center().y() - s / 2.0);
        const auto at = [&](double x, double y) { return tl + QPointF(x / 32.0 * s, y / 32.0 * s); };
        p.setPen(QPen(c, std::max(1.3, s * 0.10), Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(at(4, 4), at(28, 28)), 30 * 16, 290 * 16);
        QPainterPath tip;
        tip.moveTo(at(27, 5));
        tip.lineTo(at(27, 14));
        tip.lineTo(at(18.5, 8.5));
        tip.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(tip);
        p.restore();
    };
}

GlassGlyph GlassGlyphs::shield()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double h = std::min(r.height(), r.width() * 36.0 / 32.0);
        const double w = h * 32.0 / 36.0;
        const QRectF b(r.center().x() - w / 2.0, r.center().y() - h / 2.0, w, h);
        QPainterPath shield;
        shield.moveTo(b.left() + w * 0.5, b.top() + h * 0.04);
        shield.lineTo(b.right() - w * 0.08, b.top() + h * 0.18);
        shield.lineTo(b.right() - w * 0.08, b.top() + h * 0.54);
        shield.cubicTo(b.right() - w * 0.08, b.top() + h * 0.78, b.left() + w * 0.67, b.bottom() - h * 0.06,
                       b.left() + w * 0.5, b.bottom() - h * 0.06);
        shield.cubicTo(b.left() + w * 0.33, b.bottom() - h * 0.06, b.left() + w * 0.08, b.top() + h * 0.78,
                       b.left() + w * 0.08, b.top() + h * 0.54);
        shield.lineTo(b.left() + w * 0.08, b.top() + h * 0.18);
        shield.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(shield);
        QPainterPath check;
        check.moveTo(b.left() + w * 0.32, b.top() + h * 0.47);
        check.lineTo(b.left() + w * 0.46, b.top() + h * 0.60);
        check.lineTo(b.left() + w * 0.70, b.top() + h * 0.34);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, std::max(1.2, w * 0.10), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(check);
        p.restore();
    };
}

GlassGlyph GlassGlyphs::plus()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height()) * 0.36;
        const QPointF o = r.center();
        p.setPen(QPen(c, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(o.x() - s, o.y()), QPointF(o.x() + s, o.y()));
        p.drawLine(QPointF(o.x(), o.y() - s), QPointF(o.x(), o.y() + s));
        p.restore();
    };
}

GlassGlyph GlassGlyphs::power()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        p.setPen(QPen(c, std::max(1.4, s * 0.11), Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(o.x() - s * 0.38, o.y() - s * 0.34, s * 0.76, s * 0.76), 125 * 16, 290 * 16);
        p.drawLine(QPointF(o.x(), o.y() - s * 0.46), QPointF(o.x(), o.y() - s * 0.04));
        p.restore();
    };
}

GlassGlyph GlassGlyphs::recenter()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        p.setPen(QPen(c, std::max(1.3, s * 0.10), Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(o, s * 0.30, s * 0.30);
        p.drawLine(QPointF(o.x(), o.y() - s * 0.48), QPointF(o.x(), o.y() - s * 0.36));
        p.drawLine(QPointF(o.x(), o.y() + s * 0.36), QPointF(o.x(), o.y() + s * 0.48));
        p.drawLine(QPointF(o.x() - s * 0.48, o.y()), QPointF(o.x() - s * 0.36, o.y()));
        p.drawLine(QPointF(o.x() + s * 0.36, o.y()), QPointF(o.x() + s * 0.48, o.y()));
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(o, s * 0.10, s * 0.10);
        p.restore();
    };
}

GlassGlyph GlassGlyphs::folder()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        QPainterPath f;
        f.moveTo(o.x() - s * 0.44, o.y() - s * 0.30);
        f.lineTo(o.x() - s * 0.12, o.y() - s * 0.30);
        f.lineTo(o.x() - s * 0.02, o.y() - s * 0.18);
        f.lineTo(o.x() + s * 0.44, o.y() - s * 0.18);
        f.lineTo(o.x() + s * 0.44, o.y() + s * 0.34);
        f.lineTo(o.x() - s * 0.44, o.y() + s * 0.34);
        f.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawPath(f);
        p.restore();
    };
}

GlassGlyph GlassGlyphs::document()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        p.setPen(QPen(c, std::max(1.2, s * 0.09), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        QPainterPath d;
        d.moveTo(o.x() - s * 0.30, o.y() - s * 0.44);
        d.lineTo(o.x() + s * 0.10, o.y() - s * 0.44);
        d.lineTo(o.x() + s * 0.30, o.y() - s * 0.24);
        d.lineTo(o.x() + s * 0.30, o.y() + s * 0.44);
        d.lineTo(o.x() - s * 0.30, o.y() + s * 0.44);
        d.closeSubpath();
        p.drawPath(d);
        p.drawLine(QPointF(o.x() - s * 0.14, o.y() - s * 0.02), QPointF(o.x() + s * 0.14, o.y() - s * 0.02));
        p.drawLine(QPointF(o.x() - s * 0.14, o.y() + s * 0.18), QPointF(o.x() + s * 0.08, o.y() + s * 0.18));
        p.restore();
    };
}

GlassGlyph GlassGlyphs::leaf()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        // 斜放的一片叶子（线条）+ 叶脉 + 叶柄
        p.translate(o);
        p.rotate(-45.0);
        QPainterPath leaf;
        leaf.moveTo(0.0, -s * 0.44);
        leaf.cubicTo(s * 0.32, -s * 0.22, s * 0.28, s * 0.20, 0.0, s * 0.34);
        leaf.cubicTo(-s * 0.28, s * 0.20, -s * 0.32, -s * 0.22, 0.0, -s * 0.44);
        p.setPen(QPen(c, std::max(1.3, s * 0.10), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(leaf);
        p.drawLine(QPointF(0.0, -s * 0.18), QPointF(0.0, s * 0.50));
        p.restore();
    };
}

GlassGlyph GlassGlyphs::gear()
{
    return [](QPainter &p, const QRectF &r, const QColor &c) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        const double s = std::min(r.width(), r.height());
        const QPointF o = r.center();
        p.setPen(QPen(c, std::max(1.4, s * 0.10), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(o, s * 0.26, s * 0.26);
        p.drawEllipse(o, s * 0.08, s * 0.08);
        for (int i = 0; i < 8; ++i) {
            const double a = qDegreesToRadians(i * 45.0);
            p.drawLine(o + QPointF(std::cos(a) * s * 0.33, std::sin(a) * s * 0.33),
                       o + QPointF(std::cos(a) * s * 0.45, std::sin(a) * s * 0.45));
        }
        p.restore();
    };
}

// ═════════════════════════════════════════════════════════════════════════════
// JellyEffect
// ═════════════════════════════════════════════════════════════════════════════
JellyEffect::JellyEffect(QObject *parent)
    : QGraphicsEffect(parent)
{
}

void JellyEffect::setParams(qreal sx, qreal sy, const QPointF &translate, qreal opacity)
{
    m_sx = sx;
    m_sy = sy;
    m_translate = translate;
    m_opacity = std::clamp<qreal>(opacity, 0.0, 1.0);
    update();
}

void JellyEffect::setAnchor(const QPointF &relative)
{
    m_anchor = relative;
    update();
}

void JellyEffect::setSheen(qreal pos, const QRectF &rect, qreal radius)
{
    if (qFuzzyCompare(pos + 3.0, m_sheen + 3.0) && rect == m_sheenRect)
        return;
    m_sheen = pos;
    m_sheenRect = rect;
    m_sheenRadius = radius;
    update();
}

void JellyEffect::draw(QPainter *painter)
{
    if (m_opacity <= 0.001)
        return;
    QPoint offset;
    const QPixmap pm = sourcePixmap(Qt::LogicalCoordinates, &offset, QGraphicsEffect::NoPad);
    if (pm.isNull())
        return;
    const QRectF src = sourceBoundingRect(Qt::LogicalCoordinates);
    const QPointF anchor(src.left() + src.width() * m_anchor.x(), src.top() + src.height() * m_anchor.y());
    painter->save();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setOpacity(painter->opacity() * m_opacity);
    QTransform t;
    t.translate(anchor.x() + m_translate.x(), anchor.y() + m_translate.y());
    t.scale(m_sx, m_sy);
    t.translate(-anchor.x(), -anchor.y());
    painter->setTransform(t, true);
    painter->drawPixmap(offset, pm);
    // 流光：一道斜向高光带扫过玻璃（入场彩蛋）
    if (m_sheen > -0.3 && m_sheen < 1.3 && !m_sheenRect.isEmpty()) {
        const QRectF r = m_sheenRect;
        QLinearGradient g(r.topLeft(), r.bottomRight());
        g.setColorAt(0.0, QColor(255, 255, 255, 0));
        g.setColorAt(1.0, QColor(255, 255, 255, 0));
        const qreal band = 0.08;
        const auto put = [&g](qreal p, int a) {
            if (p > 0.0 && p < 1.0)
                g.setColorAt(p, QColor(255, 255, 255, a));
        };
        put(m_sheen - band, 0);
        put(m_sheen - band * 0.35, 30);
        put(m_sheen, 50);
        put(m_sheen + band * 0.35, 30);
        put(m_sheen + band, 0);
        painter->fillPath(roundedPath(r, m_sheenRadius), g);
    }
    painter->restore();
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassFrame：窗口本体玻璃。每帧只做三件便宜的事：
//   实时磨砂贴图（与屏幕像素一一对齐时 Qt 走纯拷贝）→ 面板着色 → 叠预先算好的边缘高光层
// ═════════════════════════════════════════════════════════════════════════════
class GlassFrame : public QWidget
{
public:
    GlassFrame(GlassDialog *dlg, const QSize &cardSize, int margin, int radius)
        : QWidget(dlg)
        , m_dlg(dlg)
        , m_cardSize(cardSize)
        , m_margin(margin)
        , m_radius(radius)
    {
    }

    QRect cardRect() const { return QRect(QPoint(m_margin, m_margin), m_cardSize); }
    void invalidateStatic()
    {
        m_staticDirty = true;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        ensureStatic();
        const GlassTheme &th = m_dlg->theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(m_ambientPos, m_ambient);
        p.drawImage(m_contactPos, m_contact);

        const QRectF card = cardRect();
        const QPainterPath path = roundedPath(card, m_radius);
        const LiquidLens::Source src = m_dlg->backdropFor(this);
        if (!src.isNull()) {
            QBrush brush(src.image);
            brush.setTransform(QTransform::fromScale(1.0 / src.pxPerLogical, 1.0 / src.pxPerLogical)
                               * QTransform::fromTranslate(src.origin.x(), src.origin.y()));
            p.fillPath(path, brush);
            // 帧还没跟上窗口（极快的拖动）：没盖住的那条用平均色补，绝不出现平铺的对侧画面
            const QRectF covered(src.origin, QSizeF(src.image.width() / src.pxPerLogical,
                                                    src.image.height() / src.pxPerLogical));
            if (!covered.adjusted(1, 1, -1, -1).contains(card)) {
                QPainterPath cov;
                cov.addRect(covered.adjusted(1, 1, -1, -1));
                p.fillPath(path.subtracted(cov), m_dlg->backdrop().meanColor());
            }
        } else {
            p.fillPath(path, th.dark ? QColor(38, 40, 46) : QColor(232, 234, 238));
        }
        p.fillPath(path, m_dlg->panelTint());
        for (const LightStrip &s : m_light)
            p.drawImage(card.topLeft() + s.pos, s.img);
        if (th.dark) {
            // 深色玻璃在深色背景上：一圈极淡的亮边把窗口轮廓托出来
            p.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(roundedPath(card.adjusted(0.5, 0.5, -0.5, -0.5), m_radius - 0.5));
        }
    }

private:
    void ensureStatic()
    {
        const qreal dpr = devicePixelRatioF();
        if (!m_staticDirty && qFuzzyCompare(dpr, m_dpr) && m_dark == m_dlg->theme().dark)
            return;
        m_staticDirty = false;
        m_dpr = dpr;
        const GlassTheme &th = m_dlg->theme();
        m_dark = th.dark;
        const QRectF card = cardRect();
        // 两层投影：大而淡的环境投影 + 贴身的接触投影（玻璃悬浮感）
        qreal pad = 0;
        // 模糊 18 / 下偏 12：投影在 48px 透明边内就已淡到看不见，不会在窗口边缘被齐刷刷切断
        m_ambient = LiquidLens::shadow(card.size(), m_radius, 18.0, withAlpha(th.shadow, th.shadow.alphaF() * 0.85),
                                       m_dpr, &pad);
        m_ambientPos = card.topLeft() - QPointF(pad, pad - 12.0);
        m_contact = LiquidLens::shadow(card.size(), m_radius, 3.0, withAlpha(th.shadow, th.shadow.alphaF() * 0.5),
                                       m_dpr, &pad);
        m_contactPos = card.topLeft() - QPointF(pad, pad - 1.5);
        // 边缘光：左上一段亮弧 + 右下一段反射弧（细、沿轮廓按角度衰减）+ 一丝菲涅尔 + 外缘压暗
        LiquidLens::Style st;
        st.radius = m_radius;
        st.bevel = 18.0;
        st.specular = th.dark ? 0.50 : 0.80;
        st.backLight = 0.62;
        st.fresnel = th.dark ? 0.05 : 0.08;
        st.edgeShade = th.dark ? 0.18 : 0.08;
        const QImage full = LiquidLens::lightingOverlay(card.size(), st, m_dpr);
        // 光照只在边缘一圈（≤ 圆角半径）：切成四条，每帧只混合这四条而不是整张卡片
        const int W = full.width(), H = full.height();
        const int b = std::min({W / 2, H / 2, int(std::ceil((std::max<double>(st.bevel, m_radius) + 2.0) * m_dpr))});
        m_light.clear();
        const auto strip = [&](const QRect &r) {
            if (r.width() <= 0 || r.height() <= 0)
                return;
            QImage part = full.copy(r);
            part.setDevicePixelRatio(m_dpr);
            m_light.push_back({QPointF(r.x() / m_dpr, r.y() / m_dpr), part});
        };
        strip(QRect(0, 0, W, b));
        strip(QRect(0, H - b, W, b));
        strip(QRect(0, b, b, H - 2 * b));
        strip(QRect(W - b, b, b, H - 2 * b));
    }

    struct LightStrip
    {
        QPointF pos;
        QImage img;
    };

    GlassDialog *m_dlg;
    QSize m_cardSize;
    int m_margin;
    int m_radius;
    qreal m_dpr = 0.0;
    bool m_dark = false;
    bool m_staticDirty = true;
    QImage m_ambient, m_contact;
    std::vector<LightStrip> m_light;
    QPointF m_ambientPos, m_contactPos;
};

// ═════════════════════════════════════════════════════════════════════════════
// GlassToast：顶部玻璃胶囊提示（深色有色玻璃），果冻下落 + 挤压回弹
// ═════════════════════════════════════════════════════════════════════════════
class GlassToast : public QWidget
{
public:
    explicit GlassToast(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
        m_opacity.snap(0.0);
        m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
        m_hold.setSingleShot(true);
        QObject::connect(&m_hold, &QTimer::timeout, this, [this] { leave(); });
    }

    void popup(const QString &text, bool error, const QRect &card)
    {
        m_text = text;
        m_error = error;
        m_leaving = false;
        const int tw = QFontMetrics(labelFont()).horizontalAdvance(text);
        m_pill = QSize(tw + 60, 40);
        const int W = m_pill.width() + 2 * kPad;
        const int H = m_pill.height() + 2 * kPad + kDrop;
        setGeometry(card.center().x() - W / 2, card.top() + 12 - kPad - kDrop, W, H);
        const bool visibleNow = isVisible() && m_opacity.value > 0.05;
        if (!visibleNow) {
            m_y.snap(-double(kDrop));
            m_scale.snap(0.55);
            m_wobble.snap(0.0);
            m_opacity.start(0.0, 1.0, 0.12);
        } else {
            m_y.v -= 160.0; // 已显示时再次弹出：原地再蹦一下
            m_scale.v += 1.4;
            m_opacity.start(m_opacity.value, 1.0, 0.08);
        }
        m_y.setParams(380.0, 0.30);
        m_y.target = 0.0;
        m_scale.setParams(420.0, 0.26);
        m_scale.target = 1.0;
        m_wobble.v += 1.5;
        show();
        raise();
        m_hold.start(error ? 2600 : 1700);
        m_driver->kick();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const GlassTheme &t = glassThemeOf(this);
        const qreal dpr = devicePixelRatioF();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setOpacity(clamp01(m_opacity.value));
        const QRectF pill(width() / 2.0 - m_pill.width() / 2.0, kPad + kDrop, m_pill.width(), m_pill.height());
        const QPointF center(pill.center().x(), pill.center().y() + m_y.x);
        const double s = m_scale.x, w = m_wobble.x;
        p.translate(center);
        p.scale(s * (1.0 + w), s * (1.0 - w));
        p.translate(-center);
        p.translate(0, m_y.x);
        const double R = pill.height() / 2.0;
        drawRingShadow(p, pill, R, 6.0, QColor(0, 0, 0, t.dark ? 110 : 64), 3.0, dpr, 1.0);
        LiquidLens::Style st;
        st.radius = R;
        st.bevel = 12.0;
        st.refraction = 9.0;
        st.magnify = 1.0; // 静止态玻璃：提示弹跳时身后实时变化也不重算
        st.dispersion = 0.14;
        st.underTint = glassUnderTintFor(this);
        st.tint = QColor(22, 24, 30, 160); // 深色有色玻璃：任何底上白字都清楚
        st.tintRimFade = 0.35;
        st.milk = 0.0;
        st.specular = 0.95;
        st.fresnel = 0.10;
        st.edgeShade = 0.10;
        p.drawImage(pill.topLeft(), m_lens.render(this, pill, st));

        const QRectF ic(pill.left() + 12, pill.center().y() - 10, 20, 20);
        p.setPen(Qt::NoPen);
        p.setBrush(m_error ? t.red : t.green);
        p.drawEllipse(ic);
        p.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        if (m_error) {
            p.drawLine(QPointF(ic.center().x(), ic.top() + 5), QPointF(ic.center().x(), ic.center().y() + 2));
            p.drawPoint(QPointF(ic.center().x(), ic.bottom() - 5));
        } else {
            QPainterPath ck;
            ck.moveTo(ic.left() + 5.5, ic.center().y() + 0.5);
            ck.lineTo(ic.left() + 8.8, ic.center().y() + 3.8);
            ck.lineTo(ic.right() - 5.0, ic.top() + 6.5);
            p.drawPath(ck);
        }
        p.setFont(labelFont());
        p.setPen(QColor(0xFF, 0xFF, 0xFF));
        p.drawText(QRectF(ic.right() + 9, pill.top(), pill.right() - ic.right() - 21, pill.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, m_text);
    }

private:
    static constexpr int kPad = 18;
    static constexpr int kDrop = 30;

    QFont labelFont() const
    {
        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(QFont::DemiBold);
        return f;
    }

    void leave()
    {
        m_leaving = true;
        m_y.setParams(300.0, 0.85);
        m_y.target = -16.0;
        m_scale.setParams(300.0, 0.85);
        m_scale.target = 0.86;
        m_opacity.start(m_opacity.value, 0.0, 0.18);
        m_driver->kick();
    }

    bool tick(double dt)
    {
        bool moving = m_y.step(dt);
        moving |= m_scale.step(dt);
        moving |= m_wobble.step(dt);
        moving |= m_opacity.step(dt);
        update();
        if (m_leaving && !m_opacity.active) {
            hide();
            return false;
        }
        return moving;
    }

    QString m_text;
    bool m_error = false;
    bool m_leaving = false;
    QSize m_pill;
    Spring m_y{380.0, 0.30, 0.0, 0.05};
    Spring m_scale{420.0, 0.26, 1.0, 0.0005};
    Spring m_wobble{520.0, 0.20, 0.0, 0.0005};
    Tween m_opacity;
    QTimer m_hold;
    SpringDriver *m_driver = nullptr;
    LensCache m_lens;
};

// ═════════════════════════════════════════════════════════════════════════════
// JellyEntrance：任意子控件的果冻入场（页面切换 / 新增行）
// ═════════════════════════════════════════════════════════════════════════════
namespace {
const QString kEntranceName = QStringLiteral("glassJellyEntrance");

class JellyEntrance : public QObject
{
public:
    explicit JellyEntrance(QWidget *target)
        : QObject(target)
        , m_target(target)
    {
        setObjectName(kEntranceName);
        m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
    }

    void start(qreal fromDy, qreal fromScale)
    {
        if (!m_target)
            return;
        if (!m_effect) {
            m_effect = new JellyEffect;
            m_target->setGraphicsEffect(m_effect);
        }
        m_dy = Spring(300.0, 0.34, fromDy, 0.05);
        m_dy.target = 0.0;
        m_scale = Spring(360.0, 0.28, fromScale, 0.0005);
        m_scale.target = 1.0;
        m_wobble = Spring(520.0, 0.22, 0.0, 0.0005);
        m_wobble.v = fromDy >= 0 ? -0.6 : 0.6;
        m_opacity.start(0.0, 1.0, 0.16);
        apply();
        m_driver->kick();
    }

private:
    bool tick(double dt)
    {
        bool moving = m_dy.step(dt);
        moving |= m_scale.step(dt);
        moving |= m_wobble.step(dt);
        moving |= m_opacity.step(dt);
        apply();
        if (!moving) {
            if (m_target)
                m_target->setGraphicsEffect(nullptr); // 静止后摘掉效果，回到直接绘制
            setObjectName(QString());
            deleteLater();
            return false;
        }
        return true;
    }

    void apply()
    {
        if (m_effect)
            m_effect->setParams(m_scale.x * (1.0 + m_wobble.x), m_scale.x * (1.0 - m_wobble.x),
                                QPointF(0.0, m_dy.x), m_opacity.value);
    }

    QPointer<QWidget> m_target;
    QPointer<JellyEffect> m_effect;
    SpringDriver *m_driver = nullptr;
    Spring m_dy, m_scale, m_wobble;
    Tween m_opacity;
};
} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// GlassDialog
// ═════════════════════════════════════════════════════════════════════════════
GlassDialog::GlassDialog(QWidget *parent, const QSize &cardSize, int cornerRadius)
    : QDialog(parent)
    , m_radius(cornerRadius)
{
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setFont(QFont(QStringLiteral("Microsoft YaHei UI"), 9));
    setFixedSize(cardSize.width() + 2 * kShadowMargin, cardSize.height() + 2 * kShadowMargin);
    m_clock.start();

    m_theme = GlassTheme::make(false);
    m_styleSheet = glassStyleSheet(m_theme);
    setStyleSheet(m_styleSheet);

    m_frame = new GlassFrame(this, cardSize, kShadowMargin, cornerRadius);
    m_frame->setGeometry(rect());
    m_card = new QWidget(m_frame);
    m_card->setObjectName(QStringLiteral("glassCard"));
    m_card->setGeometry(m_frame->cardRect());
    m_toast = new GlassToast(m_frame);

    m_opacity.snap(1.0);
    m_driver = new SpringDriver(this, [this](double dt) { return tickJelly(dt); });

    m_settleTimer.setSingleShot(true);
    m_settleTimer.setInterval(150);
    connect(&m_settleTimer, &QTimer::timeout, this, [this] {
        if (isVisible())
            evaluateTheme(false);
    });
    m_staticTimer.setInterval(1800);
    connect(&m_staticTimer, &QTimer::timeout, this, [this] {
        if (recaptureStatic())
            backdropChanged();
    });
    m_parentTimer.setSingleShot(true);
    m_parentTimer.setInterval(0);
    connect(&m_parentTimer, &QTimer::timeout, this, [this] { refreshFromParent(); });
    m_moveTimer.setSingleShot(true);
    m_moveTimer.setInterval(140);
    connect(&m_moveTimer, &QTimer::timeout, this, [this] {
        if (recaptureStatic())
            backdropChanged();
    });
}

GlassDialog::~GlassDialog()
{
    stopLive();
    if (m_glassParent)
        m_glassParent->removeOverlay(this);
}

QColor GlassDialog::panelTint() const
{
    return withAlpha(m_theme.tintColor, m_tint);
}

LiquidLens::Source GlassDialog::backdropFor(const QWidget *w) const
{
    LiquidLens::Source s;
    if (!w || !m_backdrop.isValid() || (w != this && !isAncestorOf(w)))
        return s;
    const LiveCapture::Frame &f = m_backdrop.frame();
    const qreal dpr = devicePixelRatioF();
    const QRect wr = GlassBackdrop::windowRectPhys(this);
    const QPoint inWin = w == this ? QPoint(0, 0) : w->mapTo(this, QPoint(0, 0));
    s.image = f.frost;
    s.pxPerLogical = f.scale * dpr;
    s.origin = QPointF((f.regionPhys.x() - wr.x()) / dpr - inWin.x(), (f.regionPhys.y() - wr.y()) / dpr - inWin.y());
    return s;
}

double GlassDialog::frostSigmaPhys() const
{
    return (m_glassParent ? kChildFrostSigma : kFrostSigma) * devicePixelRatioF();
}

QRect GlassDialog::cardRectPhys() const
{
    const QRect wr = GlassBackdrop::windowRectPhys(this);
    const qreal dpr = devicePixelRatioF();
    const QRect c = m_frame->cardRect();
    return QRect(wr.x() + qRound(c.x() * dpr), wr.y() + qRound(c.y() * dpr), qRound(c.width() * dpr),
                 qRound(c.height() * dpr));
}

QList<QWidget *> GlassDialog::overlayWindows() const
{
    QList<QWidget *> out;
    for (const QPointer<QWidget> &w : m_overlays) {
        if (w && w->isVisible())
            out.append(w.data());
    }
    return out;
}

QRect GlassDialog::neededRegionPhys() const
{
    const int pad = qRound(kRegionPad * devicePixelRatioF());
    QRect r = GlassBackdrop::windowRectPhys(this).adjusted(-pad, -pad, pad, pad);
    for (QWidget *o : overlayWindows())
        r |= GlassBackdrop::windowRectPhys(o).adjusted(-pad, -pad, pad, pad);
    return r;
}

void GlassDialog::updateLiveRegion(bool force)
{
    if (!m_liveRunning)
        return;
    const QRect need = neededRegionPhys();
    const double areaNeed = double(need.width()) * need.height();
    const double areaCur = double(m_liveRegion.width()) * m_liveRegion.height();
    if (!force && m_liveRegion.contains(need) && areaCur < areaNeed * 1.6)
        return; // 还在余量之内：不打扰取帧线程
    const int slack = qRound(kRegionSlack * devicePixelRatioF());
    m_liveRegion = need.adjusted(-slack, -slack, slack, slack);
    LiveCapture::instance()->setRegion(this, m_liveRegion);
}

void GlassDialog::setExcluded(bool on)
{
    if (m_excluded == on)
        return;
    if (GlassBackdrop::setExcludedFromCapture(this, on))
        m_excluded = on;
}

void GlassDialog::startLive()
{
    if (m_liveRunning || !liveCaptureAvailable() || !m_excluded)
        return;
    LiveCapture *lc = LiveCapture::instance();
    connect(lc, &LiveCapture::frameReady, this, &GlassDialog::onLiveFrame, Qt::UniqueConnection);
    const int slack = qRound(kRegionSlack * devicePixelRatioF());
    m_liveRegion = neededRegionPhys().adjusted(-slack, -slack, slack, slack);
    m_liveRunning = lc->start(this, m_liveRegion, frostSigmaPhys());
    if (!m_liveRunning) {
        disconnect(lc, &LiveCapture::frameReady, this, &GlassDialog::onLiveFrame);
        return;
    }
    if (!m_popupWatcher)
        m_popupWatcher = new PopupWatcher(this);
    qApp->installEventFilter(m_popupWatcher);
    for (QWidget *o : overlayWindows())
        GlassBackdrop::setExcludedFromCapture(o, true);
}

void GlassDialog::stopLive()
{
    if (!m_liveRunning)
        return;
    m_liveRunning = false;
    LiveCapture *lc = LiveCapture::instance();
    disconnect(lc, &LiveCapture::frameReady, this, &GlassDialog::onLiveFrame);
    lc->stop(this);
    if (m_popupWatcher) {
        qApp->removeEventFilter(m_popupWatcher);
        // 正开着的菜单 / 提示框：恢复成截图可见
        const auto tops = QApplication::topLevelWidgets();
        for (QWidget *w : tops) {
            if (w != this && w->isVisible() && (w->windowType() == Qt::Popup || w->windowType() == Qt::ToolTip))
                GlassBackdrop::setExcludedFromCapture(w, false);
        }
    }
}

void GlassDialog::onLiveFrame()
{
    LiveCapture *lc = LiveCapture::instance();
    if (!m_liveRunning)
        return;
    if (lc->owner() != this) {
        // 取帧线程被别的玻璃窗接管了：退回静态模式
        stopLive();
        setExcluded(false);
        m_staticTimer.start();
        return;
    }
    const LiveCapture::Frame f = lc->latest();
    if (f.isNull() || f.seq == m_lastSeq)
        return;
    m_lastSeq = f.seq;
    m_backdrop.setFrame(f);
    backdropChanged();
}

bool GlassDialog::recaptureStatic()
{
    if (!isVisible() || m_glassParent || m_liveRunning || m_closing)
        return false;
    QList<QWidget *> exclude{this};
    exclude += overlayWindows();
    return m_backdrop.capture(neededRegionPhys(), exclude, frostSigmaPhys());
}

void GlassDialog::refreshFromParent()
{
    if (!m_glassParent || !isVisible())
        return;
    const int pad = qRound(kRegionPad * devicePixelRatioF());
    const QRect region = GlassBackdrop::windowRectPhys(this).adjusted(-pad, -pad, pad, pad);
    const LiveCapture::Frame f = m_glassParent->frameForOverlay(region, frostSigmaPhys());
    if (f.isNull())
        return;
    m_backdrop.setFrame(f);
    backdropChanged();
}

void GlassDialog::backdropChanged()
{
    ++m_glassVersion;
    evaluateTheme(false);
    // 只重绘玻璃卡片（四周的投影是静态的）；静止的控件是半透明缓存图，不重算
    m_frame->update(m_frame->cardRect());
    emit glassUpdated();
}

void GlassDialog::addOverlay(QWidget *window)
{
    if (!window)
        return;
    m_overlays.removeAll(QPointer<QWidget>());
    bool known = false;
    for (const QPointer<QWidget> &w : m_overlays)
        known = known || w == window;
    if (!known)
        m_overlays.append(window);
    m_contentDirty = true;
    if (m_liveRunning) {
        GlassBackdrop::setExcludedFromCapture(window, true);
        updateLiveRegion(false);
    }
}

void GlassDialog::removeOverlay(QWidget *window)
{
    m_overlays.removeAll(QPointer<QWidget>());
    m_overlays.removeAll(QPointer<QWidget>(window));
    updateLiveRegion(false);
}

void GlassDialog::overlayMoved()
{
    updateLiveRegion(false);
}

void GlassDialog::ensureContentLayer()
{
    if (!m_contentDirty && !m_contentLayer.isNull())
        return;
    m_contentDirty = false;
    // 半分辨率足矣：它马上会被再磨砂一次
    const QRect card = m_frame->cardRect();
    const double s = 0.5;
    QImage layer(std::max(1, qCeil(card.width() * s)), std::max(1, qCeil(card.height() * s)),
                 QImage::Format_ARGB32_Premultiplied);
    layer.fill(Qt::transparent);
    {
        QPainter p(&layer);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.scale(s, s);
        m_card->render(&p, QPoint(0, 0), QRegion(), QWidget::DrawChildren);
    }
    m_contentLayer = layer;
}

LiveCapture::Frame GlassDialog::frameForOverlay(const QRect &regionPhys, double frostSigmaPhys)
{
    LiveCapture::Frame out;
    if (regionPhys.width() < 8 || regionPhys.height() < 8)
        return out;
    const double ks = kOverlayScale;
    const QSize sz(std::max(4, int(std::lround(regionPhys.width() * ks))),
                   std::max(4, int(std::lround(regionPhys.height() * ks))));
    QImage img(sz, QImage::Format_RGB32);
    // 1) 本窗口身后的磨砂（越界按边缘延展）
    const LiveCapture::Frame &f = m_backdrop.frame();
    if (!f.isNull() && !f.small.isNull()) {
        const QImage &s = f.small;
        const double kf = f.smallScale;
        const int W = s.width(), H = s.height();
        std::vector<int> xs(size_t(sz.width()));
        for (int x = 0; x < sz.width(); ++x) {
            const double px = regionPhys.x() + (x + 0.5) / ks;
            xs[size_t(x)] = std::clamp(int(std::floor((px - f.regionPhys.x()) * kf)), 0, W - 1);
        }
        for (int y = 0; y < sz.height(); ++y) {
            const double py = regionPhys.y() + (y + 0.5) / ks;
            const int sy = std::clamp(int(std::floor((py - f.regionPhys.y()) * kf)), 0, H - 1);
            const QRgb *src = reinterpret_cast<const QRgb *>(s.constScanLine(sy));
            QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
            for (int x = 0; x < sz.width(); ++x)
                dst[x] = src[xs[size_t(x)]] | 0xFF000000u;
        }
    } else {
        img.fill(m_backdrop.meanColor());
    }
    // 2) 本窗口的面板着色 + 全部内容
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRect wr = GlassBackdrop::windowRectPhys(this);
        const qreal dpr = devicePixelRatioF();
        p.translate((wr.x() - regionPhys.x()) * ks, (wr.y() - regionPhys.y()) * ks);
        p.scale(ks * dpr, ks * dpr); // 之后按本窗口的逻辑坐标绘制
        const QRectF card = m_frame->cardRect();
        p.fillPath(roundedPath(card, m_radius), panelTint());
        ensureContentLayer();
        p.drawImage(card, m_contentLayer);
    }
    // 3) 再磨砂一次（三次盒式 ≈ 高斯）
    const double sigmaSmall = frostSigmaPhys * ks;
    const int r = std::max(1, int(std::lround((std::sqrt(4.0 * sigmaSmall * sigmaSmall + 1.0) - 1.0) / 2.0)));
    GlassBackdrop::boxBlur(img, r, 3);
    out.frost = img;
    out.small = img;
    out.regionPhys = regionPhys;
    out.scale = double(sz.width()) / regionPhys.width();
    out.smallScale = out.scale;
    out.seq = m_glassVersion;
    return out;
}

void GlassDialog::setLiveGlass(bool on)
{
    if (m_liveWanted == on)
        return;
    m_liveWanted = on;
    if (!isVisible() || !m_opened || m_glassParent)
        return;
    if (on) {
        if (!liveCaptureAvailable())
            return;
        setExcluded(true);
        startLive();
        if (m_liveRunning)
            m_staticTimer.stop();
        else
            setExcluded(false);
    } else {
        stopLive();
        setExcluded(false);
        m_staticTimer.start();
        if (recaptureStatic())
            backdropChanged();
    }
}

void GlassDialog::setDragHandle(QWidget *handle)
{
    if (m_dragHandle)
        m_dragHandle->removeEventFilter(this);
    m_dragHandle = handle;
    if (handle)
        handle->installEventFilter(this);
}

// 按身后亮度选浅色 / 深色玻璃，并只加“刚好够看清字”的着色。
// 亮度做 0.7s 时间平滑 + 迟滞 + 两次翻转至少隔 1.5s：身后播视频时不会忽明忽暗地闪
void GlassDialog::evaluateTheme(bool force)
{
    double mean = 160.0, sd = 0.0;
    m_backdrop.lumaStats(cardRectPhys(), mean, sd);
    const qint64 now = m_clock.elapsed();
    if (force || m_lumaEma < 0.0) {
        m_lumaEma = mean;
        m_sdEma = sd;
    } else {
        const double dt = std::clamp((now - m_lumaStamp) / 1000.0, 0.0, 2.0);
        const double a = 1.0 - std::exp(-dt / 0.7);
        m_lumaEma += (mean - m_lumaEma) * a;
        m_sdEma += (sd - m_sdEma) * a;
    }
    m_lumaStamp = now;

    bool dark = m_theme.dark;
    if (force) {
        dark = m_lumaEma < 118.0;
    } else if (now - m_lastFlip > 1500) {
        if (dark && m_lumaEma > 140.0)
            dark = false;
        else if (!dark && m_lumaEma < 96.0)
            dark = true;
    }
    // 浅色玻璃把亮度托到 ≈205，深色压到 ≈45；身后越杂乱着色略增
    double tint = dark ? (m_lumaEma - 45.0) / std::max(1.0, m_lumaEma - 16.0)
                       : (205.0 - m_lumaEma) / std::max(1.0, 255.0 - m_lumaEma);
    tint = clamp01(tint) + m_sdEma / 255.0 * 0.30;
    tint = std::clamp(tint, dark ? 0.20 : 0.24, 0.68);

    const bool flip = force || dark != m_theme.dark;
    // 浓度死区：与当前差不到 0.03 就不动（肉眼看不出）——身后播视频时不会每帧都改着色、
    // 让所有控件的缓存失效
    if (flip || std::abs(tint - m_tint) > 0.03) {
        const bool changed = std::abs(tint - m_tint) > 1e-6;
        m_tint = std::round(tint * 100.0) / 100.0;
        if (!flip && changed)
            m_frame->update(m_frame->cardRect());
    }
    if (flip) {
        if (!force)
            m_lastFlip = now;
        m_theme = GlassTheme::make(dark);
        applyTheme();
    }
    // 平滑后的亮度还没追上：身后可能已经不再出帧，过一会儿再算一次，直到稳定
    if (!force && (std::abs(mean - m_lumaEma) > 2.0 || std::abs(sd - m_sdEma) > 2.0) && !m_settleTimer.isActive())
        m_settleTimer.start();
}

void GlassDialog::applyTheme()
{
    const QString qss = glassStyleSheet(m_theme);
    if (qss != m_styleSheet) {
        m_styleSheet = qss;
        setStyleSheet(qss);
    }
    m_frame->invalidateStatic();
    m_contentDirty = true;
    const auto kids = findChildren<QWidget *>();
    for (QWidget *w : kids)
        w->update();
    emit themeChanged();
}

void GlassDialog::ensureEffect()
{
    if (m_effect)
        return;
    auto *e = new JellyEffect;
    m_effect = e;
    m_frame->setGraphicsEffect(e);
}

void GlassDialog::applyEffectParams()
{
    if (!m_effect)
        return;
    const double s = m_scale.x, w = m_wobble.x;
    m_effect->setParams(s * (1.0 + w), s * (1.0 - w), QPointF(m_shakeX.x, 0.0), m_opacity.value);
    m_effect->setSheen(m_sheen, QRectF(m_frame->cardRect()), m_radius);
}

bool GlassDialog::tickJelly(double dt)
{
    bool moving = false;
    moving |= m_scale.step(dt);
    moving |= m_wobble.step(dt);
    moving |= m_shakeX.step(dt);
    moving |= m_opacity.step(dt);
    if (m_sheenClock >= 0.0) {
        m_sheenClock += dt;
        const double t = (m_sheenClock - 0.14) / 0.95;
        if (t >= 1.0) {
            m_sheenClock = -1.0;
            m_sheen = -1.0;
        } else {
            m_sheen = -0.25 + 1.5 * std::max(0.0, t);
            moving = true;
        }
    }
    if (m_closing && !m_opacity.active) {
        applyEffectParams();
        QDialog::done(m_doneCode); // 收起动画播完才真正关闭
        return false;
    }
    applyEffectParams();
    if (!moving) {
        if (m_effect)
            m_frame->setGraphicsEffect(nullptr); // 静止后摘掉效果，回到直接绘制
        return false;
    }
    return true;
}

void GlassDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (m_opened)
        return;
    m_opened = true;
    m_closing = false;
    m_lumaEma = -1.0;
    m_lastSeq = 0;

    // 叠在另一个（可见的）玻璃窗上：身后 = 那个窗口此刻的样子
    m_glassParent = nullptr;
    for (QWidget *p = parentWidget(); p; p = p->parentWidget()) {
        if (auto *g = qobject_cast<GlassDialog *>(p)) {
            if (g->isVisible())
                m_glassParent = g;
            break;
        }
    }
    if (m_glassParent) {
        if (m_glassParent->isLive())
            setExcluded(true); // 别被父窗的实时取帧抓进去
        m_glassParent->addOverlay(this);
        connect(m_glassParent, &GlassDialog::glassUpdated, this, [this] {
            if (!m_parentTimer.isActive())
                m_parentTimer.start();
        });
        refreshFromParent();
    } else {
        bool live = false;
        if (m_liveWanted && liveCaptureAvailable()) {
            // 实时：先设为对捕获不可见，再同步抓一帧垫底（此刻窗口还没上屏），随后交给取帧线程
            setExcluded(true);
            if (m_excluded) {
                m_backdrop.capture(neededRegionPhys(), {}, frostSigmaPhys());
                startLive();
                live = m_liveRunning;
            }
        }
        if (!live) {
            setExcluded(false);
            m_backdrop.capture(neededRegionPhys(), {this}, frostSigmaPhys());
            m_staticTimer.start();
        }
    }
    ++m_glassVersion;
    evaluateTheme(true);
    m_frame->invalidateStatic();

    // 果冻入场：从 0.88 弹出（越过 1 再回落），叠加横竖交替的挤压晃动，随后流光扫过
    ensureEffect();
    m_scale.setParams(300.0, 0.30);
    m_scale.x = 0.88;
    m_scale.v = 0.0;
    m_scale.target = 1.0;
    m_wobble.x = 0.0;
    m_wobble.v = 0.95;
    m_wobble.target = 0.0;
    m_shakeX.snap(0.0);
    m_opacity.start(0.0, 1.0, 0.16);
    m_sheen = -1.0;
    m_sheenClock = 0.0;
    applyEffectParams();
    m_driver->kick();
}

void GlassDialog::hideEvent(QHideEvent *event)
{
    stopLive();
    m_staticTimer.stop();
    m_moveTimer.stop();
    m_parentTimer.stop();
    if (m_glassParent) {
        disconnect(m_glassParent, &GlassDialog::glassUpdated, this, nullptr);
        m_glassParent->removeOverlay(this);
        m_glassParent = nullptr;
    }
    setExcluded(false); // 关窗后绝不留“对截图不可见”
    m_driver->stop();
    m_settleTimer.stop();
    if (m_effect)
        m_frame->setGraphicsEffect(nullptr);
    m_opened = false;
    m_closing = false;
    m_dragging = false;
    QDialog::hideEvent(event);
}

void GlassDialog::moveEvent(QMoveEvent *event)
{
    QDialog::moveEvent(event);
    if (!m_opened || !m_frame)
        return;
    if (m_glassParent) {
        m_glassParent->overlayMoved();
        if (!m_parentTimer.isActive())
            m_parentTimer.start();
    } else if (m_liveRunning) {
        updateLiveRegion(false);
    } else {
        // 静态模式：帧盖不住玻璃了立刻补抓，否则等拖动停下再抓
        if (!m_backdrop.regionPhys().contains(cardRectPhys()) && recaptureStatic())
            ++m_glassVersion;
        m_moveTimer.start();
    }
    m_frame->update(m_frame->cardRect()); // 玻璃透出新位置身后的景（帧按桌面坐标对齐，零抓屏）
}

void GlassDialog::done(int r)
{
    if (!isVisible()) {
        QDialog::done(r);
        return;
    }
    if (m_closing)
        return;
    m_closing = true;
    m_doneCode = r;
    m_staticTimer.stop();
    m_dragging = false;
    ensureEffect();
    m_scale.setParams(520.0, 0.62);
    m_scale.target = 0.90;
    m_wobble.v -= 0.5;
    m_opacity.start(m_opacity.value, 0.0, 0.17);
    m_sheenClock = -1.0;
    m_sheen = -1.0;
    applyEffectParams();
    m_driver->kick();
}

void GlassDialog::shake()
{
    if (!isVisible() || m_closing)
        return;
    ensureEffect();
    m_shakeX.v += 640.0;
    m_wobble.v += 0.35;
    applyEffectParams();
    m_driver->kick();
}

void GlassDialog::toast(const QString &text, bool error)
{
    m_toast->popup(text, error, m_frame->cardRect());
}

void GlassDialog::jellyIn(QWidget *w, qreal fromDy, qreal fromScale)
{
    if (!w)
        return;
    QObject *existing = w->findChild<QObject *>(kEntranceName, Qt::FindDirectChildrenOnly);
    auto *entrance = existing ? static_cast<JellyEntrance *>(existing) : new JellyEntrance(w);
    entrance->start(fromDy, fromScale);
}

bool GlassDialog::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_dragHandle) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton) {
                m_dragging = true;
                m_dragMoved = false;
                m_dragPressPos = me->globalPosition().toPoint();
                m_dragOffset = m_dragPressPos - frameGeometry().topLeft();
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (m_dragging && (me->buttons() & Qt::LeftButton)) {
                const QPoint g = me->globalPosition().toPoint();
                if (!m_dragMoved) {
                    if ((g - m_dragPressPos).manhattanLength() < 3)
                        return true;
                    m_dragMoved = true;
                }
                move(g - m_dragOffset);
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease:
            if (m_dragging) {
                m_dragging = false;
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QDialog::eventFilter(watched, event);
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassNav：彩色图标方块 + 玻璃选中胶囊（滑动 / 按住时抬起成放大镜）
// ═════════════════════════════════════════════════════════════════════════════
namespace {
constexpr double kNavItemH = 38.0;
constexpr double kNavGap = 2.0;
constexpr double kNavPad = 4.0;
} // namespace

GlassNav::GlassNav(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

void GlassNav::addItem(const QString &text, Icon icon)
{
    Item it;
    it.text = text;
    it.icon = icon;
    m_items.push_back(it);
    m_baseKey = 0;
    updateGeometry();
    update();
}

QSize GlassNav::sizeHint() const
{
    return QSize(172, int(kNavPad * 2 + m_items.size() * (kNavItemH + kNavGap)));
}

QRectF GlassNav::itemRect(int row) const
{
    return QRectF(kNavPad, kNavPad + row * (kNavItemH + kNavGap), width() - 2 * kNavPad, kNavItemH);
}

double GlassNav::rowCenter(int row) const
{
    return kNavPad + row * (kNavItemH + kNavGap) + kNavItemH / 2.0;
}

int GlassNav::rowAt(const QPointF &pos) const
{
    for (int i = 0; i < int(m_items.size()); ++i) {
        if (itemRect(i).adjusted(0, -kNavGap / 2, 0, kNavGap / 2).contains(pos))
            return i;
    }
    return -1;
}

void GlassNav::setCurrentRow(int row)
{
    if (row < 0 || row >= int(m_items.size()) || row == m_current)
        return;
    const double target = rowCenter(row);
    m_dir = (m_current < 0 || target >= m_pillY.x) ? 1.0 : -1.0;
    m_current = row;
    if (!isVisible()) {
        m_pillY.snap(target);
        m_deform.snap(0.0);
    } else {
        m_pillY.target = target;
        m_driver->kick();
    }
    update();
    emit currentRowChanged(row);
}

bool GlassNav::tick(double dt)
{
    bool moving = m_pillY.step(dt);
    // 形变跟随速度但有滞后：滑动中沿方向拉长，停下时越过 0 → 压扁 → 回弹
    m_deform.target = std::clamp(m_pillY.v / 2300.0, -0.38, 0.38);
    moving |= m_deform.step(dt);
    moving |= m_press.step(dt);
    for (Item &it : m_items)
        moving |= it.hover.step(dt);
    update();
    return moving;
}

void GlassNav::paintItem(QPainter &p, int row, const QColor &textColor, bool bold) const
{
    const QRectF r = itemRect(row);
    const Item &it = m_items[size_t(row)];
    const bool dark = glassThemeOf(this).dark;
    // 图标：Apple 设置里那种彩色圆角方块 + 白色线条图形
    const QRectF ic(r.left() + 8.0, r.center().y() - 11.0, 22.0, 22.0);
    const QColor c = navIconColor(it.icon, dark);
    QLinearGradient g(ic.topLeft(), ic.bottomLeft());
    g.setColorAt(0.0, mix(c, QColor(Qt::white), 0.16));
    g.setColorAt(1.0, c);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.fillPath(roundedPath(ic, 6.0), g);
    drawNavGlyph(p, it.icon, ic.adjusted(5.0, 5.0, -5.0, -5.0), QColor(Qt::white));
    QFont f = font();
    f.setPixelSize(13);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    p.setFont(f);
    p.setPen(textColor);
    p.drawText(QRectF(ic.right() + 10.0, r.top(), r.right() - ic.right() - 14.0, r.height()),
               Qt::AlignVCenter | Qt::AlignLeft, it.text);
    p.restore();
}

// 选中透镜的采样源：导航身后的磨砂 + 面板着色 + 全部条目（完全不透明，透镜边缘不会采到“空”）
const QImage &GlassNav::baseImage()
{
    const qreal dpr = devicePixelRatioF();
    quint64 ver = 0;
    const LiquidLens::Source src = glassBackdropFor(this, &ver);
    const QColor under = glassUnderTintFor(this);
    quint64 key = mixHash(1469598103934665603ull, ver);
    key = mixHash(key, quint64(m_current + 1));
    key = mixHash(key, (quint64(quint32(width())) << 32) | quint32(height()));
    key = mixHash(key, qz(dpr));
    key = mixHash(key, under.rgba());
    key = mixHash(key, glassThemeOf(this).dark ? 2u : 1u);
    if (key == m_baseKey && !m_base.isNull())
        return m_base;
    m_baseKey = key;
    m_base = QImage(std::max(1, qRound(width() * dpr)), std::max(1, qRound(height() * dpr)),
                    QImage::Format_ARGB32_Premultiplied);
    m_base.setDevicePixelRatio(dpr);
    QPainter b(&m_base);
    b.setRenderHint(QPainter::Antialiasing);
    b.setRenderHint(QPainter::SmoothPixmapTransform);
    if (!src.isNull()) {
        QBrush brush(src.image);
        brush.setTransform(QTransform::fromScale(1.0 / src.pxPerLogical, 1.0 / src.pxPerLogical)
                           * QTransform::fromTranslate(src.origin.x(), src.origin.y()));
        b.fillRect(QRectF(rect()), brush);
    } else {
        b.fillRect(QRectF(rect()), QColor(128, 128, 128));
    }
    b.fillRect(QRectF(rect()), under);
    const GlassTheme &t = glassThemeOf(this);
    for (int i = 0; i < int(m_items.size()); ++i)
        paintItem(b, i, t.text, i == m_current);
    return m_base;
}

void GlassNav::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int i = 0; i < int(m_items.size()); ++i) {
        const double h = clamp01(m_items[size_t(i)].hover.x);
        if (h > 0.01 && i != m_current)
            p.fillPath(roundedPath(itemRect(i), 9.0), withAlpha(t.hoverFill, t.hoverFill.alphaF() * h));
    }
    // 条目永远画在各自的固定位置：滑动的只有玻璃，文字不跟着走
    for (int i = 0; i < int(m_items.size()); ++i)
        paintItem(p, i, t.text, i == m_current);
    if (m_current < 0)
        return;

    // 选中胶囊：静止时是一块乳白玻璃；滑动 / 按住时“抬起”——着色褪去、像放大镜一样
    // 把下面的图标文字放大折射出来，并沿运动方向拉长、落位压扁回弹。
    // 拖动中方向随手来回变：只按速度大小拉长（松手后才回到“越过终点压扁”的方向逻辑）
    const double lift = clamp01(std::abs(m_pillY.v) / 650.0 + std::max(0.0, m_press.x) * 0.75);
    const double f = std::clamp(m_dragging ? 1.0 + std::abs(m_deform.x) : 1.0 + m_deform.x * m_dir, 0.62, 1.55);
    const double baseW = width() - 2 * kNavPad;
    const double h = kNavItemH * f * (1.0 + 0.06 * lift);
    const double w = baseW * std::clamp(1.0 - (f - 1.0) * 0.30, 0.82, 1.12) * (1.0 + 0.03 * lift);
    const QRectF pill(width() / 2.0 - w / 2.0, m_pillY.x - h / 2.0, w, h);
    const double R = std::min(10.0, h / 2.0);
    if (lift > 0.02) {
        // 胶囊尺寸随形变连续变化：投影用静止尺寸缓存一张，按当前尺寸缩放绘制，强弱用透明度调
        qreal pad = 0;
        const QSizeF restSize(baseW, kNavItemH);
        const QImage sh = LiquidLens::shadow(restSize, std::min(10.0, kNavItemH / 2.0), 6.0,
                                             QColor(0, 0, 0, t.dark ? 90 : 46), dpr, &pad);
        const QRectF target(pill.left() - pad * pill.width() / restSize.width(),
                            pill.top() - pad * pill.height() / restSize.height() + 3.0 * lift,
                            (restSize.width() + 2 * pad) * pill.width() / restSize.width(),
                            (restSize.height() + 2 * pad) * pill.height() / restSize.height());
        p.save();
        p.setOpacity(lift);
        p.drawImage(target, sh);
        p.restore();
    }
    LiquidLens::Style st;
    st.radius = R;
    st.bevel = std::min(10.0, h * 0.30);
    st.refraction = 4.0 + 10.0 * lift;
    st.magnify = 1.0 + 0.22 * lift;
    st.dispersion = 0.14;
    st.tint = t.dark ? rgba(255, 255, 255, 0.13 * (1.0 - 0.7 * lift)) : rgba(255, 255, 255, 0.62 * (1.0 - 0.8 * lift));
    st.tintRimFade = 0.4;
    st.milk = 0.0;
    st.specular = t.specular * (0.85 + 0.45 * lift);
    st.fresnel = 0.10 + 0.12 * lift;
    st.edgeShade = t.dark ? 0.10 : 0.05;
    if (lift < 0.01 && std::abs(f - 1.0) < 0.003) {
        // 静止：半透明玻璃叠在面板上，身后实时变化也不用重算
        quint64 key = mixHash(styleHash(st), qz(pill.width()));
        key = mixHash(key, qz(pill.height()));
        key = mixHash(key, qz(dpr));
        if (key != m_pillKey || m_pillStatic.isNull()) {
            m_pillStatic = LiquidLens::renderStatic(pill.size(), st, dpr);
            m_pillKey = key;
        }
        p.drawImage(pill.topLeft(), m_pillStatic);
    } else {
        LiquidLens::Source src;
        src.image = baseImage();
        src.pxPerLogical = dpr;
        src.origin = -pill.topLeft();
        p.drawImage(pill.topLeft(), LiquidLens::render(src, pill.size(), st, dpr));
    }
    // 玻璃底下的条目在玻璃上面再画一遍（同样在固定位置，按胶囊形状抗锯齿裁剪）：
    // 静止时文字清楚地压在玻璃上；滑动 / 按住时淡出，露出透镜里放大折射的那一份——
    // 玻璃像放大镜一样从固定不动的文字上滑过。抬起过半就完全淡出：两份字（原位 + 放大）
    // 不同时出现，透镜里不会叠出重影
    const double crisp = 1.0 - smoothstep01(lift / 0.55);
    if (crisp > 0.02) {
        const QRect box = pill.toAlignedRect().adjusted(-1, -1, 1, 1).intersected(rect());
        if (!box.isEmpty()) {
            const QSize px(std::max(1, qCeil(box.width() * dpr)), std::max(1, qCeil(box.height() * dpr)));
            QImage layer(px, QImage::Format_ARGB32_Premultiplied);
            layer.fill(Qt::transparent);
            layer.setDevicePixelRatio(dpr);
            QImage mask(px, QImage::Format_ARGB32_Premultiplied);
            mask.fill(Qt::transparent);
            mask.setDevicePixelRatio(dpr);
            {
                QPainter mp(&mask);
                mp.setRenderHint(QPainter::Antialiasing);
                mp.translate(-box.topLeft());
                mp.fillPath(roundedPath(pill, R), QColor(0, 0, 0, 255));
            }
            {
                QPainter lp(&layer);
                lp.setRenderHint(QPainter::Antialiasing);
                lp.translate(-box.topLeft());
                for (int i = 0; i < int(m_items.size()); ++i) {
                    if (itemRect(i).intersects(pill))
                        paintItem(lp, i, t.text, i == m_current);
                }
                lp.resetTransform();
                lp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                lp.drawImage(QPointF(0, 0), mask);
            }
            p.save();
            p.setOpacity(crisp);
            p.drawImage(QPointF(box.topLeft()), layer);
            p.restore();
        }
    }
}

void GlassNav::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const int row = rowAt(event->position());
    if (row < 0)
        return;
    m_press.target = 1.0; // 按住：透镜抬起
    m_dragArmed = true;
    m_dragging = false;
    m_pressY = event->position().y();
    m_grabOffset = rowCenter(row) - m_pressY;
    m_driver->kick();
    if (row == m_current) {
        m_deform.v += 1.3 * m_dir; // 点已选中的项：原地 Q 弹一下
        return;
    }
    setCurrentRow(row);
}

// 拖动：胶囊中心跟随指针（保持按下时的相对位置），越过首尾项按橡皮筋阻尼；
// 中心落在哪一项就实时切到哪一页——与旧版“按住在列表上上下拖动换页”同样的手感
void GlassNav::dragTo(double y)
{
    const int n = int(m_items.size());
    if (n <= 0)
        return;
    const double top = rowCenter(0), bottom = rowCenter(n - 1);
    const double c = kNavItemH * 0.55; // 橡皮筋：越拉越拉不动，最多再出去 c
    const auto rubber = [c](double d) { return c * (1.0 - 1.0 / (d / c + 1.0)); };
    double want = y + m_grabOffset;
    if (want < top)
        want = top - rubber(top - want);
    else if (want > bottom)
        want = bottom + rubber(want - bottom);
    m_pillY.target = want;
    const double inside = std::clamp(want, top, bottom);
    const int row = std::clamp(int(std::lround((inside - top) / (kNavItemH + kNavGap))), 0, n - 1);
    if (row != m_current) {
        m_current = row;
        emit currentRowChanged(row);
    }
    m_driver->kick();
    update();
}

void GlassNav::setHoverRow(int row)
{
    if (row == m_hoverRow)
        return;
    m_hoverRow = row;
    for (int i = 0; i < int(m_items.size()); ++i)
        m_items[size_t(i)].hover.target = (i == row) ? 1.0 : 0.0;
    m_driver->kick();
}

void GlassNav::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_dragging) {
        m_dragging = false;
        // 松手：恢复果冻弹簧，带着手上的速度吸附到所在项——越过一点再压扁回弹
        m_pillY.setParams(340.0, 0.30);
        m_pillY.target = rowCenter(m_current);
        // 形变方向接上此刻的形变符号：拖动中“只拉长”切回“方向逻辑”的那一帧不跳
        if (std::abs(m_deform.x) > 0.01)
            m_dir = m_deform.x > 0.0 ? 1.0 : -1.0;
        else
            m_dir = m_pillY.target >= m_pillY.x ? 1.0 : -1.0;
        setCursor(Qt::PointingHandCursor);
        setHoverRow(rect().contains(event->position().toPoint()) ? rowAt(event->position()) : -1);
    }
    m_dragArmed = false;
    m_press.target = 0.0;
    m_driver->kick();
    QWidget::mouseReleaseEvent(event);
}

void GlassNav::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragArmed && (event->buttons() & Qt::LeftButton)) {
        const double y = event->position().y();
        if (!m_dragging && std::abs(y - m_pressY) >= 4.0) {
            m_dragging = true;
            // 拖动中弹簧更硬、阻尼更大：胶囊紧跟指针，只留一点液体般的滞后
            m_pillY.setParams(900.0, 0.62);
            setHoverRow(-1); // 拖动时不显示悬停底
            setCursor(Qt::ClosedHandCursor);
        }
        if (m_dragging) {
            dragTo(y);
            return;
        }
    }
    setHoverRow(rowAt(event->position()));
}

void GlassNav::leaveEvent(QEvent *)
{
    setHoverRow(-1);
    if (m_dragging || m_dragArmed)
        return; // 拖动中指针出界（仍在抓取中）：不放下透镜
    m_press.target = 0.0;
    m_driver->kick();
}

void GlassNav::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Down)
        setCurrentRow(std::min(int(m_items.size()) - 1, m_current + 1));
    else if (event->key() == Qt::Key_Up)
        setCurrentRow(std::max(0, m_current - 1));
    else
        QWidget::keyPressEvent(event);
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassGroup：平整的半透明分组底 + 组内细分隔线
// ═════════════════════════════════════════════════════════════════════════════
GlassGroup::GlassGroup(QWidget *parent)
    : QFrame(parent)
{
    m_rows = new QVBoxLayout(this);
    m_rows->setContentsMargins(0, 0, 0, 0);
    m_rows->setSpacing(0);
}

void GlassGroup::addRow(QWidget *row)
{
    m_rows->addWidget(row);
    update();
}

void GlassGroup::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    const qreal hair = 1.0 / dpr; // 一个物理像素
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(hair / 2, hair / 2, -hair / 2, -hair / 2);
    const QPainterPath path = roundedPath(r, kRadius);
    p.fillPath(path, t.groupFill);
    p.setPen(QPen(t.groupStroke, hair));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    // 组内分隔线：左右内缩，对齐到物理像素（细而清晰）
    p.setPen(QPen(t.separator, hair));
    const QWidget *prev = nullptr;
    for (int i = 0; i < m_rows->count(); ++i) {
        QWidget *w = m_rows->itemAt(i)->widget();
        if (!w || !w->isVisible() || w->height() < 4)
            continue;
        if (prev) {
            double y = (prev->geometry().bottom() + 1 + w->geometry().top()) / 2.0;
            y = (std::floor(y * dpr) + 0.5) / dpr;
            p.drawLine(QPointF(14.0, y), QPointF(width() - 14.0, y));
        }
        prev = w;
    }
}

GlassRow::GlassRow(QWidget *parent)
    : QFrame(parent)
{
}

// ═════════════════════════════════════════════════════════════════════════════
// LiquidSwitch：iOS 26 开关——胶囊旋钮，按住/拨动时变成放大轨道的玻璃透镜
// ═════════════════════════════════════════════════════════════════════════════
LiquidSwitch::LiquidSwitch(QWidget *parent)
    : QCheckBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFixedSize(sizeHint());
    m_driver = new SpringDriver(this, [this](double dt) {
        bool moving = m_pos.step(dt);
        moving |= m_press.step(dt);
        update();
        return moving;
    });
}

void LiquidSwitch::syncTarget(bool animate)
{
    const double target = isChecked() ? 1.0 : 0.0;
    if (!animate) {
        m_pos.snap(target);
        update();
        return;
    }
    if (m_pos.target != target) {
        m_pos.target = target;
        m_driver->kick();
    }
}

void LiquidSwitch::checkStateSet()
{
    QCheckBox::checkStateSet();
    syncTarget(isVisible());
}

void LiquidSwitch::nextCheckState()
{
    QCheckBox::nextCheckState();
    syncTarget(isVisible());
}

void LiquidSwitch::showEvent(QShowEvent *event)
{
    QCheckBox::showEvent(event);
    if (!m_driver->isRunning())
        syncTarget(false);
}

void LiquidSwitch::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_press.target = 1.0;
        m_driver->kick();
    }
    QCheckBox::mousePressEvent(event);
}

void LiquidSwitch::mouseReleaseEvent(QMouseEvent *event)
{
    m_press.target = 0.0;
    m_driver->kick();
    QCheckBox::mouseReleaseEvent(event);
}

void LiquidSwitch::leaveEvent(QEvent *event)
{
    m_press.target = 0.0;
    m_driver->kick();
    QCheckBox::leaveEvent(event);
}

void LiquidSwitch::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    const QRectF track = QRectF(rect()).adjusted(3.0, 2.0, -3.0, -2.0);
    const double R = track.height() / 2.0;
    const double pos = m_pos.x;
    const double on = clamp01(pos);
    const double speed = std::abs(m_pos.v);
    const int W = std::max(1, qRound(width() * dpr)), H = std::max(1, qRound(height() * dpr));

    // 轨道：开 = 系统绿，关 = 半透明灰；顶部一点内凹阴影
    QImage trackImg(W, H, QImage::Format_ARGB32_Premultiplied);
    trackImg.fill(Qt::transparent);
    trackImg.setDevicePixelRatio(dpr);
    {
        QPainter tp(&trackImg);
        tp.setRenderHint(QPainter::Antialiasing);
        const QPainterPath tpath = roundedPath(track, R);
        tp.fillPath(tpath, mix(t.switchOff, t.green, on));
        QLinearGradient inner(track.topLeft(), track.bottomLeft());
        inner.setColorAt(0.0, rgba(0, 0, 0, t.dark ? 0.20 : 0.07));
        inner.setColorAt(0.45, rgba(0, 0, 0, 0.0));
        tp.fillPath(tpath, inner);
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (!isEnabled())
        p.setOpacity(0.45);
    p.drawImage(QPointF(0, 0), trackImg);

    // 旋钮：静止是实心白胶囊；按住/拨动时“抬起”——变大、变成透明玻璃透镜把轨道放大，
    // 沿速度方向拉长；冲过头撞到尽头时横向压扁、纵向鼓起
    const double press = std::clamp(m_press.x, -0.3, 1.3);
    const double lift = clamp01(speed / 3.0 + std::max(0.0, press) * 0.95);
    const double restW = 34.0, restH = track.height() - 4.0;
    const double over = std::max(0.0, pos - 1.0) + std::max(0.0, -pos);
    double kw = restW + 8.0 * lift + std::min(10.0, speed * 1.8) - over * 22.0;
    double kh = restH + 5.0 * lift + over * 6.0 - std::min(3.0, speed * 0.45);
    kw = std::max(restW * 0.6, kw);
    kh = std::min(track.height() + 2.0, kh);
    const double travel = track.width() - 4.0 - restW;
    const double cx = track.left() + 2.0 + restW / 2.0 + travel * pos;
    QRectF knob(cx - kw / 2.0, track.center().y() - kh / 2.0, kw, kh);
    const double minL = track.left() + (lift > 0.5 ? -2.0 : 2.0), maxR = track.right() - (lift > 0.5 ? -2.0 : 2.0);
    if (knob.left() < minL)
        knob.moveLeft(minL);
    if (knob.right() > maxR)
        knob.moveRight(maxR);
    const double kr = kh / 2.0;

    if (lift < 0.99) {
        p.save();
        p.setOpacity(p.opacity() * (1.0 - lift));
        // 旋钮尺寸随速度连续变化：投影按静止尺寸缓存一张，再缩放到当前尺寸
        qreal pad = 0;
        const QSizeF restSize(restW, restH);
        const QImage sh = LiquidLens::shadow(restSize, restH / 2.0, 2.5, QColor(0, 0, 0, 60), dpr, &pad);
        const double sx = knob.width() / restSize.width(), sy = knob.height() / restSize.height();
        p.drawImage(QRectF(knob.left() - pad * sx, knob.top() - pad * sy + 1.5, (restSize.width() + 2 * pad) * sx,
                           (restSize.height() + 2 * pad) * sy),
                    sh);
        p.fillPath(roundedPath(knob, kr), QColor(255, 255, 255));
        p.restore();
    }
    if (lift > 0.01) {
        // 透镜的采样源：开关身后的真实画面 + 轨道（完全不透明，透镜边缘不会采到“空”）
        QImage composed(W, H, QImage::Format_ARGB32_Premultiplied);
        composed.setDevicePixelRatio(dpr);
        {
            QPainter cp(&composed);
            const LiquidLens::Source bg = glassBackdropFor(this);
            if (!bg.isNull()) {
                QBrush brush(bg.image);
                brush.setTransform(QTransform::fromScale(1.0 / bg.pxPerLogical, 1.0 / bg.pxPerLogical)
                                   * QTransform::fromTranslate(bg.origin.x(), bg.origin.y()));
                cp.fillRect(QRectF(rect()), brush);
            } else {
                cp.fillRect(QRectF(rect()), QColor(128, 128, 128));
            }
            cp.fillRect(QRectF(rect()), glassUnderTintFor(this));
            cp.drawImage(QPointF(0, 0), trackImg);
        }
        LiquidLens::Source src;
        src.image = composed;
        src.pxPerLogical = dpr;
        src.origin = -knob.topLeft();
        LiquidLens::Style st;
        st.radius = kr;
        st.bevel = kh * 0.38;
        st.refraction = 7.0;
        st.magnify = 1.0 + 0.32 * lift;
        st.dispersion = 0.16;
        st.tint = rgba(255, 255, 255, 0.10);
        st.milk = 0.03;
        st.specular = 1.0;
        st.fresnel = 0.22;
        st.edgeShade = 0.05;
        p.save();
        p.setOpacity(p.opacity() * lift);
        p.drawImage(knob.topLeft(), LiquidLens::render(src, knob.size(), st, dpr));
        p.restore();
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassSlider：iOS 液态玻璃滑块
// ═════════════════════════════════════════════════════════════════════════════
namespace {
constexpr double kSliderKnobW = 38.0;
constexpr double kSliderKnobH = 24.0;
constexpr double kSliderTrackH = 8.0;
constexpr double kSliderRubber = 10.0; // 拖过端点的橡皮筋最多伸出这么远（逻辑 px）
} // namespace

GlassSlider::GlassSlider(QWidget *parent)
    : QWidget(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(40);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

void GlassSlider::setRange(int minimum, int maximum)
{
    m_min = std::min(minimum, maximum);
    m_max = std::max(minimum, maximum);
    m_value = std::clamp(m_value, m_min, m_max);
    m_x.snap(xForValue(m_value));
    update();
}

void GlassSlider::setValue(int value)
{
    value = std::clamp(value, m_min, m_max);
    m_value = value;
    if (isVisible() && !m_dragging) {
        m_x.target = xForValue(value);
        m_driver->kick();
    } else if (!m_dragging) {
        m_x.snap(xForValue(value));
    }
    update();
}

QRectF GlassSlider::trackRect() const
{
    const double inset = kPad;
    return QRectF(inset, height() / 2.0 - kSliderTrackH / 2.0, std::max(1.0, width() - 2.0 * inset), kSliderTrackH);
}

double GlassSlider::xForValue(double v) const
{
    const QRectF t = trackRect();
    const double span = std::max(1, m_max - m_min);
    return t.left() + (v - m_min) / span * t.width();
}

int GlassSlider::valueForX(double x) const
{
    const QRectF t = trackRect();
    const double f = std::clamp((x - t.left()) / std::max(1.0, t.width()), 0.0, 1.0);
    return int(std::lround(m_min + f * (m_max - m_min)));
}

void GlassSlider::setFromUser(int v, bool commit)
{
    v = std::clamp(v, m_min, m_max);
    const bool changed = v != m_value;
    m_value = v;
    if (!m_dragging) {
        m_x.target = xForValue(v);
        m_driver->kick();
    }
    if (changed)
        emit valueChanged(v);
    if (commit)
        emit released(v);
    update();
}

void GlassSlider::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    m_x.snap(xForValue(m_value));
}

bool GlassSlider::tick(double dt)
{
    bool moving = m_x.step(dt);
    moving |= m_over.step(dt);
    moving |= m_lift.step(dt);
    moving |= m_hover.step(dt);
    update();
    return moving;
}

void GlassSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !isEnabled())
        return;
    m_keyFocus = false; // 鼠标操作：不画焦点环
    const double x = event->position().x();
    const double knobX = m_x.x + m_over.x;
    m_dragging = true;
    m_lift.target = 1.0; // 按住：旋钮抬起成透镜
    if (std::abs(x - knobX) <= kSliderKnobW / 2.0 + 4.0) {
        m_grab = x - m_x.x; // 按在旋钮上：保持相对位置拖动
    } else {
        m_grab = 0.0; // 点在轨道上：旋钮滑到这里，继续按住就接着拖
        m_x.target = std::clamp(x, trackRect().left(), trackRect().right());
        setFromUser(valueForX(x), false);
    }
    m_driver->kick();
}

void GlassSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging || !(event->buttons() & Qt::LeftButton))
        return;
    const QRectF t = trackRect();
    const double want = event->position().x() - m_grab;
    // 拖过两端：橡皮筋阻尼（越拉越拉不动，最多伸出 kSliderRubber），值停在端点
    const double c = kSliderRubber;
    const auto rubber = [c](double d) { return c * (1.0 - 1.0 / (d / c + 1.0)); };
    double over = 0.0;
    if (want < t.left())
        over = -rubber(t.left() - want);
    else if (want > t.right())
        over = rubber(want - t.right());
    m_x.target = std::clamp(want, t.left(), t.right());
    m_over.target = over;
    setFromUser(valueForX(want), false);
    m_driver->kick();
}

void GlassSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_dragging)
        return;
    m_dragging = false;
    m_over.target = 0.0; // 弹回端点
    m_lift.target = 0.0;
    m_x.target = xForValue(m_value);
    m_driver->kick();
    emit released(m_value);
}

void GlassSlider::keyPressEvent(QKeyEvent *event)
{
    const int step = std::max(1, (m_max - m_min) / 100);
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Down:
        setFromUser(m_value - step, true);
        break;
    case Qt::Key_Right:
    case Qt::Key_Up:
        setFromUser(m_value + step, true);
        break;
    case Qt::Key_PageDown:
        setFromUser(m_value - 10 * step, true);
        break;
    case Qt::Key_PageUp:
        setFromUser(m_value + 10 * step, true);
        break;
    case Qt::Key_Home:
        setFromUser(m_min, true);
        break;
    case Qt::Key_End:
        setFromUser(m_max, true);
        break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }
    m_keyFocus = true; // 用键盘操作了：显示焦点环
    // 键盘调值时旋钮也轻轻一跳，给个手感
    m_lift.v += 3.0;
    m_driver->kick();
}

void GlassSlider::focusInEvent(QFocusEvent *event)
{
    const Qt::FocusReason r = event->reason();
    m_keyFocus = r == Qt::TabFocusReason || r == Qt::BacktabFocusReason || r == Qt::ShortcutFocusReason;
    update();
    QWidget::focusInEvent(event);
}

void GlassSlider::focusOutEvent(QFocusEvent *event)
{
    m_keyFocus = false;
    update();
    QWidget::focusOutEvent(event);
}

void GlassSlider::wheelEvent(QWheelEvent *event)
{
    event->ignore(); // 滚轮不改值：交给外层，避免路过时误调
}

void GlassSlider::enterEvent(QEnterEvent *event)
{
    m_hover.target = 1.0;
    m_driver->kick();
    QWidget::enterEvent(event);
}

void GlassSlider::leaveEvent(QEvent *event)
{
    m_hover.target = 0.0;
    m_driver->kick();
    QWidget::leaveEvent(event);
}

void GlassSlider::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange) {
        setCursor(isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::changeEvent(event);
}

void GlassSlider::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    const int W = std::max(1, qRound(width() * dpr)), H = std::max(1, qRound(height() * dpr));
    const QRectF track = trackRect(); // 旋钮中心的行程
    // 画出来的轨道比行程两端各长半个旋钮（iOS：轨道铺满整行，旋钮在端点时正好盖住轨道末端），
    // 两端因此与行里的文字左右对齐
    const QRectF bar = track.adjusted(-kSliderKnobW / 2.0, 0.0, kSliderKnobW / 2.0, 0.0);
    const double over = m_over.x;
    const double cx = m_x.x + over;
    const double fillTo = std::clamp(cx, bar.left(), bar.right());

    // 轨道：左段强调色、右段半透明灰；拖过端点时轨道末端跟着鼓一点
    QImage trackImg(W, H, QImage::Format_ARGB32_Premultiplied);
    trackImg.fill(Qt::transparent);
    trackImg.setDevicePixelRatio(dpr);
    {
        QPainter tp(&trackImg);
        tp.setRenderHint(QPainter::Antialiasing);
        const QRectF full = bar.adjusted(std::min(0.0, over) * 0.5, 0.0, std::max(0.0, over) * 0.5, 0.0);
        const QPainterPath tpath = roundedPath(full, full.height() / 2.0);
        tp.fillPath(tpath, t.switchOff);
        QRectF left = full;
        left.setRight(std::max(full.left() + full.height(), fillTo));
        tp.fillPath(roundedPath(left, full.height() / 2.0), isEnabled() ? t.accent : t.textDisabled);
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (!isEnabled())
        p.setOpacity(0.45);
    p.drawImage(QPointF(0, 0), trackImg);

    // 旋钮：静止是白色胶囊；按住时抬起——变大、变成透明玻璃透镜把轨道放大，沿速度方向拉长；
    // 拖过端点时横向压扁、纵向鼓起
    const double lift = clamp01(m_lift.x);
    const double speed = std::abs(m_x.v) / 600.0;
    const double squash = std::min(1.0, std::abs(over) / kSliderRubber);
    double kw = kSliderKnobW + 10.0 * lift + std::min(10.0, speed * 6.0) - squash * 10.0 + 1.5 * clamp01(m_hover.x);
    double kh = kSliderKnobH + 6.0 * lift - std::min(3.0, speed * 1.5) + squash * 3.0;
    kw = std::max(kSliderKnobW * 0.6, kw);
    kh = std::min(double(height()) - 2.0, kh);
    const QRectF knob(cx - kw / 2.0, height() / 2.0 - kh / 2.0, kw, kh);
    const double kr = kh / 2.0;

    if (lift < 0.99) {
        p.save();
        p.setOpacity(p.opacity() * (1.0 - lift));
        qreal pad = 0;
        const QSizeF restSize(kSliderKnobW, kSliderKnobH);
        const QImage sh = LiquidLens::shadow(restSize, kSliderKnobH / 2.0, 2.5, QColor(0, 0, 0, 64), dpr, &pad);
        const double sx = knob.width() / restSize.width(), sy = knob.height() / restSize.height();
        p.drawImage(QRectF(knob.left() - pad * sx, knob.top() - pad * sy + 1.5, (restSize.width() + 2 * pad) * sx,
                           (restSize.height() + 2 * pad) * sy),
                    sh);
        p.fillPath(roundedPath(knob, kr), QColor(255, 255, 255));
        p.restore();
    }
    if (lift > 0.01) {
        // 透镜的采样源：滑块身后的真实画面 + 轨道（完全不透明，透镜边缘不会采到“空”）
        QImage composed(W, H, QImage::Format_ARGB32_Premultiplied);
        composed.setDevicePixelRatio(dpr);
        {
            QPainter cp(&composed);
            const LiquidLens::Source bg = glassBackdropFor(this);
            if (!bg.isNull()) {
                QBrush brush(bg.image);
                brush.setTransform(QTransform::fromScale(1.0 / bg.pxPerLogical, 1.0 / bg.pxPerLogical)
                                   * QTransform::fromTranslate(bg.origin.x(), bg.origin.y()));
                cp.fillRect(QRectF(rect()), brush);
            } else {
                cp.fillRect(QRectF(rect()), t.dark ? QColor(48, 50, 56) : QColor(236, 237, 240));
            }
            cp.fillRect(QRectF(rect()), glassUnderTintFor(this));
            cp.drawImage(QPointF(0, 0), trackImg);
        }
        LiquidLens::Source src;
        src.image = composed;
        src.pxPerLogical = dpr;
        src.origin = -knob.topLeft();
        LiquidLens::Style st;
        st.radius = kr;
        st.bevel = kh * 0.38;
        st.refraction = 7.0;
        st.magnify = 1.0 + 0.36 * lift;
        st.dispersion = 0.16;
        st.tint = rgba(255, 255, 255, 0.10);
        st.milk = 0.03;
        st.specular = 1.0;
        st.fresnel = 0.22;
        st.edgeShade = 0.05;
        p.save();
        p.setOpacity(p.opacity() * lift);
        qreal pad = 0;
        const QImage sh = LiquidLens::shadow(knob.size(), kr, 4.0, QColor(0, 0, 0, t.dark ? 70 : 40), dpr, &pad);
        p.drawImage(knob.topLeft() - QPointF(pad, pad - 2.5), sh);
        p.drawImage(knob.topLeft(), LiquidLens::render(src, knob.size(), st, dpr));
        p.restore();
    }
    if (m_keyFocus && hasFocus()) {
        p.setPen(QPen(withAlpha(t.fieldFocus, 0.35), 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(roundedPath(knob.adjusted(-3.0, -3.0, 3.0, 3.0), kr + 3.0));
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassButton：玻璃胶囊（Primary = 有色玻璃）
// ═════════════════════════════════════════════════════════════════════════════
GlassButton::GlassButton(const QString &text, Kind kind, QWidget *parent)
    : QPushButton(text, parent)
    , m_kind(kind)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setAutoDefault(false);
    setAttribute(Qt::WA_Hover);
    m_driver = new SpringDriver(this, [this](double dt) {
        bool moving = m_press.step(dt);
        moving |= m_hover.step(dt);
        if (m_busy) {
            m_spin = std::fmod(m_spin + dt * 500.0, 360.0);
            moving = true;
        }
        update();
        return moving;
    });
}

void GlassButton::setKind(Kind kind)
{
    m_kind = kind;
    updateGeometry();
    update();
}

void GlassButton::setGlyph(GlassGlyph glyph)
{
    m_glyph = std::move(glyph);
    updateGeometry();
    update();
}

void GlassButton::setColorOverride(const QColor &color)
{
    m_override = color;
    update();
}

void GlassButton::setBusy(bool busy)
{
    m_busy = busy;
    if (busy)
        m_driver->kick();
    update();
}

QFont GlassButton::labelFont() const
{
    QFont f = font();
    f.setPixelSize(13);
    f.setWeight(m_kind == Primary ? QFont::DemiBold : QFont::Medium);
    return f;
}

QSize GlassButton::sizeHint() const
{
    const QFontMetrics fm(labelFont());
    int w = fm.horizontalAdvance(text()) + 34;
    if (m_glyph)
        w += 20;
    return QSize(std::max(w, 64), 34);
}

void GlassButton::enterEvent(QEnterEvent *event)
{
    m_hover.target = 1.0;
    m_driver->kick();
    QPushButton::enterEvent(event);
}

void GlassButton::leaveEvent(QEvent *event)
{
    m_hover.target = 0.0;
    m_driver->kick();
    QPushButton::leaveEvent(event);
}

void GlassButton::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_press.target = 1.0;
        m_driver->kick();
    }
    QPushButton::mousePressEvent(event);
}

void GlassButton::mouseReleaseEvent(QMouseEvent *event)
{
    m_press.target = 0.0;
    m_press.v -= 7.0; // 松手额外一推：鼓起越过原尺寸再回弹
    m_driver->kick();
    QPushButton::mouseReleaseEvent(event);
}

void GlassButton::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::EnabledChange) {
        setCursor(isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (!isEnabled())
            m_hover.snap(0.0);
        update();
    }
    QPushButton::changeEvent(event);
}

void GlassButton::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool enabled = isEnabled();
    const double press = m_press.x;
    const double hov = enabled ? std::clamp(m_hover.x, 0.0, 1.2) : 0.0;
    const double lift = clamp01(press);
    const double s = 1.0 - 0.05 * press; // press 回弹到负值 → s>1 鼓起
    const double wob = std::clamp(m_press.v / 70.0, -0.04, 0.04);
    const QPointF c = QRectF(rect()).center();
    p.translate(c);
    p.scale(s * (1.0 + wob), s * (1.0 - wob));
    p.translate(-c);

    const QRectF body = QRectF(rect()).adjusted(2, 2, -2, -2);
    QColor tint, textColor, glyphColor;
    if (m_kind == Primary) {
        const QColor base = m_override.isValid() ? m_override : t.accent;
        tint = enabled ? withAlpha(mix(base, QColor(Qt::white), 0.08 * clamp01(hov)), 0.92)
                       : withAlpha(t.controlTint, t.controlTint.alphaF() * 0.6);
        textColor = enabled ? QColor(Qt::white) : t.textDisabled;
        glyphColor = textColor;
    } else {
        tint = withAlpha(t.controlTint, t.controlTint.alphaF() * (enabled ? 1.0 : 0.55)
                                            + (t.dark ? 0.06 : 0.12) * clamp01(hov));
        switch (m_kind) {
        case Danger:
            textColor = t.red;
            break;
        case Success:
            textColor = t.green;
            break;
        default:
            textColor = m_override.isValid() ? m_override : t.text;
            break;
        }
        glyphColor = (m_kind == Ghost && !m_override.isValid()) ? t.accent : textColor;
        if (!enabled)
            textColor = glyphColor = t.textDisabled;
    }
    if (enabled)
        drawCapsuleShadow(p, body, t, dpr, 1.0 - 0.6 * lift);
    LiquidLens::Style st = capsuleStyle(t, body, this, enabled, hov, lift, tint);
    if (m_kind == Primary)
        st.tintRimFade = 0.18;
    p.drawImage(body.topLeft(), m_lens.render(this, body, st));

    const QFont f = labelFont();
    p.setFont(f);
    const QFontMetrics fm(f);
    const int tw = fm.horizontalAdvance(text());
    const bool hasGlyph = bool(m_glyph) || m_busy;
    const double gw = hasGlyph ? 14.0 : 0.0, gap = hasGlyph ? 6.0 : 0.0;
    double x = body.center().x() - (gw + gap + tw) / 2.0;
    if (hasGlyph) {
        const QRectF gr(x, body.center().y() - gw / 2.0, gw, gw);
        if (m_busy) {
            p.save();
            p.translate(gr.center());
            p.rotate(m_spin);
            p.setPen(QPen(glyphColor, 1.8, Qt::SolidLine, Qt::RoundCap));
            p.setBrush(Qt::NoBrush);
            p.drawArc(QRectF(-gw * 0.42, -gw * 0.42, gw * 0.84, gw * 0.84), 0, 270 * 16);
            p.restore();
        } else {
            m_glyph(p, gr, glyphColor);
        }
        x += gw + gap;
    }
    p.setPen(textColor);
    p.drawText(QRectF(x, body.top(), tw + 4, body.height()), Qt::AlignVCenter | Qt::AlignLeft, text());
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassCloseButton：圆形玻璃（悬停变红色玻璃）
// ═════════════════════════════════════════════════════════════════════════════
GlassCloseButton::GlassCloseButton(QWidget *parent)
    : QAbstractButton(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    setFixedSize(30, 30);
    setToolTip(TR("关闭"));
    m_driver = new SpringDriver(this, [this](double dt) {
        bool moving = m_hover.step(dt);
        moving |= m_press.step(dt);
        update();
        return moving;
    });
}

void GlassCloseButton::enterEvent(QEnterEvent *event)
{
    m_hover.target = 1.0;
    m_driver->kick();
    QAbstractButton::enterEvent(event);
}

void GlassCloseButton::leaveEvent(QEvent *event)
{
    m_hover.target = 0.0;
    m_driver->kick();
    QAbstractButton::leaveEvent(event);
}

void GlassCloseButton::mousePressEvent(QMouseEvent *event)
{
    m_press.target = 1.0;
    m_driver->kick();
    QAbstractButton::mousePressEvent(event);
}

void GlassCloseButton::mouseReleaseEvent(QMouseEvent *event)
{
    m_press.target = 0.0;
    m_driver->kick();
    QAbstractButton::mouseReleaseEvent(event);
}

void GlassCloseButton::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double h = std::clamp(m_hover.x, -0.2, 1.3);
    const double s = 1.0 - 0.10 * m_press.x;
    const QPointF c = QRectF(rect()).center();
    p.translate(c);
    p.scale(s, s);
    p.translate(-c);
    const QRectF body = QRectF(rect()).adjusted(2, 2, -2, -2);
    LiquidLens::Style st;
    st.radius = body.width() / 2.0;
    st.bevel = 8.0;
    st.refraction = 6.0;
    st.magnify = 1.0 + 0.06 * clamp01(m_press.x);
    st.dispersion = 0.14;
    st.underTint = glassUnderTintFor(this);
    st.tint = mix(withAlpha(t.controlTint, t.controlTint.alphaF() * 0.85), withAlpha(t.red, 0.92), clamp01(h));
    st.tintRimFade = 0.25;
    st.milk = 0.0;
    st.specular = t.specular;
    st.fresnel = 0.10;
    st.edgeShade = t.dark ? 0.12 : 0.05;
    p.drawImage(body.topLeft(), m_lens.render(this, body, st));
    p.translate(c);
    p.rotate(90.0 * h); // 悬停时 × 转一圈并带弹簧晃动
    p.setPen(QPen(mix(t.textSecondary, QColor(Qt::white), clamp01(h)), 1.6, Qt::SolidLine, Qt::RoundCap));
    const double k = 3.9;
    p.drawLine(QPointF(-k, -k), QPointF(k, k));
    p.drawLine(QPointF(-k, k), QPointF(k, -k));
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassCombo：macOS 弹出按钮（玻璃胶囊 + 上下双箭头）+ 实时玻璃弹层
// ═════════════════════════════════════════════════════════════════════════════
GlassCombo::GlassCombo(QWidget *parent)
    : QComboBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover);
    QAbstractItemView *v = view();
    v->setObjectName(QStringLiteral("glassPopup"));
    v->setFrameShape(QFrame::NoFrame);
    v->viewport()->setAutoFillBackground(false);
    setItemDelegate(new GlassPopupDelegate(this));
    // 弹层：无边框 + 半透明分层窗口（圆角外透明），去掉系统方形投影；背景画成玻璃
    QWidget *container = v->window();
    container->setWindowFlag(Qt::FramelessWindowHint, true);
    container->setWindowFlag(Qt::NoDropShadowWindowHint, true);
    container->setAttribute(Qt::WA_TranslucentBackground);
    container->installEventFilter(this);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

GlassCombo::~GlassCombo()
{
    detachPopup();
}

QSize GlassCombo::sizeHint() const
{
    return QSize(QComboBox::sizeHint().width(), 34);
}

bool GlassCombo::tick(double dt)
{
    bool moving = m_hover.step(dt);
    moving |= m_press.step(dt);
    if (m_popup) {
        const bool a = m_popY.step(dt);
        const bool b = m_popOpacity.step(dt);
        m_popup->move(m_popBase + QPoint(0, qRound(m_popY.x)));
        m_popup->setWindowOpacity(clamp01(m_popOpacity.value));
        if (a)
            m_popup->update(); // 弹层在动：玻璃里的景按桌面坐标对齐，需要跟着重画
        moving = moving || a || b;
    }
    update();
    return moving;
}

void GlassCombo::enterEvent(QEnterEvent *event)
{
    m_hover.target = 1.0;
    m_driver->kick();
    QComboBox::enterEvent(event);
}

void GlassCombo::leaveEvent(QEvent *event)
{
    m_hover.target = 0.0;
    m_press.target = 0.0;
    m_driver->kick();
    QComboBox::leaveEvent(event);
}

void GlassCombo::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_press.target = 1.0;
        m_driver->kick();
    }
    QComboBox::mousePressEvent(event);
}

void GlassCombo::mouseReleaseEvent(QMouseEvent *event)
{
    m_press.target = 0.0;
    m_driver->kick();
    QComboBox::mouseReleaseEvent(event);
}

void GlassCombo::paintEvent(QPaintEvent *)
{
    const GlassTheme &t = glassThemeOf(this);
    const qreal dpr = devicePixelRatioF();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const bool enabled = isEnabled();
    const double hov = enabled ? clamp01(m_hover.x) : 0.0;
    const bool open = bool(m_popup);
    const double lift = clamp01(m_press.x);
    const double s = 1.0 - 0.035 * m_press.x;
    const QPointF c = QRectF(rect()).center();
    p.translate(c);
    p.scale(s, s);
    p.translate(-c);
    const QRectF body = QRectF(rect()).adjusted(2, 2, -2, -2);
    const QColor tint = withAlpha(t.controlTint, t.controlTint.alphaF() * (enabled ? 1.0 : 0.55)
                                                     + (t.dark ? 0.06 : 0.12) * std::max(hov, open ? 1.0 : 0.0));
    if (enabled)
        drawCapsuleShadow(p, body, t, dpr, 1.0 - 0.6 * lift);
    const LiquidLens::Style st = capsuleStyle(t, body, this, enabled, hov, lift, tint);
    p.drawImage(body.topLeft(), m_lens.render(this, body, st));

    QFont f = font();
    f.setPixelSize(13);
    p.setFont(f);
    p.setPen(enabled ? t.text : t.textDisabled);
    QRectF textRect = body.adjusted(13, 0, -30, 0);
    // 当前项带图标（如语言前的旗帜）：画在文字前
    const QIcon icon = itemIcon(currentIndex());
    if (!icon.isNull()) {
        const QSize is = iconSize();
        icon.paint(&p, QRect(qRound(textRect.left()), qRound(body.center().y() - is.height() / 2.0), is.width(), is.height()),
                   Qt::AlignCenter, enabled ? QIcon::Normal : QIcon::Disabled);
        textRect.setLeft(textRect.left() + is.width() + 8.0);
    }
    p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
               QFontMetrics(f).elidedText(currentText(), Qt::ElideRight, int(textRect.width())));

    // macOS 弹出按钮的上下双箭头；展开时两只箭头往外弹开一点
    const double spread = 3.4 + (open ? 0.8 : 0.0) + 0.6 * lift;
    p.setPen(QPen(enabled ? mix(t.textSecondary, t.text, std::max(hov, open ? 1.0 : 0.0)) : t.textDisabled, 1.5,
                  Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const QPointF o(body.right() - 15.0, body.center().y());
    QPainterPath up;
    up.moveTo(o + QPointF(-3.4, -spread + 2.2));
    up.lineTo(o + QPointF(0.0, -spread - 1.2));
    up.lineTo(o + QPointF(3.4, -spread + 2.2));
    QPainterPath down;
    down.moveTo(o + QPointF(-3.4, spread - 2.2));
    down.lineTo(o + QPointF(0.0, spread + 1.2));
    down.lineTo(o + QPointF(3.4, spread - 2.2));
    p.drawPath(up);
    p.drawPath(down);
}

// 弹层背景画成玻璃：身后 = 所在玻璃窗此刻的样子（含窗口内容），随窗口实时更新
bool GlassCombo::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == view()->window()) {
        const QEvent::Type type = event->type();
        if (type == QEvent::Polish || type == QEvent::StyleChange || type == QEvent::Show)
            stripPopupEffect();
    }
    if (event->type() == QEvent::Paint && watched == view()->window()) {
        auto *c = static_cast<QWidget *>(watched);
        const GlassTheme &t = glassThemeOf(this);
        const qreal dpr = c->devicePixelRatioF();
        QPainter p(c);
        p.setRenderHint(QPainter::Antialiasing);
        LiquidLens::Source src;
        if (m_popupBackdrop.isValid()) {
            const LiveCapture::Frame &f = m_popupBackdrop.frame();
            const QRect cr = GlassBackdrop::windowRectPhys(c);
            src.image = f.frost;
            src.pxPerLogical = f.scale * dpr;
            src.origin = QPointF((f.regionPhys.x() - cr.x()) / dpr, (f.regionPhys.y() - cr.y()) / dpr);
        }
        LiquidLens::Style st;
        st.radius = 12.0;
        st.bevel = 12.0;
        st.refraction = 9.0;
        st.dispersion = 0.12;
        st.tint = src.isNull() ? (t.dark ? QColor(32, 34, 40, 248) : QColor(248, 249, 251, 248)) : t.popupTint;
        st.tintRimFade = 0.3;
        st.milk = t.dark ? 0.0 : 0.04;
        st.specular = t.specular;
        st.fresnel = 0.08;
        st.edgeShade = t.dark ? 0.14 : 0.07;
        p.drawImage(QPointF(0, 0), LiquidLens::render(src, QSizeF(c->size()), st, dpr));
        // 吞掉这次绘制：弹层容器自己的 paintEvent 会按样式铺一块不透明的菜单底（PE_PanelMenu）
        // 再描一圈方框，把玻璃整个盖住。条目列表是子控件，照常在玻璃上自绘
        return true;
    }
    return QComboBox::eventFilter(watched, event);
}

// Windows 11 样式（qmodernwindowsstyle）在 polish 时给下拉弹层容器挂一个
// QGraphicsDropShadowEffect（向右下偏 3px 的黑影）。我们的弹层是整窗画的圆角玻璃，
// 那道影子只会从圆角外的透明处露出来——就是弹层四角的“黑边”。样式每次（重新）polish
// 都会再挂一个，所以在 Polish / StyleChange / Show 时统一摘掉
void GlassCombo::stripPopupEffect()
{
    QWidget *container = view()->window();
    if (container && container != this && container->graphicsEffect())
        container->setGraphicsEffect(nullptr);
}

void GlassCombo::refreshPopupBackdrop()
{
    if (!m_popup || !m_popupOwner || !m_popup->isVisible())
        return;
    const qreal dpr = m_popup->devicePixelRatioF();
    const int pad = qRound(24 * dpr);
    const QRect region = GlassBackdrop::windowRectPhys(m_popup).adjusted(-pad, -pad, pad, pad);
    m_popupBackdrop.setFrame(m_popupOwner->frameForOverlay(region, kPopupFrostSigma * dpr));
    m_popup->update();
}

void GlassCombo::detachPopup()
{
    if (m_popupConn)
        disconnect(m_popupConn);
    m_popupConn = QMetaObject::Connection();
    if (m_popupOwner && m_popup)
        m_popupOwner->removeOverlay(m_popup);
    if (m_popup)
        m_popup->setWindowOpacity(1.0);
    m_popup = nullptr;
    m_popupOwner = nullptr;
}

// Qt 对半透明弹层的大列表定位不稳（按全列表高度估算常翻到上方怪异位置），
// 统一强制锚定在下拉框正下方、限高 380px 内部滚动；然后果冻下落入场
void GlassCombo::showPopup()
{
    detachPopup();
    GlassDialog *dlg = glassDialogOf(this);
    QWidget *container = view()->window();
    const QPoint topLeft = mapToGlobal(QPoint(0, height() + 2));
    if (dlg)
        dlg->addOverlay(container); // 先登记：实时模式下它上屏前就已对捕获不可见
    QComboBox::showPopup();
    stripPopupEffect(); // 样式挂的投影效果会在圆角外露出黑角（见 stripPopupEffect）
    const int w = std::max({container->width(), width(), m_popupMinWidth});

    // 高度：先按“整行 × 条目数 + 边距”估一个，再在事件循环里用真实排版底边校正——
    // 估大了会留一行空白，估小了会让视口比内容矮一点、鼠标扫到下面几项就自动微滚
    int rowH = view()->sizeHintForRow(0);
    if (rowH <= 0)
        rowH = 30;
    const int chrome = std::max(0, container->height() - view()->viewport()->height());
    const int estimate = rowH * count() + chrome;
    int avail = 600;
    if (QScreen *scr = screen()) {
        const QRect ag = scr->availableGeometry();
        avail = std::max(rowH + chrome, ag.bottom() - topLeft.y() - 8);
    }
    int h = estimate;
    if (estimate > avail) {
        const int rows = (std::min(avail, 380) - chrome) / rowH;
        h = chrome + std::max(1, rows) * rowH;
    }
    container->setGeometry(QRect(topLeft, QSize(w, h)));

    QPointer<QWidget> guard(container);
    QTimer::singleShot(0, container, [this, guard, w, avail] {
        if (!guard)
            return;
        QAbstractItemView *v = view();
        const int n = v->model()->rowCount();
        if (n <= 0)
            return;
        const QRect last = v->visualRect(v->model()->index(n - 1, 0));
        if (last.height() <= 0)
            return;
        const int chromeNow = std::max(0, guard->height() - v->viewport()->height());
        const int need = last.bottom() + 1 + chromeNow;
        if (need > 0 && need <= avail && need != guard->height()) {
            guard->resize(w, need);
            if (m_popupOwner)
                m_popupOwner->overlayMoved();
            refreshPopupBackdrop();
        }
    });
    // 展开时高亮锁定为当前项，不随上次鼠标悬停位置漂移
    const QModelIndex idx = model()->index(currentIndex(), 0);
    view()->setCurrentIndex(idx);
    view()->selectionModel()->clearSelection();
    view()->selectionModel()->select(idx, QItemSelectionModel::Select);
    view()->scrollTo(idx, QAbstractItemView::EnsureVisible);

    m_popup = container;
    m_popupOwner = dlg;
    m_popBase = topLeft;
    if (dlg) {
        dlg->overlayMoved();
        m_popupConn = connect(dlg, &GlassDialog::glassUpdated, this, [this] { refreshPopupBackdrop(); });
    }
    refreshPopupBackdrop();
    m_popY.snap(-10.0);
    m_popY.target = 0.0;
    m_popOpacity.start(0.0, 1.0, 0.13);
    container->setWindowOpacity(0.0);
    container->move(m_popBase + QPoint(0, -10));
    m_press.target = 0.0;
    m_driver->kick();
}

void GlassCombo::hidePopup()
{
    QComboBox::hidePopup();
    detachPopup();
    m_driver->kick();
}

// ═════════════════════════════════════════════════════════════════════════════
// GlassLineEdit
// ═════════════════════════════════════════════════════════════════════════════
GlassLineEdit::GlassLineEdit(QWidget *parent)
    : QLineEdit(parent)
{
    m_driver = new SpringDriver(this, [this](double dt) {
        const bool moving = m_focus.step(dt);
        update();
        return moving;
    });
}

void GlassLineEdit::focusInEvent(QFocusEvent *event)
{
    QLineEdit::focusInEvent(event);
    m_focus.target = 1.0;
    m_driver->kick();
}

void GlassLineEdit::focusOutEvent(QFocusEvent *event)
{
    QLineEdit::focusOutEvent(event);
    m_focus.target = 0.0;
    m_driver->kick();
}

void GlassLineEdit::paintEvent(QPaintEvent *event)
{
    QLineEdit::paintEvent(event);
    const double f = m_focus.x;
    if (f < 0.01)
        return;
    // 聚焦光环：从框内弹出到框外一圈（弹簧越过终点时光环再外扩一点）
    const GlassTheme &t = glassThemeOf(this);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double grow = std::clamp(1.0 - f, -0.6, 1.0) * 3.0;
    const QRectF r = QRectF(rect()).adjusted(1.0 + grow, 1.0 + grow, -1.0 - grow, -1.0 - grow);
    p.setPen(QPen(withAlpha(t.fieldFocus, 0.34 * clamp01(f)), 2.4));
    p.setBrush(Qt::NoBrush);
    p.drawPath(roundedPath(r, 9.5));
}
