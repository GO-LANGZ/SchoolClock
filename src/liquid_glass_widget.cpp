#include "liquid_glass_widget.h"

#include <QPainter>
#include <QPainterPath>
#include <QSvgRenderer>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <vector>

#include "liquid_lens.h"

// ─────────────────────────────────────────────────────────────────────────────
// 拖动按钮的液态玻璃，与设置界面共用 LiquidLens（Apple Liquid Glass 光学模型）：
// 圆弧斜面向内折射（凸透镜放大身后）+ RGB 色散 + 左上/右下双弧高光 + 贴边菲涅尔。
// 用户定稿的尺寸与观感参数保留：30px 本体、圆角 10、放大 1.15、高光 1.0；
// 斜面/折射按新光学模型折算到同等观感量级（原模型斜面极薄，高光像描边）
// ─────────────────────────────────────────────────────────────────────────────
namespace {
constexpr qreal kFrost      = 0.5;   // 磨砂
constexpr qreal kSpecular   = 1.0;   // 高光
constexpr int   kRadiusPx   = 10;    // 圆角（逻辑像素）
constexpr qreal kMagnify    = 1.15;  // 放大

constexpr qreal kShadowOffsetY  = 2.0;   // 投影下偏（逻辑 px）
constexpr qreal kShadowSoftness = 3.2;   // 投影软化（逻辑 px）
constexpr qreal kShadowOpacity  = 0.30;  // 投影最大不透明度
constexpr int   kShadowPad      = 12;    // 投影外扩（逻辑 px）：必须等于拖动窗的 kGlassMargin
} // namespace

