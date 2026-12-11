#include "liquid_lens.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <list>
#include <memory>
#include <utility>

#include "glass_backdrop.h"

namespace {

inline double clamp01(double v)
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

inline double sq(double v)
{
    return v * v;
}

inline double smoothstep(double e0, double e1, double x)
{
    if (e0 == e1)
        return x < e0 ? 0.0 : 1.0;
    const double t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

// 固定在像素坐标上的白噪声（−0.5~0.5）：磨砂颗粒每帧位置相同，不会闪
inline double grainAt(int x, int y)
{
    quint32 h = quint32(x) * 0x8da6b343u ^ quint32(y) * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return double(h & 0xFFFFu) / 65535.0 - 0.5;
}

QPainterPath roundedPath(const QRectF &r, qreal radius)
{
    QPainterPath p;
    const qreal rr = std::max<qreal>(0.0, std::min<qreal>(radius, std::min(r.width(), r.height()) / 2.0));
    p.addRoundedRect(r, rr, rr);
    return p;
}

// 圆角矩形 SDF：<0 内部，0 边界，>0 外部
inline double sdRoundBox(double px, double py, double bx, double by, double r)
{
    const double qx = std::abs(px) - bx + r;
    const double qy = std::abs(py) - by + r;
    return std::min(std::max(qx, qy), 0.0) + std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) - r;
}

// SDF 外向单位法线：圆角处沿径向，直边处沿轴向
inline void sdNormal(double px, double py, double bx, double by, double r, double &nx, double &ny)
{
    const double qx = std::abs(px) - bx + r;
    const double qy = std::abs(py) - by + r;
    double gx = 0.0, gy = 0.0;
    if (qx > 0.0 || qy > 0.0) {
        gx = std::max(qx, 0.0) * (px < 0 ? -1.0 : 1.0);
        gy = std::max(qy, 0.0) * (py < 0 ? -1.0 : 1.0);
    } else if (qx > qy) {
        gx = px < 0 ? -1.0 : 1.0;
    } else {
        gy = py < 0 ? -1.0 : 1.0;
    }
    const double len = std::hypot(gx, gy);
    if (len < 1e-9) {
        nx = ny = 0.0;
        return;
    }
    nx = gx / len;
    ny = gy / len;
}

// RGB32 / 预乘 ARGB 单通道双线性采样（0=R 1=G 2=B），越界钳位
inline double sampleChannel(const QImage &img, double x, double y, int ch)
{
    const int w = img.width(), h = img.height();
    x = std::clamp(x, 0.0, double(w - 1));
    y = std::clamp(y, 0.0, double(h - 1));
    const int x0 = int(x), y0 = int(y);
    const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    const double fx = x - x0, fy = y - y0;
    const QRgb *l0 = reinterpret_cast<const QRgb *>(img.constScanLine(y0));
    const QRgb *l1 = reinterpret_cast<const QRgb *>(img.constScanLine(y1));
    const int shift = 16 - 8 * ch;
    const auto c = [shift](QRgb p) { return double((p >> shift) & 0xFF); };
    const double top = c(l0[x0]) + (c(l0[x1]) - c(l0[x0])) * fx;
    const double bot = c(l1[x0]) + (c(l1[x1]) - c(l1[x0])) * fx;
    return top + (bot - top) * fy;
}

// ── 斜面几何表：边缘带内每个像素的外向法线、带内位置 t（内沿 0 → 边缘 1）与覆盖率 ──
struct BandPx
{
    quint16 x, y;
    float nx, ny, t, cov;
};

struct GeoMap
{
    int W = 0, H = 0;
    std::vector<BandPx> band;
};

struct MapKey
{
    int W, H, r4, b4;
    bool operator==(const MapKey &o) const { return W == o.W && H == o.H && r4 == o.r4 && b4 == o.b4; }
};

std::shared_ptr<GeoMap> buildMap(int W, int H, double r, double band)
{
    auto m = std::make_shared<GeoMap>();
    m->W = W;
    m->H = H;
    const double hx = W * 0.5, hy = H * 0.5;
    r = std::min(r, std::min(hx, hy));
    band = std::max(1.0, std::min(band, std::min(hx, hy)));
    const double aa = 0.75;
    const int edgeSpan = int(std::ceil(band + aa + 1.0));
    const double yCore = hy - std::max(r, band) - 1.0;
    m->band.reserve(size_t(2 * (W + H)) * size_t(edgeSpan));
    const auto eval = [&](int x, int y, double py) {
        const double px = x + 0.5 - hx;
        const double d = sdRoundBox(px, py, hx, hy, r);
        if (d > aa || -d > band)
            return;
        BandPx b;
        b.x = quint16(x);
        b.y = quint16(y);
        double nx = 0.0, ny = 0.0;
        sdNormal(px, py, hx, hy, r, nx, ny);
        b.nx = float(nx);
        b.ny = float(ny);
        b.t = float(clamp01(1.0 + d / band));
        b.cov = float(smoothstep(aa, -aa, d));
        m->band.push_back(b);
    };
    for (int y = 0; y < H; ++y) {
        const double py = y + 0.5 - hy;
        if (std::abs(py) < yCore) {
            // 直边区域的行：带只在左右两侧
            const int leftEnd = std::min(W, edgeSpan);
            for (int x = 0; x < leftEnd; ++x)
                eval(x, y, py);
            for (int x = std::max(leftEnd, W - edgeSpan); x < W; ++x)
                eval(x, y, py);
        } else {
            for (int x = 0; x < W; ++x)
                eval(x, y, py);
        }
    }
    return m;
}

std::shared_ptr<GeoMap> mapFor(int W, int H, double r, double band)
{
    static std::list<std::pair<MapKey, std::shared_ptr<GeoMap>>> cache;
    const MapKey key{W, H, int(std::lround(r * 4.0)), int(std::lround(band * 4.0))};
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        if (it->first == key) {
            cache.splice(cache.begin(), cache, it);
            return cache.front().second;
        }
    }
    cache.emplace_front(key, buildMap(W, H, r, band));
    if (cache.size() > 64)
        cache.pop_back();
    return cache.front().second;
}

} // namespace

