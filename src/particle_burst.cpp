#include "particle_burst.h"

#include <QGuiApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QRadialGradient>
#include <QRandomGenerator>
#include <QScreen>
#include <QtMath>

#include <algorithm>

#include "logger.h"
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

constexpr float kPi = 3.14159265f;
constexpr int kFaintAlpha = 20;     // 低于它的淡像素（投影外缘、抗锯齿余晕）不化作粒子：炸开时整片淡出
constexpr float kSpread = 380.0f;   // 最远飘散距离（逻辑 px）
constexpr float kDragK = 3.6f;      // 飘散阻尼（1/秒）：约 0.65 秒走完九成
constexpr float kRipple = 0.14f;    // 炸开涟漪从起点扫过整块的时长
constexpr float kWave = 0.24f;      // 重组波从起点一侧推到另一侧的时长
constexpr float kFlightMin = 0.30f; // 每粒飞回用时
constexpr float kFlightMax = 0.42f;
constexpr int kMarginLogical = 400; // 覆盖窗比整块内容外扩（逻辑 px），再裁到屏幕内

inline float smooth01(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 蓄力：炸开前整块向中心微微一收（炸开时从收紧的位置冲出去）
inline float squeezeAt(float t)
{
    return 1.0f - 0.035f * smooth01(t / 0.10f);
}

// ── 查表：粒子数万、每帧逐粒求位置，不调用超越函数 ─────────────────────────────
struct Tables
{
    static constexpr int kExpN = 4096;
    static constexpr float kExpMax = 12.0f;
    static constexpr int kSinN = 4096;
    static constexpr int kEaseN = 2048;
    float ex[kExpN + 2];
    float sn[kSinN];
    float ease[kEaseN + 2];
    float easeD[kEaseN + 2];

    Tables()
    {
        for (int i = 0; i <= kExpN + 1; ++i)
            ex[i] = float(std::exp(-double(kExpMax) * i / kExpN));
        for (int i = 0; i < kSinN; ++i)
            sn[i] = float(std::sin(2.0 * M_PI * i / kSinN));
        // 飞回的缓动 cubic-bezier(0.62, 0, 0.18, 1.18)：先慢后快（被吸住、加速冲回），
        // 最后略微越过终点再回落（磁吸落位的那一下）
        const double x1 = 0.62, y1 = 0.0, x2 = 0.18, y2 = 1.18;
        const auto bx = [&](double s) { return 3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s; };
        const auto by = [&](double s) { return 3 * (1 - s) * (1 - s) * s * y1 + 3 * (1 - s) * s * s * y2 + s * s * s; };
        for (int i = 0; i <= kEaseN; ++i) {
            const double u = double(i) / kEaseN;
            double lo = 0.0, hi = 1.0, s = u;
            for (int it = 0; it < 48; ++it) {
                s = (lo + hi) / 2.0;
                (bx(s) < u ? lo : hi) = s;
            }
            ease[i] = float(by(s));
        }
        ease[kEaseN + 1] = ease[kEaseN];
        for (int i = 0; i <= kEaseN; ++i) {
            const int a = std::max(0, i - 1), b = std::min(kEaseN, i + 1);
            easeD[i] = (ease[b] - ease[a]) * kEaseN / float(b - a);
        }
        easeD[kEaseN + 1] = easeD[kEaseN];
    }

    float expNeg(float x) const
    {
        if (x <= 0.0f)
            return 1.0f;
        if (x >= kExpMax)
            return 0.0f;
        const float f = x * (kExpN / kExpMax);
        const int i = int(f);
        return ex[i] + (ex[i + 1] - ex[i]) * (f - float(i));
    }
    float sinT(float a) const
    {
        int i = int(std::floor(a * (kSinN / (2.0f * kPi)))) % kSinN;
        if (i < 0)
            i += kSinN;
        return sn[i];
    }
    float cosT(float a) const { return sinT(a + kPi * 0.5f); }
    float easeAt(float u, float *d) const
    {
        u = std::clamp(u, 0.0f, 1.0f);
        const float f = u * kEaseN;
        const int i = std::min(kEaseN - 1, int(f));
        const float w = f - float(i);
        *d = easeD[i] + (easeD[i + 1] - easeD[i]) * w;
        return ease[i] + (ease[i + 1] - ease[i]) * w;
    }
};

const Tables &tables()
{
    static const Tables t;
    return t;
}

inline int div255(int v) // v ∈ [0, 255·255]：四舍五入的 v / 255，不做除法
{
    v += 128;
    return (v + (v >> 8)) >> 8;
}

// ── 光栅化：亚像素位置的粒子按权重叠到预乘帧上 ────────────────────────────────
struct Canvas
{
    QRgb *bits;
    int stride; // 以像素计
    int w, h;
    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN; // 本帧画到的范围

    void touch(int x, int y)
    {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }

    // 普通叠加（src over dst）；颜色为预乘 0~255，cov 为该像素覆盖率 0~1
    void over(int x, int y, int r, int g, int b, int a, float cov)
    {
        if (unsigned(x) >= unsigned(w) || unsigned(y) >= unsigned(h) || cov <= 0.0f)
            return;
        const int c = std::min(256, int(cov * 256.0f + 0.5f));
        const int sa = (a * c) >> 8;
        if (sa <= 0)
            return;
        QRgb &d = bits[size_t(y) * size_t(stride) + size_t(x)];
        const int inv = 255 - sa;
        d = qRgba(std::min(255, ((r * c) >> 8) + div255(qRed(d) * inv)), std::min(255, ((g * c) >> 8) + div255(qGreen(d) * inv)),
                  std::min(255, ((b * c) >> 8) + div255(qBlue(d) * inv)), std::min(255, sa + div255(qAlpha(d) * inv)));
        touch(x, y);
    }

    // 一个格子的原像素（左上角整数位置、逐像素原样叠上去）
    void cell(int left, int top, const QRgb *px, int cs)
    {
        for (int j = 0; j < cs; ++j)
            for (int i = 0; i < cs; ++i)
                if (const QRgb c = px[j * cs + i])
                    over(left + i, top + j, qRed(c), qGreen(c), qBlue(c), qAlpha(c), 1.0f);
    }

    // 发光叠加（加法，保持预乘合法：颜色不超过 alpha）
    void plus(int x, int y, int r, int g, int b, int a, float cov)
    {
        if (unsigned(x) >= unsigned(w) || unsigned(y) >= unsigned(h) || cov <= 0.0f)
            return;
        const int c = std::min(256, int(cov * 256.0f + 0.5f));
        QRgb &d = bits[size_t(y) * size_t(stride) + size_t(x)];
        const int na = std::min(255, qAlpha(d) + ((a * c) >> 8));
        d = qRgba(std::min(na, qRed(d) + ((r * c) >> 8)), std::min(na, qGreen(d) + ((g * c) >> 8)),
                  std::min(na, qBlue(d) + ((b * c) >> 8)), na);
        touch(x, y);
    }

    // 亚像素点（双线性分到四个像素；落在像素中心时整粒落在一个像素上 = 原像素）
    void point(float x, float y, int r, int g, int b, int a, float weight)
    {
        const float fx = x - 0.5f, fy = y - 0.5f;
        const float flx = std::floor(fx), fly = std::floor(fy);
        const int ix = int(flx), iy = int(fly);
        const float ax = fx - flx, ay = fy - fly;
        over(ix, iy, r, g, b, a, (1.0f - ax) * (1.0f - ay) * weight);
        over(ix + 1, iy, r, g, b, a, ax * (1.0f - ay) * weight);
        over(ix, iy + 1, r, g, b, a, (1.0f - ax) * ay * weight);
        over(ix + 1, iy + 1, r, g, b, a, ax * ay * weight);
    }

    // 圆一点的大颗粒（帐篷核；总亮度随直径增长——飘散时的散景感）。glow = true 时用加法
    void blob(float x, float y, float size, int r, int g, int b, int a, float weight, bool glow)
    {
        const float rad = size * 0.5f + 0.5f;
        const int xa = int(std::floor(x - rad)), xb = int(std::ceil(x + rad));
        const int ya = int(std::floor(y - rad)), yb = int(std::ceil(y + rad));
        if (xb - xa > 12 || yb - ya > 12)
            return;
        float ws[13][13];
        float sum = 0.0f;
        for (int py = ya; py < yb; ++py) {
            for (int px = xa; px < xb; ++px) {
                const float dx = std::abs(px + 0.5f - x) / rad, dy = std::abs(py + 0.5f - y) / rad;
                const float wv = std::max(0.0f, 1.0f - dx) * std::max(0.0f, 1.0f - dy);
                ws[py - ya][px - xa] = wv;
                sum += wv;
            }
        }
        if (sum <= 1e-6f)
            return;
        const float total = (glow ? rad * rad * 1.6f : std::max(1.0f, size * size * 0.80f)) * weight;
        const float k = total / sum;
        for (int py = ya; py < yb; ++py) {
            for (int px = xa; px < xb; ++px) {
                const float cov = std::min(1.0f, ws[py - ya][px - xa] * k);
                if (glow)
                    plus(px, py, r, g, b, a, cov);
                else
                    over(px, py, r, g, b, a, cov);
            }
        }
    }
};

QRect logicalCover(const QRect &phys, qreal dpr)
{
    if (phys.isEmpty())
        return QRect();
    const int x0 = int(std::floor(phys.left() / dpr)) - 1, y0 = int(std::floor(phys.top() / dpr)) - 1;
    const int x1 = int(std::ceil((phys.right() + 1) / dpr)) + 1, y1 = int(std::ceil((phys.bottom() + 1) / dpr)) + 1;
    return QRect(QPoint(x0, y0), QPoint(x1, y1));
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// BurstField
// ═════════════════════════════════════════════════════════════════════════════
BurstField::BurstField(const QRect &area, qreal dpr, const Snapshot &source, const QPointF &origin, const Snapshot &target,
                       quint32 seed, bool lightBackdrop)
    : m_area(area)
    , m_dpr(dpr)
    , m_scale(float(dpr))
    , m_lightBackdrop(lightBackdrop)
    , m_seed(seed ? seed : QRandomGenerator::global()->generate())
{
    const int W = std::max(1, qRound(area.width() * dpr)), H = std::max(1, qRound(area.height() * dpr));
    // 帧按物理像素画（不带 devicePixelRatio：引擎里的 QPainter 一律用物理坐标），宿主按逻辑尺寸贴上去
    m_frame = QImage(W, H, QImage::Format_ARGB32_Premultiplied);
    m_frame.fill(Qt::transparent);
    m_origin = QPointF((origin.x() - area.x()) * dpr, (origin.y() - area.y()) * dpr);

    // 源按格子切（100% 缩放一个物理像素一格，≥125% 两个：粒子数与缩放无关）；格子里有一点不透明的就成一粒，
    // 记下格子原像素（静止时逐像素原样画）。整格都很淡的（投影外缘 / 余晕）留在“淡像素”层，炸开时整片淡出
    m_cell = dpr >= 1.24 ? 2 : 1;
    std::vector<Cell> src, dst;
    collectCells(source, src, m_srcPool, &m_srcFaint, &m_srcPos);
    m_dstImage = target.isNull() ? QImage()
                                 : target.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (!m_dstImage.isNull())
        m_dstPos = toLocal(target.topLeft);

    // 中心：源格子按不透明度加权的重心；颜色：平均色（起点那一圈柔光用它，亮一点）
    double cx = 0, cy = 0, wsum = 0, mr = 0, mg = 0, mb = 0;
    for (const Cell &p : src) {
        const double a = qAlpha(p.avg) / 255.0;
        cx += p.x * a;
        cy += p.y * a;
        wsum += a;
        mr += qRed(p.avg);
        mg += qGreen(p.avg);
        mb += qBlue(p.avg);
    }
    if (wsum > 0) {
        m_center = QPointF(cx / wsum, cy / wsum);
        const double n = double(src.size());
        const auto lift = [](double v) { return int(std::min(255.0, v + (255.0 - v) * 0.55)); };
        m_pulseColor = m_lightBackdrop ? qRgb(70, 130, 255) : qRgb(lift(mr / n), lift(mg / n), lift(mb / n));
    } else {
        m_center = QPointF(W / 2.0, H / 2.0);
        m_pulseColor = qRgb(255, 255, 255);
    }
    m_drift = m_center.y() < H / 2.0 ? 1.0f : -1.0f;

    // 粒子数 = 两边较多的一方；少的一方按扫描顺序均匀复用（复用出来的粒子炸开前不画，原画面不会变浓）
    {
        std::vector<QRgb> pool;
        QPointF pos;
        collectCells(target, dst, pool, nullptr, &pos);
    }
    const size_t Ns = src.size(), Nt = dst.size();
    const size_t N = std::max(Ns, Nt);
    if (Ns == 0) {
        m_arrived = kReassemble;
        return;
    }
    QRandomGenerator rng(m_seed);
    const auto rnd = [&rng] { return float(rng.generateDouble()); };
    float maxOrigin = 1.0f;
    for (const Cell &p : src)
        maxOrigin = std::max(maxOrigin, float(std::hypot(p.x - m_origin.x(), p.y - m_origin.y())));
    const float spread = kSpread * m_scale;
    const float margin = 6.0f * m_scale;
    const float swirlSign = m_origin.x() > m_center.x() ? -1.0f : 1.0f; // 整团星尘的旋向：背着起点转
    m_particles.resize(N);
    size_t prevSrc = size_t(-1);
    for (size_t k = 0; k < N; ++k) {
        const size_t si = size_t((unsigned long long)(k)*Ns / N);
        const Cell &s = src[si];
        Particle &p = m_particles[k];
        p.sx = s.x;
        p.sy = s.y;
        p.sc = s.avg;
        p.sCell = s.pool;
        p.primary = si != prevSrc;
        prevSrc = si;
        // 炸开时刻：涟漪从起点扫过整块
        const float dOrigin = float(std::hypot(s.x - m_origin.x(), s.y - m_origin.y()));
        p.release = kBurst + kRipple * (dOrigin / maxOrigin) + 0.02f * rnd();
        // 飘散方向：从中心向外（被起点轻轻推开一点），随机偏得多一些——四面八方炸开
        float vx = float(s.x - m_center.x()) + 0.25f * float(s.x - m_origin.x());
        float vy = float(s.y - m_center.y()) + 0.25f * float(s.y - m_origin.y());
        float len = std::hypot(vx, vy);
        if (len < 1e-3f) {
            const float a = rnd() * 2.0f * kPi;
            vx = std::cos(a);
            vy = std::sin(a);
            len = 1.0f;
        }
        vx /= len;
        vy /= len;
        const float jit = (rnd() - 0.5f) * 1.8f;
        const float cj = std::cos(jit), sj = std::sin(jit);
        const float ux = vx * cj - vy * sj, uy = vx * sj + vy * cj;
        // 飘到哪：中间密、外围疏；落点出了屏幕就镜像回屏幕里（贴着屏幕边也不会堆成一条线）
        // 大多数是细尘，少数是大一点的“散景”光点；越大的飞得越远（近处的看起来走得快：远近层次）
        const float z = rnd();
        p.hero = rnd() < 0.03f;
        p.size = std::max(1.0f, (1.15f + 1.6f * z * z) * m_scale * (p.hero ? 1.6f : 1.0f));
        const float dist = spread * (0.08f + 0.92f * std::pow(rnd(), 1.15f)) * (0.85f + 0.30f * z * z) * (p.hero ? 1.1f : 1.0f);
        float ex = s.x + ux * dist, ey = s.y + uy * dist;
        const auto mirror = [margin](float v, float hi) {
            for (int it = 0; it < 3; ++it) {
                if (v > hi - margin)
                    v = 2.0f * (hi - margin) - v;
                else if (v < margin)
                    v = 2.0f * margin - v;
            }
            return std::clamp(v, margin, std::max(margin, hi - margin));
        };
        ex = mirror(ex, float(W));
        ey = mirror(ey, float(H));
        // 飘散途中整团绕中心旋转，里圈转得快、外圈慢（星系那样）——转着转着自己就拉出旋臂。
        // 先把落点反转回去，转完正好到这里
        p.swirl = swirlSign * (0.55f + 0.45f * rnd()) * (1.35f - 0.75f * dist / spread);
        const float thEnd = p.swirl * (1.0f - std::exp(-0.9f * 0.85f));
        const float fEnd = 1.0f - std::exp(-kDragK * 0.85f);
        const float qx = ex - float(m_center.x()), qy = ey - float(m_center.y());
        const float cr = std::cos(-thEnd), sr = std::sin(-thEnd);
        const float rx = qx * cr - qy * sr + float(m_center.x()), ry = qx * sr + qy * cr + float(m_center.y());
        const float bx = float(m_center.x()) + (s.x - float(m_center.x())) * squeezeAt(1.0f);
        const float by = float(m_center.y()) + (s.y - float(m_center.y())) * squeezeAt(1.0f);
        p.dx = (rx - bx) / fEnd;
        p.dy = (ry - by) / fEnd;
        p.curve = (0.10f + 0.20f * rnd()) * (rnd() < 0.75f ? swirlSign : -swirlSign);
        p.phase = rnd() * 2.0f * kPi;
        p.flight = kFlightMin + (kFlightMax - kFlightMin) * rnd();
        p.tx = p.sx;
        p.ty = p.sy;
        p.tc = p.sc;
        p.tCell = 0;
        p.arrive = kReassemble;
    }
    assignTargets(target);
}

// 把一张画面切成格子：有一点不透明的格子成一粒（平均色 + 原像素进 pool），整格都很淡的进 faint 层
void BurstField::collectCells(const Snapshot &s, std::vector<Cell> &out, std::vector<QRgb> &pool, QImage *faint,
                              QPointF *pos) const
{
    out.clear();
    pool.clear();
    if (s.isNull())
        return;
    const QImage img = s.image.format() == QImage::Format_ARGB32_Premultiplied
                           ? s.image
                           : s.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QPointF off = toLocal(s.topLeft);
    *pos = off;
    if (faint) {
        *faint = QImage(img.size(), QImage::Format_ARGB32_Premultiplied);
        faint->fill(Qt::transparent);
    }
    const int cs = m_cell, W = img.width(), H = img.height();
    out.reserve(size_t(W) * size_t(H) / size_t(3 * cs * cs));
    QRgb px[4];
    for (int y0 = 0; y0 < H; y0 += cs) {
        for (int x0 = 0; x0 < W; x0 += cs) {
            int maxA = 0, sr = 0, sg = 0, sb = 0, sa = 0;
            for (int j = 0; j < cs; ++j) {
                for (int i = 0; i < cs; ++i) {
                    const int x = x0 + i, y = y0 + j;
                    const QRgb c = (x < W && y < H) ? reinterpret_cast<const QRgb *>(img.constScanLine(y))[x] : 0;
                    px[j * cs + i] = c;
                    maxA = std::max(maxA, qAlpha(c));
                    sr += qRed(c), sg += qGreen(c), sb += qBlue(c), sa += qAlpha(c);
                }
            }
            if (maxA >= kFaintAlpha) {
                const int n = cs * cs;
                out.push_back({float(off.x() + x0 + cs / 2.0), float(off.y() + y0 + cs / 2.0),
                               qRgba(sr / n, sg / n, sb / n, sa / n), quint32(pool.size())});
                pool.insert(pool.end(), px, px + n);
            } else if (maxA > 0 && faint) {
                for (int j = 0; j < cs; ++j)
                    for (int i = 0; i < cs; ++i)
                        if (x0 + i < W && y0 + j < H && px[j * cs + i])
                            faint->setPixel(x0 + i, y0 + j, px[j * cs + i]);
            }
        }
    }
}

// 窗口在屏幕上一律落在整物理像素上：两边各自取整再相减（非整数缩放时，直接乘出来会落在半个像素上，
// 第一帧 / 最后一帧就不再逐像素原样）
QPointF BurstField::toLocal(const QPoint &globalLogical) const
{
    return QPointF(qRound(globalLogical.x() * m_dpr) - qRound(m_area.x() * m_dpr),
                   qRound(globalLogical.y() * m_dpr) - qRound(m_area.y() * m_dpr));
}

void BurstField::retarget(const Snapshot &target)
{
    if (target.isNull())
        return;
    m_dstImage = target.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_dstPos = toLocal(target.topLeft);
    assignTargets(target);
}

// 目标按扫描顺序与粒子一一对应（两边都按行扫描，同一张画面就是原地对原地）；重组波从起点一侧推进
void BurstField::assignTargets(const Snapshot &target)
{
    std::vector<Cell> dst;
    QPointF pos;
    collectCells(target, dst, m_dstPool, nullptr, &pos);
    QRandomGenerator rng(m_seed ^ 0x9e3779b9u);
    const auto rnd = [&rng] { return float(rng.generateDouble()); };
    const size_t N = m_particles.size(), Nt = dst.size();
    float maxD = 1.0f;
    for (const Cell &d : dst)
        maxD = std::max(maxD, float(std::hypot(d.x - m_origin.x(), d.y - m_origin.y())));
    m_arrived = kReassemble;
    for (size_t k = 0; k < N; ++k) {
        Particle &p = m_particles[k];
        if (Nt > 0) {
            const Cell &d = dst[size_t((unsigned long long)(k)*Nt / N)];
            p.tx = d.x;
            p.ty = d.y;
            p.tc = d.avg;
            p.tCell = d.pool;
        } else {
            // 没有目标（目标是空画面）：原地淡出
            p.tx = p.sx;
            p.ty = p.sy;
            p.tc = 0;
            p.tCell = quint32(-1);
        }
        const float dO = float(std::hypot(p.tx - m_origin.x(), p.ty - m_origin.y()));
        p.arrive = kReassemble + kWave * (dO / maxD) + 0.03f * rnd();
        m_arrived = std::max(m_arrived, p.arrive + p.flight);
    }
}

// 光晕：深色桌面上是本色往白里提的光；浅色桌面上白光看不见，改用冷蓝色的光
template <typename C>
void BurstField::drawGlow(C &cv, float x, float y, QRgb color, float glow) const
{
    const int a = qAlpha(color);
    const float gl = glow * (a / 255.0f);
    const int ga = int(std::min(255.0f, (m_lightBackdrop ? 120.0f : 150.0f) * gl));
    if (ga <= 2)
        return;
    int gr, gg, gb;
    if (m_lightBackdrop) {
        gr = 70 * ga / 255, gg = 130 * ga / 255, gb = 255 * ga / 255;
    } else {
        const auto toward = [](int c, int al) { return std::min(al, c + (al - c) * 6 / 10); };
        const int ua = std::max(1, a);
        gr = toward(qRed(color) * ga / ua, ga), gg = toward(qGreen(color) * ga / ua, ga), gb = toward(qBlue(color) * ga / ua, ga);
    }
    cv.blob(x, y, 4.0f * m_scale, gr, gg, gb, ga, 0.5f, true);
}

void BurstField::step(float t)
{
    const Tables &T = tables();
    // 1) 擦掉上一帧画过的范围
    if (!m_drawn.isEmpty()) {
        const QRect r = m_drawn.intersected(m_frame.rect());
        for (int y = r.top(); y <= r.bottom(); ++y)
            std::memset(reinterpret_cast<QRgb *>(m_frame.scanLine(y)) + r.left(), 0, size_t(r.width()) * sizeof(QRgb));
    }
    Canvas cv{reinterpret_cast<QRgb *>(m_frame.bits()), int(m_frame.bytesPerLine() / 4), m_frame.width(), m_frame.height()};
    QRect drawn;
    const float cx = float(m_center.x()), cy = float(m_center.y());

    // 2) 收尾：粒子已全部归位，与目标原图交叉淡入；淡入完成后整帧就是目标原图（逐像素）
    const float fade = std::clamp((t - m_arrived) / kCrossfade, 0.0f, 1.0f);
    if (fade >= 1.0f && !m_dstImage.isNull()) {
        QPainter p(&m_frame);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        QImage img = m_dstImage;
        img.setDevicePixelRatio(1.0);
        p.drawImage(m_dstPos, img);
        drawn = QRect(m_dstPos.toPoint(), m_dstImage.size());
        m_dirty = m_drawn | drawn;
        m_drawn = drawn;
        return;
    }

    // 3) 源里的淡像素：炸开前原样（随蓄力一起收），炸开后 0.16 秒淡出
    const float squeezeNow = squeezeAt(t);
    if (!m_srcFaint.isNull()) {
        const float o = t < kBurst ? 1.0f : 1.0f - std::clamp((t - kBurst) / 0.16f, 0.0f, 1.0f);
        if (o > 0.004f) {
            QPainter p(&m_frame);
            p.setOpacity(o);
            p.setRenderHint(QPainter::SmoothPixmapTransform, squeezeNow < 0.9999f);
            p.translate(cx, cy);
            p.scale(squeezeNow, squeezeNow);
            p.translate(-cx, -cy);
            QImage img = m_srcFaint;
            img.setDevicePixelRatio(1.0);
            p.drawImage(m_srcPos, img);
            drawn |= p.transform().mapRect(QRectF(m_srcPos, QSizeF(img.size()))).toAlignedRect().adjusted(-1, -1, 1, 1);
        }
    }

    // 4) 粒子
    const float preGlow = 0.42f * smooth01((t - 0.03f) / (kBurst - 0.03f)); // 炸开前开始发亮（蓄力）
    const float fieldK = 1.0f / (140.0f * m_scale);                         // 流场的空间尺度：约 140 逻辑 px 一个起伏
    const int cs = m_cell;
    const float half = cs * 0.5f;
    // 光晕是一片柔光：粒子多（一像素一粒）时只给一半的粒子画、亮度加倍——看起来一样，开销减半
    const int glowStride = cs == 1 ? 2 : 1;
    const float glowGain = float(glowStride);
    int index = -1;
    for (const Particle &p : m_particles) {
        ++index;
        const bool glowTurn = index % glowStride == 0;
        float x, y, size = float(cs), glow = 0.0f, mixT = 0.0f, alphaMul = 1.0f;
        float trailX = 0.0f, trailY = 0.0f; // 拖尾：这一帧往回的位移（物理像素）
        if (t < p.release) {
            if (!p.primary)
                continue;
            // 还没炸开：格子的原像素（随蓄力一起向中心收；收紧前逐像素就是原样）
            const QRgb *px = &m_srcPool[p.sCell];
            if (squeezeNow >= 0.9999f) {
                cv.cell(int(std::lround(p.sx - half)), int(std::lround(p.sy - half)), px, cs);
            } else {
                for (int j = 0; j < cs; ++j)
                    for (int i = 0; i < cs; ++i)
                        if (const QRgb c = px[j * cs + i])
                            cv.point(cx + (p.sx - half + i + 0.5f - cx) * squeezeNow, cy + (p.sy - half + j + 0.5f - cy) * squeezeNow,
                                     qRed(c), qGreen(c), qBlue(c), qAlpha(c), 1.0f);
            }
            if (glowTurn && preGlow > 0.03f && qAlpha(p.sc) > 0) {
                const float gx = cx + (p.sx - cx) * squeezeNow, gy = cy + (p.sy - cy) * squeezeNow;
                drawGlow(cv, gx, gy, p.sc, preGlow * glowGain);
            }
            continue;
        } else {
            const float tau = t - p.release;
            const float sq = squeezeAt(p.release);
            const float bx = cx + (p.sx - cx) * sq, by = cy + (p.sy - cy) * sq;
            const float f = 1.0f - T.expNeg(kDragK * tau);
            const float jit = 2.2f * m_scale * std::min(1.0f, tau / 0.35f);
            // 流场：一片平滑起伏的“风”把相邻的粒子一起带偏——星尘聚成一缕缕，而不是均匀的雪花
            const float wx = (bx + p.dx * f) * fieldK, wy = (by + p.dy * f) * fieldK;
            const float warp = 42.0f * m_scale * smooth01(tau / 0.55f);
            const float flowX = T.sinT(1.30f * wy + 1.20f * t + 0.7f) + 0.6f * T.sinT(2.10f * wx - 1.80f * t + 2.1f);
            const float flowY = T.cosT(1.10f * wx - 1.40f * t + 0.3f) + 0.6f * T.cosT(1.90f * wy + 2.00f * t + 1.2f);
            const float qx = bx + p.dx * f + jit * T.sinT(p.phase + 7.3f * tau) + warp * flowX * 0.55f - cx;
            const float qy = by + p.dy * f + jit * T.sinT(1.7f * p.phase + 5.9f * tau + 1.3f) + warp * flowY * 0.55f
                             + m_drift * 14.0f * m_scale * tau - cy;
            // 整团绕中心缓缓旋转（越飘越转）
            const float th = p.swirl * (1.0f - T.expNeg(0.9f * tau));
            const float cs = T.cosT(th), sn = T.sinT(th);
            const float sx = cx + qx * cs - qy * sn, sy = cy + qx * sn + qy * cs;
            const float grow = std::min(1.0f, tau / 0.15f);
            size = cs + (std::max(float(cs), p.size) - cs) * grow;
            glow = std::max({0.10f * grow, 0.95f * T.expNeg(tau / 0.20f), preGlow * (1.0f - grow)});
            if (p.hero) // 主角光点：一直带着柔光，慢慢地闪
                glow = std::max(glow, grow * (0.30f + 0.22f * T.sinT(p.phase + 8.5f * tau)));
            alphaMul = 1.0f - 0.28f * grow * (0.5f + 0.5f * T.sinT(3.0f * p.phase + 12.5f * tau));
            x = sx;
            y = sy;
            // 刚炸开冲得最快：沿飞行方向拖一道尾（约一帧半的位移），像烟花炸开的光线
            const float burstV = std::hypot(p.dx, p.dy) * kDragK * T.expNeg(kDragK * tau) * 0.024f;
            if (burstV > 2.0f * m_scale) {
                const float dl = std::hypot(p.dx, p.dy);
                const float k = std::min(burstV, 26.0f * m_scale) / std::max(1e-3f, dl);
                const float cs2 = T.cosT(th), sn2 = T.sinT(th);
                trailX = -(p.dx * cs2 - p.dy * sn2) * k;
                trailY = -(p.dx * sn2 + p.dy * cs2) * k;
            }
            if (t >= p.arrive) {
                const float u = (t - p.arrive) / p.flight;
                if (u >= 1.0f) {
                    // 归位：目标格子的原像素逐个原样画上；落下的那一下闪一闪
                    if (p.tCell != quint32(-1))
                        cv.cell(int(std::lround(p.tx - half)), int(std::lround(p.ty - half)), &m_dstPool[p.tCell], cs);
                    const float g = 0.75f * T.expNeg((t - p.arrive - p.flight) / 0.11f);
                    if (glowTurn && g > 0.03f && qAlpha(p.tc) > 0)
                        drawGlow(cv, p.tx, p.ty, p.tc, g * glowGain);
                    continue;
                } else {
                    float de = 0.0f;
                    const float e = T.easeAt(u, &de);
                    const float ce = std::clamp(e, 0.0f, 1.0f);
                    const float ex = p.tx - sx, ey = p.ty - sy;
                    const float L = std::sqrt(ex * ex + ey * ey);
                    const float bend = p.curve * L * T.sinT(kPi * ce);
                    const float nx = L > 1e-3f ? -ey / L : 0.0f, ny = L > 1e-3f ? ex / L : 0.0f;
                    x = sx + ex * e + nx * bend;
                    y = sy + ey * e + ny * bend;
                    mixT = ce;
                    size += (cs - size) * ce;
                    alphaMul += (1.0f - alphaMul) * ce;
                    glow *= (1.0f - ce);
                    // 冲得快的时候拖一道短尾（约一帧的位移）
                    const float v = L * de / p.flight * 0.016f;
                    if (v > 2.5f && L > 1e-3f) {
                        const float k = std::min(v, 18.0f * m_scale) / L;
                        trailX = -ex * k;
                        trailY = -ey * k;
                    }
                }
            }
        }
        // 颜色：源色 → 目标色（预乘），乘闪烁
        int r, g, b, a;
        if (mixT <= 0.0f) {
            r = qRed(p.sc), g = qGreen(p.sc), b = qBlue(p.sc), a = qAlpha(p.sc);
        } else if (mixT >= 1.0f) {
            r = qRed(p.tc), g = qGreen(p.tc), b = qBlue(p.tc), a = qAlpha(p.tc);
        } else {
            const auto lerp = [mixT](int u, int v) { return int(u + (v - u) * mixT + 0.5f); };
            r = lerp(qRed(p.sc), qRed(p.tc));
            g = lerp(qGreen(p.sc), qGreen(p.tc));
            b = lerp(qBlue(p.sc), qBlue(p.tc));
            a = lerp(qAlpha(p.sc), qAlpha(p.tc));
        }
        if (a <= 0)
            continue;
        if (alphaMul < 0.999f) {
            const int m = int(alphaMul * 256.0f);
            r = (r * m) >> 8, g = (g * m) >> 8, b = (b * m) >> 8, a = (a * m) >> 8;
        }
        if (size <= 1.35f) {
            cv.point(x, y, r, g, b, a, 1.0f);
        } else {
            cv.blob(x, y, size, r, g, b, a, 1.0f, false);
        }
        if (trailX != 0.0f || trailY != 0.0f) {
            // 拖尾：越往后越淡；长的多画几个点，连成一道
            const float len = std::hypot(trailX, trailY);
            const int n = std::clamp(int(len / (1.6f * m_scale)), 2, 8);
            for (int i = 1; i <= n; ++i) {
                const float f = float(i) / n;
                cv.point(x + trailX * f, y + trailY * f, r, g, b, a, 0.55f * (1.0f - f) * (1.0f - f) + 0.04f);
            }
        }
        if (glow > 0.03f && (glowTurn || p.hero))
            drawGlow(cv, x, y, qRgba(r, g, b, a), p.hero ? glow : glow * glowGain);
    }

    // 5) 起点荡开的一圈柔光（炸开那一下）
    const float pu = (t - kBurst) / 0.42f;
    if (pu > 0.0f && pu < 1.0f) {
        const float e = 1.0f - (1.0f - pu) * (1.0f - pu) * (1.0f - pu);
        const float rad = (12.0f + 150.0f * e) * m_scale;
        const float wid = (10.0f + 22.0f * pu) * m_scale;
        const float al = 0.42f * (1.0f - pu) * (1.0f - pu);
        QPainter p(&m_frame);
        p.setRenderHint(QPainter::Antialiasing);
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        const float outer = rad + wid;
        QRadialGradient g(m_origin, outer);
        QColor c = QColor::fromRgb(m_pulseColor);
        const auto stop = [&](float at, float alpha) {
            QColor k = c;
            k.setAlphaF(std::clamp(alpha, 0.0f, 1.0f));
            g.setColorAt(std::clamp(at, 0.0f, 1.0f), k);
        };
        stop(0.0f, 0.0f);
        stop(std::max(0.0f, (rad - wid) / outer), 0.0f);
        stop(rad / outer, al);
        stop(1.0f, 0.0f);
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        const QRectF box(m_origin.x() - outer, m_origin.y() - outer, 2 * outer, 2 * outer);
        p.drawEllipse(box);
        drawn |= box.toAlignedRect().adjusted(-1, -1, 1, 1);
    }

    // 6) 交叉淡入目标原图
    if (fade > 0.0f && !m_dstImage.isNull()) {
        const QRect dr = QRect(m_dstPos.toPoint(), m_dstImage.size()).intersected(m_frame.rect());
        const int k = int(fade * 256.0f + 0.5f);
        for (int y = dr.top(); y <= dr.bottom(); ++y) {
            QRgb *d = reinterpret_cast<QRgb *>(m_frame.scanLine(y));
            const QRgb *s = reinterpret_cast<const QRgb *>(m_dstImage.constScanLine(y - int(m_dstPos.y())));
            const int sx0 = int(m_dstPos.x());
            for (int x = dr.left(); x <= dr.right(); ++x) {
                const QRgb a = d[x], b = s[x - sx0];
                const auto mix = [k](int u, int v) { return u + (((v - u) * k) >> 8); };
                d[x] = qRgba(mix(qRed(a), qRed(b)), mix(qGreen(a), qGreen(b)), mix(qBlue(a), qBlue(b)),
                             mix(qAlpha(a), qAlpha(b)));
            }
        }
        drawn |= dr;
    }

    if (cv.x1 >= cv.x0)
        drawn |= QRect(QPoint(cv.x0, cv.y0), QPoint(cv.x1, cv.y1));
    drawn = drawn.intersected(m_frame.rect());
    m_dirty = m_drawn | drawn;
    m_drawn = drawn;
}

// ═════════════════════════════════════════════════════════════════════════════
// ParticleBurst：覆盖窗宿主
// ═════════════════════════════════════════════════════════════════════════════
BurstField::Snapshot ParticleBurst::snapshot(const QList<QWidget *> &windows)
{
    BurstField::Snapshot s;
    QRect block;
    for (QWidget *w : windows) {
        if (w)
            block |= w->geometry();
    }
    if (block.isEmpty() || windows.isEmpty() || !windows.first())
        return s;
    const qreal dpr = windows.first()->devicePixelRatioF();
    QImage img(qCeil(block.width() * dpr), qCeil(block.height() * dpr), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    img.setDevicePixelRatio(dpr);
    {
        QPainter p(&img);
        for (QWidget *w : windows) {
            if (!w)
                continue;
            p.setOpacity(w->windowOpacity()); // 时钟文字窗平时就不是 100% 不透明
            p.drawPixmap(QPointF(w->x() - block.x(), w->y() - block.y()), w->grab());
        }
    }
    s.image = img;
    s.topLeft = block.topLeft();
    return s;
}

void ParticleBurst::run(Options options)
{
    QList<QWidget *> visible;
    for (QWidget *w : options.sources) {
        if (w && w->isVisible())
            visible.append(w);
    }
    if (visible.isEmpty()) {
        if (options.onReassembled)
            options.onReassembled();
        if (options.onFinished)
            options.onFinished();
        return;
    }
    options.sources = visible;
    auto *fx = new ParticleBurst(std::move(options));
#ifdef Q_OS_WIN
    // 源窗口对截图 / 录屏不可见（时钟常驻排除）：覆盖窗也一样，录屏里不会凭空冒出一团粒子
    for (QWidget *w : fx->m_options.sources) {
        DWORD affinity = WDA_NONE;
        if (w->internalWinId() && GetWindowDisplayAffinity(reinterpret_cast<HWND>(w->internalWinId()), &affinity)
            && affinity == WDA_EXCLUDEFROMCAPTURE) {
            SetWindowDisplayAffinity(reinterpret_cast<HWND>(fx->winId()), WDA_EXCLUDEFROMCAPTURE);
            break;
        }
    }
#endif
    fx->start();
}

ParticleBurst::ParticleBurst(Options options)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowTransparentForInput
                           | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus)
    , m_options(std::move(options))
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("SchoolClock"));

    const BurstField::Snapshot src = snapshot(m_options.sources);
    const BurstField::Snapshot dst = m_options.target ? m_options.target() : src;
    const qreal dpr = m_options.sources.first()->devicePixelRatioF();
    const auto rectOf = [dpr](const BurstField::Snapshot &s) {
        return s.isNull() ? QRect() : QRect(s.topLeft, QSize(qCeil(s.image.width() / dpr), qCeil(s.image.height() / dpr)));
    };
    const QRect block = rectOf(src) | rectOf(dst);
    QScreen *scr = QGuiApplication::screenAt(block.center());
    if (!scr)
        scr = m_options.sources.first()->screen();
    QRect area = block.adjusted(-kMarginLogical, -kMarginLogical, kMarginLogical, kMarginLogical);
    if (scr)
        area = area.intersected(scr->geometry());
    area |= block;
    setGeometry(area);
    m_field = new BurstField(area, dpr, src, QPointF(m_options.origin), dst, m_options.seed, m_options.lightBackdrop);

    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(15);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

ParticleBurst::~ParticleBurst()
{
    delete m_field;
}

void ParticleBurst::start()
{
    m_field->step(0.0f); // 第一帧 = 原画面逐像素原样
    show();
    repaint(); // 同步上屏：随后隐藏源窗口，画面无缝
    for (QWidget *w : m_options.sources)
        w->hide();
    m_clock.start();
    m_timer.start();
    // 兜底：无论如何 4 秒内收尾
    QTimer::singleShot(4000, this, [this] { finish(); });
}

void ParticleBurst::tick()
{
    const qint64 nowMs = m_clock.elapsed();
    if (m_frames++ > 0)
        m_worstGapMs = std::max(m_worstGapMs, nowMs - m_lastTickMs);
    m_lastTickMs = nowMs;
    const float t = nowMs / 1000.0f;
    if (!m_retargeted && t >= m_field->retargetTime()) {
        // 重组前取目标此刻的样子（播放途中时钟可能跳了秒）
        m_retargeted = true;
        m_field->retarget(m_options.target ? m_options.target() : snapshot(m_options.sources));
    }
    if (t >= m_field->endTime()) {
        // 最后一帧 = 目标原图：同步上屏，再交接
        m_field->step(m_field->endTime());
        repaint(logicalCover(m_field->dirtyRect(), devicePixelRatioF()));
        finish();
        return;
    }
    m_field->step(t);
    const QRect dirty = m_field->dirtyRect();
    if (!dirty.isEmpty())
        update(logicalCover(dirty, devicePixelRatioF()));
}

void ParticleBurst::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    const QImage &f = m_field->frame(); // 物理像素：按窗口的逻辑尺寸贴（与后备存储一一对应，不缩放）
    p.drawImage(QRectF(0, 0, width(), height()), f, QRectF(f.rect()));
}

void ParticleBurst::finish()
{
    if (m_finished)
        return;
    m_finished = true;
    m_timer.stop();
    Log::info("lite", QStringLiteral("particle burst: %1 particles, %2 frames in %3 s, worst frame gap %4 ms")
                          .arg(m_field->particleCount())
                          .arg(m_frames)
                          .arg(m_clock.elapsed() / 1000.0, 0, 'f', 2)
                          .arg(m_worstGapMs));
    // 覆盖窗此刻画的就是目标原图：先让目标窗口同步上屏，再撤下覆盖窗——交接那一刻逐像素不跳
    if (!m_reassembled) {
        m_reassembled = true;
        if (m_options.onReassembled)
            m_options.onReassembled();
    }
    hide();
    auto callback = std::move(m_options.onFinished);
    deleteLater();
    if (callback)
        callback();
}