LiquidGlassWidget::LiquidGlassWidget(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

// —— 手感 ——————————————————————————————————————————————————————————————
void LiquidGlassWidget::setHovered(bool on)
{
    if (on && !m_hovered && !m_pressed)
        m_squash.v += 1.4; // 指针进来：鼓起的同时轻轻一颤
    m_hovered = on;
    if (!m_pressed)
        m_scale.target = on ? 1.06 : 1.0;
    m_driver->kick();
}

void LiquidGlassWidget::setPressed(bool on)
{
    if (on == m_pressed)
        return;
    m_pressed = on;
    if (on) {
        m_scale.target = 0.84;  // 按下：缩小
        m_scale.v -= 1.6;
        m_squash.target = 0.12; // 同时横向压扁（像手指按住一块果冻）
        m_squash.v += 1.5;
        m_lift.target = 1.0;    // 抬起成放大镜
    } else {
        m_scale.target = m_hovered ? 1.06 : 1.0;
        m_scale.v += 3.6;       // 松手：一推越过原尺寸……
        m_squash.target = 0.0;
        m_squash.v -= 2.6;      // ……先弹成竖高，再横竖交替晃三四下才停
        m_lift.target = 0.0;
    }
    m_driver->kick();
}

void LiquidGlassWidget::tap()
{
    m_scale.v -= 3.4;
    m_squash.v += 2.8;
    m_lift.v += 4.0;
    m_driver->kick();
}

void LiquidGlassWidget::dragVelocity(const QPointF &v)
{
    // 速度 → 沿运动方向的拉长量（上限 0.30）；方向保留符号，用于“落后于指针”的偏移
    m_jx.target = std::clamp(v.x() / 2200.0, -0.30, 0.30);
    m_jy.target = std::clamp(v.y() / 2200.0, -0.30, 0.30);
    m_velClock.restart();
    m_driver->kick();
}

void LiquidGlassWidget::endDrag()
{
    m_jx.target = 0.0;
    m_jy.target = 0.0;
    m_driver->kick();
}

bool LiquidGlassWidget::tick(double dt)
{
    // 拖着不动（一段时间没有新速度）：形变目标归零，果冻自己晃回来
    if (m_velClock.isValid() && m_velClock.elapsed() > 70) {
        m_jx.target = 0.0;
        m_jy.target = 0.0;
    }
    bool moving = m_scale.step(dt);
    moving |= m_squash.step(dt);
    moving |= m_lift.step(dt);
    moving |= m_jx.step(dt);
    moving |= m_jy.step(dt);
    rebuild();
    return moving;
}

void LiquidGlassWidget::setCornerRadius(int logicalPx)
{
    m_radiusPx = qMax(0, logicalPx);
    rebuild();
}

// ── 可分离高斯模糊（镜像边界，避免边缘被当成透明晕开）────────────────────────
QImage LiquidGlassWidget::gaussianBlur(const QImage &src, qreal sigma)
{
    if (sigma < 0.5)
        return src;
    const int rad = qMax(1, int(std::ceil(sigma * 3)));
    std::vector<qreal> w(2 * rad + 1);
    qreal sum = 0;
    for (int i = -rad; i <= rad; ++i) {
        const qreal v = std::exp(-(i * i) / (2 * sigma * sigma));
        w[i + rad] = v;
        sum += v;
    }
    for (auto &v : w)
        v /= sum;

    const int W = src.width(), H = src.height();
    QImage tmp(W, H, QImage::Format_ARGB32);
    QImage out(W, H, QImage::Format_ARGB32);
    auto mirror = [](int i, int n) {
        if (i < 0) i = -i - 1;
        if (i >= n) i = 2 * n - i - 1;
        return qBound(0, i, n - 1);
    };
    for (int y = 0; y < H; ++y) {
        const QRgb *s = reinterpret_cast<const QRgb *>(src.constScanLine(y));
        QRgb *d = reinterpret_cast<QRgb *>(tmp.scanLine(y));
        for (int x = 0; x < W; ++x) {
            qreal a = 0, rr = 0, gg = 0, bb = 0;
            for (int k = -rad; k <= rad; ++k) {
                const QRgb p = s[mirror(x + k, W)];
                const qreal wt = w[k + rad];
                a += qAlpha(p) * wt;
                rr += qRed(p) * wt;
                gg += qGreen(p) * wt;
                bb += qBlue(p) * wt;
            }
            d[x] = qRgba(int(rr), int(gg), int(bb), int(a));
        }
    }
    for (int y = 0; y < H; ++y) {
        QRgb *d = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < W; ++x) {
            qreal a = 0, rr = 0, gg = 0, bb = 0;
            for (int k = -rad; k <= rad; ++k) {
                const QRgb p = reinterpret_cast<const QRgb *>(tmp.constScanLine(mirror(y + k, H)))[x];
                const qreal wt = w[k + rad];
                a += qAlpha(p) * wt;
                rr += qRed(p) * wt;
                gg += qGreen(p) * wt;
                bb += qBlue(p) * wt;
            }
            d[x] = qRgba(int(rr), int(gg), int(bb), int(a));
        }
    }
    return out;
}

void LiquidGlassWidget::setBackground(const QImage &screenArea)
{
    if (screenArea.isNull() || screenArea.width() < 8 || screenArea.height() < 8)
        return;
    m_raw = screenArea.convertToFormat(QImage::Format_ARGB32);
    m_hasBackground = true;
    m_shift = QPointF();
    // 模糊只在这里跑一次；拖动平移采样时直接复用（m_blurBase）
    const qreal dpr = devicePixelRatioF();
    const qreal body = (qMin(width(), height()) - 2 * kShadowPad) * dpr;
    m_blurBase = gaussianBlur(m_raw, body * kFrost * 0.07);
    rebuild();
}