namespace LiquidLens {

QImage render(const Source &src, const QSizeF &size, const Style &st, qreal dpr)
{
    const int W = std::max(1, qRound(size.width() * dpr));
    const int H = std::max(1, qRound(size.height() * dpr));
    QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);
    const QRectF local(0, 0, size.width(), size.height());
    const double radius = std::min<double>(st.radius, std::min(size.width(), size.height()) / 2.0);
    const QPainterPath path = roundedPath(local, radius);
    const QPointF c = local.center();
    const double m = std::max(0.2, double(st.magnify));
    const bool haveSrc = !src.image.isNull();
    const double k = src.pxPerLogical;

    // 1) 本体（内部区域）：身后画面当纹理笔刷（含放大），抗锯齿圆角填充一步完成；
    //    再依次叠托盘色、玻璃着色、乳白
    {
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (haveSrc) {
            // 纹理笔刷会按源图自身的 devicePixelRatio 再缩放一次，而且是作用在整个笔刷变换之后
            // （连平移也一起缩）。导航 / 开关传进来的合成底图带 DPR：125%/150% 缩放下透镜里
            // 出现缩小、错位且平铺的图标文字（“一点点小字”残影）。笔刷一律用 DPR=1 的同一份像素，
            // 变换完全由这里决定：1 源像素 = 1/k 逻辑像素（改 DPR 会复制一次像素，图很小）
            QImage tex = src.image;
            if (!qFuzzyCompare(tex.devicePixelRatio(), 1.0))
                tex.setDevicePixelRatio(1.0);
            QBrush brush(tex);
            brush.setTransform(QTransform::fromScale(1.0 / k, 1.0 / k)
                               * QTransform::fromTranslate(src.origin.x(), src.origin.y())
                               * QTransform::fromTranslate(-c.x(), -c.y())
                               * QTransform::fromScale(m, m)
                               * QTransform::fromTranslate(c.x(), c.y()));
            p.fillPath(path, brush);
        } else {
            p.fillPath(path, QColor(128, 128, 128, 255));
        }
        if (st.underTint.alpha() > 0)
            p.fillPath(path, st.underTint);
        if (st.tint.alpha() > 0)
            p.fillPath(path, st.tint);
        if (st.milk > 0.001)
            p.fillPath(path, QColor(255, 255, 255, int(std::lround(clamp01(st.milk) * 255))));
    }