// 拖动中的背景平移：只换采样原点，不抓屏不模糊
void LiquidGlassWidget::setBackgroundShift(const QPointF &physicalPx)
{
    const qreal dpr = devicePixelRatioF();
    const int pad = qRound(kShadowPad * dpr);
    const int W = qMax(4, qRound(width() * dpr) - 2 * pad);
    const int H = qMax(4, qRound(height() * dpr) - 2 * pad);
    // 钳在抓屏余量内：越界就停在边缘（宁可不跟，也不出镜像糊条）
    const qreal maxX = qMax(0, (m_raw.width() - W) / 2 - 1);
    const qreal maxY = qMax(0, (m_raw.height() - H) / 2 - 1);
    const QPointF c(qBound(-maxX, physicalPx.x(), maxX), qBound(-maxY, physicalPx.y(), maxY));
    if (qFuzzyCompare(c.x() + 1, m_shift.x() + 1) && qFuzzyCompare(c.y() + 1, m_shift.y() + 1))
        return;
    m_shift = c;
    rebuild();
}

void LiquidGlassWidget::rebuild()
{
    // 本体几何：静止 30px 方块，按弹簧形变——整体缩放 × 挤压（横宽竖扁 ⇄ 竖高横窄，近似体积守恒）
    // × 沿运动方向拉长、横向收窄，并落后于运动方向（拖着一团果冻走）。上限不超出投影留白太多
    const QSizeF rest(qMax(4.0, width() - 2.0 * kShadowPad), qMax(4.0, height() - 2.0 * kShadowPad));
    const double s = std::clamp(m_scale.x, 0.72, 1.28);
    const double q = std::clamp(m_squash.x, -0.18, 0.18);
    const double ax = std::abs(m_jx.x), ay = std::abs(m_jy.x);
    const double sx = std::clamp(s * (1.0 + q) * (1.0 + ax * 0.85 - ay * 0.35), 0.62, 1.42);
    const double sy = std::clamp(s * (1.0 - q) * (1.0 + ay * 0.85 - ax * 0.35), 0.62, 1.42);
    const QSizeF body(rest.width() * sx, rest.height() * sy);
    const QPointF center(width() / 2.0 - m_jx.x * 6.0, height() / 2.0 - m_jy.x * 6.0);
    m_bodyRect = QRectF(center.x() - body.width() / 2.0, center.y() - body.height() / 2.0, body.width(), body.height());

    if (!m_hasBackground || m_raw.isNull() || width() < 4 || height() < 4) {
        update();
        return;
    }

    const qreal dpr = devicePixelRatioF();
    const int OW = qMax(8, qRound(width() * dpr));
    const int OH = qMax(8, qRound(height() * dpr));
    m_pad = qRound(kShadowPad * dpr);
    const int W = qRound(body.width() * dpr), H = qRound(body.height() * dpr);
    if (m_blurBase.isNull() || m_blurBase.size() != m_raw.size())
        m_blurBase = gaussianBlur(m_raw, qRound(rest.width() * dpr) * kFrost * 0.07);

    // 抓图中心 = 控件中心；本体偏移 / 拖动平移都只改采样原点
    const double rawCx = m_blurBase.width() / 2.0 + m_shift.x() + (center.x() - width() / 2.0) * dpr;
    const double rawCy = m_blurBase.height() / 2.0 + m_shift.y() + (center.y() - height() / 2.0) * dpr;
    LiquidLens::Source src;
    src.image = m_blurBase;
    src.pxPerLogical = dpr;
    src.origin = QPointF(-(rawCx - W / 2.0) / dpr, -(rawCy - H / 2.0) / dpr);

    const double lift = std::clamp(m_lift.x, 0.0, 1.3);
    LiquidLens::Style st;
    st.radius = (m_radiusPx >= 0 ? m_radiusPx : kRadiusPx) * std::min(sx, sy);
    st.bevel = body.height() * 0.32;
    st.refraction = rest.height() * 0.24 * (1.0 + 0.45 * lift);
    st.magnify = kMagnify + 0.10 * lift; // 按住：像放大镜一样把身后再放大一点
    st.dispersion = 0.16;
    st.tint = QColor(255, 255, 255, int(18 + 10 * std::clamp((s - 1.0) / 0.06, 0.0, 1.0))); // 悬停略亮
    st.tintRimFade = 0.5;
    st.milk = 0.05;
    st.specular = 1.05 * kSpecular * (1.0 + 0.25 * lift);
    st.backLight = 0.65;
    st.fresnel = 0.20 + 0.06 * lift;
    st.edgeShade = 0.07;
    const QImage glass = LiquidLens::render(src, body, st, dpr);

    QImage out(OW, OH, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);
    {
        QPainter p(&out);
        qreal pad = 0;
        // 抬起时投影更大更淡、离得更远：按钮“浮起来”
        const QImage sh = LiquidLens::shadow(body, st.radius, kShadowSoftness * (1.0 + 0.5 * lift),
                                             QColor(20, 26, 33, int(255 * kShadowOpacity * (1.0 - 0.15 * lift))), dpr,
                                             &pad);
        p.drawImage(m_bodyRect.topLeft() - QPointF(pad, pad - kShadowOffsetY * (1.0 + 0.8 * lift)), sh);
        p.drawImage(m_bodyRect.topLeft(), glass);
    }
    m_composed = out;
    update();
}

void LiquidGlassWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const qreal dpr = devicePixelRatioF();

    const QRectF body = m_bodyRect.isEmpty()
        ? QRectF(rect()).adjusted(kShadowPad, kShadowPad, -kShadowPad, -kShadowPad)
        : m_bodyRect;
    if (m_hasBackground && !m_composed.isNull()) {
        p.drawImage(QRectF(0, 0, width(), height()), m_composed);
    } else {
        const QRectF r = body.adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath glass;
        const qreal rad = (m_radiusPx >= 0 ? m_radiusPx : kRadiusPx);
        glass.addRoundedRect(r, rad, rad);
        p.fillPath(glass, QColor(0x2A, 0x30, 0x3C, 200));
    }

    // ── 图标：按背景亮度自适应黑白，QSvgRenderer 矢量光栅化（渲染器只解析一次）──
    // 图标随本体一起缩放 / 拉伸（果冻里的图案跟着变形）
    const int iconSize = qRound(std::max(body.width(), body.height()) * 0.80);
    const QRectF iconRect(body.center().x() - body.width() * 0.40, body.center().y() - body.height() * 0.40,
                          body.width() * 0.80, body.height() * 0.80);

    qreal luma = 128.0;
    if (m_hasBackground && !m_composed.isNull()) {
        const QRect crop(qRound(iconRect.left() * dpr), qRound(iconRect.top() * dpr),
                         qMax(1, qRound(iconRect.width() * dpr)), qMax(1, qRound(iconRect.height() * dpr)));
        const QImage region = m_composed.copy(crop.intersected(m_composed.rect()));
        qreal sum = 0;
        int n = 0;
        for (int y = 0; y < region.height(); y += 2) {
            const QRgb *ln = reinterpret_cast<const QRgb *>(region.constScanLine(y));
            for (int x = 0; x < region.width(); x += 2) {
                if (qAlpha(ln[x]) < 128) // 透明/投影区不计入
                    continue;
                sum += 0.299 * qRed(ln[x]) + 0.587 * qGreen(ln[x]) + 0.114 * qBlue(ln[x]);
                ++n;
            }
        }
        if (n > 8)
            luma = sum / n;
    }

    static QSvgRenderer svg(QStringLiteral(":/assets/move.svg"));
    const int phys = qMax(1, qRound(iconSize * dpr));
    QImage tinted(phys, phys, QImage::Format_ARGB32_Premultiplied);
    tinted.fill(Qt::transparent);
    {
        QPainter tp(&tinted);
        tp.setRenderHint(QPainter::Antialiasing);
        tp.setRenderHint(QPainter::SmoothPixmapTransform);
        if (svg.isValid())
            svg.render(&tp, QRectF(0, 0, phys, phys));
        tp.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tp.fillRect(QRectF(0, 0, phys, phys), luma > 140 ? QColor(0x1F, 0x29, 0x37) : QColor(0xFF, 0xFF, 0xFF));
    }
    p.drawImage(iconRect, tinted);
}