    // 2) 斜面带：逐像素折射 + 色散 + 双弧高光 + 菲涅尔 + 弯月面
    const std::shared_ptr<GeoMap> map = mapFor(W, H, radius * dpr, st.bevel * dpr);
    QRgb *bits = reinterpret_cast<QRgb *>(out.bits());
    const int stride = int(out.bytesPerLine() / 4);
    const double inv = 1.0 / dpr;
    double lx = st.light.x(), ly = st.light.y();
    {
        const double ln = std::hypot(lx, ly);
        if (ln > 1e-9) {
            lx /= ln;
            ly /= ln;
        } else {
            lx = -0.66;
            ly = -0.75;
        }
    }
    const double uA = st.underTint.alphaF();
    const double uR = st.underTint.red(), uG = st.underTint.green(), uB = st.underTint.blue();
    const double tA = st.tint.alphaF();
    const double tR = st.tint.red(), tG = st.tint.green(), tB = st.tint.blue();
    const double milk = clamp01(st.milk);
    for (const BandPx &b : map->band) {
        const double t = b.t;
        double rgb[3];
        if (haveSrc) {
            const double lxp = (b.x + 0.5) * inv, lyp = (b.y + 0.5) * inv;
            // 四分之一圆截面的下垂量：越贴边越陡，偏折越猛
            const double sag = 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t));
            const double D = st.refraction * sag;
            const double bx = c.x() + (lxp - c.x()) / m;
            const double by = c.y() + (lyp - c.y()) / m;
            for (int ch = 0; ch < 3; ++ch) {
                const double Dc = D * (1.0 + st.dispersion * (ch - 1));
                const double sx = bx - b.nx * Dc; // 向内（−外法线）偏折 = 凸透镜放大
                const double sy = by - b.ny * Dc;
                rgb[ch] = sampleChannel(src.image, (sx - src.origin.x()) * k - 0.5,
                                        (sy - src.origin.y()) * k - 0.5, ch);
            }
        } else {
            rgb[0] = rgb[1] = rgb[2] = 128.0;
        }
        if (uA > 0.0) {
            rgb[0] += (uR - rgb[0]) * uA;
            rgb[1] += (uG - rgb[1]) * uA;
            rgb[2] += (uB - rgb[2]) * uA;
        }
        if (tA > 0.0) {
            const double ta = tA * (1.0 - st.tintRimFade * smoothstep(0.25, 1.0, t));
            rgb[0] += (tR - rgb[0]) * ta;
            rgb[1] += (tG - rgb[1]) * ta;
            rgb[2] += (tB - rgb[2]) * ta;
        }
        if (milk > 0.0) {
            for (double &v : rgb)
                v += (255.0 - v) * milk;
        }
        // 双弧高光：朝光一侧一段亮弧 + 对侧一段反射弧，沿轮廓按夹角衰减；
        // 弧心在边缘内侧（t≈0.84）一条细亮线，外加一圈柔光晕
        const double ndl = b.nx * lx + b.ny * ly;
        const double f1 = std::max(0.0, ndl), f2 = std::max(0.0, -ndl);
        const double arcs = f1 * f1 * f1 * f1 + st.backLight * f2 * f2 * f2 * f2;
        const double ridge = std::exp(-sq((t - 0.84) / 0.085));
        const double glow = std::exp(-sq((t - 0.62) / 0.24)) * 0.32;
        const double lift = clamp01(st.specular * arcs * (ridge + glow) + st.fresnel * t * t * t);
        const double shade = 1.0 - st.edgeShade * smoothstep(0.90, 1.0, t);
        const double cov = b.cov;
        int out3[3];
        for (int ch = 0; ch < 3; ++ch) {
            const double v = (rgb[ch] + (255.0 - rgb[ch]) * lift) * shade;
            out3[ch] = std::clamp(int(v * cov + 0.5), 0, 255);
        }
        const int a = std::clamp(int(cov * 255.0 + 0.5), 0, 255);
        bits[b.y * stride + b.x] = qRgba(std::min(out3[0], a), std::min(out3[1], a), std::min(out3[2], a), a);
    }
    return out;
}

QImage lightingOverlay(const QSizeF &size, const Style &st, qreal dpr)
{
    const int W = std::max(1, qRound(size.width() * dpr));
    const int H = std::max(1, qRound(size.height() * dpr));
    QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const double radius = std::min<double>(st.radius, std::min(size.width(), size.height()) / 2.0);
    const std::shared_ptr<GeoMap> map = mapFor(W, H, radius * dpr, st.bevel * dpr);
    double lx = st.light.x(), ly = st.light.y();
    const double ln = std::hypot(lx, ly);
    lx /= ln;
    ly /= ln;
    QRgb *bits = reinterpret_cast<QRgb *>(out.bits());
    const int stride = int(out.bytesPerLine() / 4);
    for (const BandPx &b : map->band) {
        const double t = b.t;
        const double ndl = b.nx * lx + b.ny * ly;
        const double f1 = std::max(0.0, ndl), f2 = std::max(0.0, -ndl);
        const double arcs = f1 * f1 * f1 * f1 + st.backLight * f2 * f2 * f2 * f2;
        const double ridge = std::exp(-sq((t - 0.84) / 0.085));
        const double glow = std::exp(-sq((t - 0.62) / 0.24)) * 0.32;
        const double L = clamp01(st.specular * arcs * (ridge + glow) + st.fresnel * t * t * t);
        const double S = st.edgeShade * smoothstep(0.90, 1.0, t);
        // 先压暗再提亮：dst' = dst·(1−S)(1−L) + 255·L ⇔ 预乘 over：c = 255L，a = 1 − (1−S)(1−L)
        const double a = (1.0 - (1.0 - S) * (1.0 - L)) * b.cov;
        const int c = std::clamp(int(255.0 * L * b.cov + 0.5), 0, 255);
        const int ai = std::clamp(int(a * 255.0 + 0.5), 0, 255);
        if (ai > 0)
            bits[b.y * stride + b.x] = qRgba(std::min(c, ai), std::min(c, ai), std::min(c, ai), ai);
    }
    out.setDevicePixelRatio(dpr);
    return out;
}

QImage renderStatic(const QSizeF &size, const Style &st, qreal dpr)
{
    const int W = std::max(1, qRound(size.width() * dpr));
    const int H = std::max(1, qRound(size.height() * dpr));
    QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);
    const double radius = std::min<double>(st.radius, std::min(size.width(), size.height()) / 2.0);
    const QPainterPath path = roundedPath(QRectF(0, 0, size.width(), size.height()), radius);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    if (st.tint.alpha() > 0)
        p.fillPath(path, st.tint);
    if (st.milk > 0.001)
        p.fillPath(path, QColor(255, 255, 255, int(std::lround(clamp01(st.milk) * 255))));
    p.drawImage(QPointF(0, 0), lightingOverlay(size, st, dpr));
    return out;
}

QImage shadow(const QSizeF &size, qreal radius, qreal blur, const QColor &color, qreal dpr, qreal *padOut)
{
    const qreal pad = std::ceil(blur * 3.0);
    if (padOut)
        *padOut = pad;
    struct Entry
    {
        int w, h, r4, b4, d4;
        QRgb c;
        QImage img;
    };
    static std::list<Entry> cache;
    const int w = qRound(size.width()), h = qRound(size.height());
    const int r4 = int(std::lround(radius * 4)), b4 = int(std::lround(blur * 4)), d4 = int(std::lround(dpr * 4));
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        if (it->w == w && it->h == h && it->r4 == r4 && it->b4 == b4 && it->d4 == d4 && it->c == color.rgba()) {
            cache.splice(cache.begin(), cache, it);
            return cache.front().img;
        }
    }
    const QSizeF full(size.width() + 2 * pad, size.height() + 2 * pad);
    const qreal s = dpr * 0.5; // 半分辨率模糊再放大：省时且更柔
    QImage img(std::max(1, qRound(full.width() * s)), std::max(1, qRound(full.height() * s)),
               QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(s, s);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPath(roundedPath(QRectF(pad, pad, size.width(), size.height()), radius));
    }
    GlassBackdrop::boxBlur(img, std::max(1, int(std::lround(blur * s * 0.9))), 3);
    QImage result = img.scaled(std::max(1, qRound(full.width() * dpr)), std::max(1, qRound(full.height() * dpr)),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    result.setDevicePixelRatio(dpr);
    cache.push_front({w, h, r4, b4, d4, color.rgba(), result});
    if (cache.size() > 48)
        cache.pop_back();
    return result;
}

void blurField(std::vector<float> &f, int W, int H, double sigmaPx)
{
    if (sigmaPx < 0.4 || W < 2 || H < 2)
        return;
    const int r = std::max(1, int(std::lround((std::sqrt(4.0 * sigmaPx * sigmaPx + 1.0) - 1.0) / 2.0)));
    const float inv = 1.0f / float(2 * r + 1);
    std::vector<float> tmp(size_t(std::max(W, H)));
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < H; ++y) {
            float *row = f.data() + size_t(y) * W;
            for (int x = 0; x < W; ++x)
                tmp[size_t(x)] = row[x];
            float acc = 0.0f;
            for (int i = -r; i <= r; ++i)
                acc += tmp[size_t(std::clamp(i, 0, W - 1))];
            for (int x = 0; x < W; ++x) {
                row[x] = acc * inv;
                acc += tmp[size_t(std::min(x + r + 1, W - 1))] - tmp[size_t(std::max(x - r, 0))];
            }
        }
        for (int x = 0; x < W; ++x) {
            for (int y = 0; y < H; ++y)
                tmp[size_t(y)] = f[size_t(y) * W + x];
            float acc = 0.0f;
            for (int i = -r; i <= r; ++i)
                acc += tmp[size_t(std::clamp(i, 0, H - 1))];
            for (int y = 0; y < H; ++y) {
                f[size_t(y) * W + x] = acc * inv;
                acc += tmp[size_t(std::min(y + r + 1, H - 1))] - tmp[size_t(std::max(y - r, 0))];
            }
        }
    }
}

} // namespace LiquidLens

namespace {

// Felzenszwalb–Huttenlocher 一维平方距离变换（下包络抛物线），二维分行列两遍 = 精确欧氏距离
void edt1d(const double *f, double *d, int *v, double *z, int n)
{
    int k = 0;
    v[0] = 0;
    z[0] = -1e30;
    z[1] = 1e30;
    for (int q = 1; q < n; ++q) {
        double s = ((f[q] + double(q) * q) - (f[v[k]] + double(v[k]) * v[k])) / (2.0 * q - 2.0 * v[k]);
        while (s <= z[k]) {
            --k;
            s = ((f[q] + double(q) * q) - (f[v[k]] + double(v[k]) * v[k])) / (2.0 * q - 2.0 * v[k]);
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e30;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q)
            ++k;
        d[q] = double(q - v[k]) * (q - v[k]) + f[v[k]];
    }
}

// 每个“内部”像素（cover ≥ 0.5）到最近“外部”像素的欧氏距离（像素）；外部为 0
std::vector<float> insideDistance(const std::vector<float> &cover, int W, int H)
{
    const double INF = 1e12;
    const size_t n = size_t(std::max(W, H));
    std::vector<double> f(n), d(n), z(n + 1);
    std::vector<int> v(n);
    std::vector<double> grid(size_t(W) * size_t(H));
    for (size_t i = 0; i < grid.size(); ++i)
        grid[i] = cover[i] >= 0.5f ? INF : 0.0;
    for (int x = 0; x < W; ++x) {
        for (int y = 0; y < H; ++y)
            f[size_t(y)] = grid[size_t(y) * W + x];
        edt1d(f.data(), d.data(), v.data(), z.data(), H);
        for (int y = 0; y < H; ++y)
            grid[size_t(y) * W + x] = d[size_t(y)];
    }
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x)
            f[size_t(x)] = grid[size_t(y) * W + x];
        edt1d(f.data(), d.data(), v.data(), z.data(), W);
        for (int x = 0; x < W; ++x)
            grid[size_t(y) * W + x] = d[size_t(x)];
    }
    std::vector<float> out(grid.size());
    for (size_t i = 0; i < grid.size(); ++i)
        out[i] = grid[i] >= INF * 0.5 ? 1e6f : float(std::sqrt(grid[i]));
    return out;
}

} // namespace

namespace LiquidLens {

QImage renderField(const std::vector<float> &cover, int W, int H, const QImage &bg, const FieldStyle &st, qreal dpr)
{
    QImage out(std::max(1, W), std::max(1, H), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);
    if (W < 3 || H < 3 || cover.size() != size_t(W) * size_t(H))
        return out;

    // 内距离：覆盖率 0.5 处为轮廓；用覆盖率把轮廓修正到亚像素（AA 边缘不起台阶）
    std::vector<float> dist = insideDistance(cover, W, H);
    for (size_t i = 0; i < dist.size(); ++i)
        dist[i] = std::max(0.0f, dist[i] - 0.5f + std::clamp(cover[i], 0.0f, 1.0f) * 0.5f);
    std::vector<float> smooth = dist; // 法线取自轻度平滑后的距离场，避免中轴折痕
    blurField(smooth, W, H, 0.7 * dpr);
    std::vector<float> sh = cover;
    blurField(sh, W, H, st.shadowSigma * dpr);

    const double bevel = std::max(1.0, st.bevel * dpr);
    const double refr = st.refraction * dpr;
    double lx = st.light.x(), ly = st.light.y();
    {
        const double ln = std::hypot(lx, ly);
        lx /= ln;
        ly /= ln;
    }
    const int dy = int(std::lround(st.shadowDy * dpr));
    const bool haveBg = !bg.isNull() && bg.width() >= W && bg.height() >= H;
    const double bA = st.body.alphaF(), bR = st.body.red(), bG = st.body.green(), bB = st.body.blue();
    const double milk = clamp01(st.milk);
    const double grain = clamp01(st.grain);

    for (int y = 0; y < H; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        const int ym = std::max(0, y - 1), yp = std::min(H - 1, y + 1);
        const int sy = y - dy;
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            const double cov = clamp01(cover[i]);
            const double shadowSrc = (sy >= 0 && sy < H) ? sh[size_t(sy) * W + x] : 0.0;
            const double shadowA = st.shadow * clamp01(shadowSrc * 1.5) * (1.0 - cov);
            if (cov < 0.003) {
                if (shadowA > 0.003)
                    line[x] = qRgba(0, 0, 0, int(shadowA * 255.0 + 0.5));
                continue;
            }
            // 外法线 = 距离场下降方向
            const int xm = std::max(0, x - 1), xp = std::min(W - 1, x + 1);
            const double gx = (smooth[size_t(y) * W + xp] - smooth[size_t(y) * W + xm]) * 0.5;
            const double gy = (smooth[size_t(yp) * W + x] - smooth[size_t(ym) * W + x]) * 0.5;
            const double gl = std::hypot(gx, gy);
            const double nx = gl > 1e-6 ? -gx / gl : 0.0, ny = gl > 1e-6 ? -gy / gl : 0.0;
            const double t = clamp01(1.0 - dist[i] / bevel); // 内沿 0 → 轮廓 1

            double rgb[3];
            if (haveBg) {
                const double sag = 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t));
                const double D = refr * sag;
                for (int ch = 0; ch < 3; ++ch) {
                    const double Dc = D * (1.0 + st.dispersion * (ch - 1));
                    rgb[ch] = sampleChannel(bg, x - nx * Dc, y - ny * Dc, ch); // 向内偏折
                }
            } else {
                rgb[0] = rgb[1] = rgb[2] = 128.0;
            }
            for (int ch = 0; ch < 3; ++ch) {
                const double tint = ch == 0 ? bR : (ch == 1 ? bG : bB);
                rgb[ch] += (tint - rgb[ch]) * bA * (1.0 - 0.4 * t);
                rgb[ch] += (255.0 - rgb[ch]) * milk;
            }
            if (grain > 0.0) {
                // 磨砂颗粒：斜面外缘弱一些（那里是高光与折射的主场）
                const double gr = grainAt(x, y) * grain * 255.0 * (1.0 - 0.5 * t);
                for (double &v : rgb)
                    v += gr;
            }
            const double ndl = nx * lx + ny * ly;
            const double f1 = std::max(0.0, ndl), f2 = std::max(0.0, -ndl);
            const double arcs = f1 * f1 * f1 * f1 + st.backLight * f2 * f2 * f2 * f2;
            const double ridge = std::exp(-sq((t - 0.80) / 0.11));
            const double glow = std::exp(-sq((t - 0.55) / 0.28)) * 0.30;
            const double lift = clamp01(st.specular * arcs * (ridge + glow) + st.fresnel * t * t * t);
            const double shade = 1.0 - st.edgeShade * smoothstep(0.86, 1.0, t);
            const double A = cov + shadowA;
            int o[3];
            for (int ch = 0; ch < 3; ++ch)
                o[ch] = std::clamp(int((rgb[ch] + (255.0 - rgb[ch]) * lift) * shade * cov + 0.5), 0, 255);
            const int a = std::clamp(int(A * 255.0 + 0.5), 0, 255);
            line[x] = qRgba(std::min(o[0], a), std::min(o[1], a), std::min(o[2], a), a);
        }
    }
    return out;
}

} // namespace LiquidLens
