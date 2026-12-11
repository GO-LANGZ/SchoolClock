#include "contrast_ink.h"

#include <QFontMetrics>
#include <QPainter>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <climits>
#include <cmath>

#include "clock_glyphs.h"
#include "glass_backdrop.h"
#include "liquid_lens.h"

namespace {

inline double clamp01(double v)
{
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

inline double smoothstep(double e0, double e1, double x)
{
    const double t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

// sRGB 8 位 → 线性光
const float *linearLut()
{
    static float lut[256];
    static const bool ready = [] {
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            lut[i] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        return true;
    }();
    Q_UNUSED(ready)
    return lut;
}

inline double lstarFromY(double y)
{
    return y > 0.008856 ? 116.0 * std::cbrt(y) - 16.0 : 903.3 * y;
}

inline double yFromLstar(double l)
{
    return l > 8.0 ? std::pow((l + 16.0) / 116.0, 3.0) : l / 903.3;
}

inline int linearToSrgb8(double v)
{
    v = clamp01(v);
    const double s = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    return std::clamp(int(s * 255.0 + 0.5), 0, 255);
}

// 彩色配色的字色：身后颜色的补色，亮度强制到 targetL（色相不变，必要时减点饱和）
void complementAt(QRgb behind, double targetL, int &r, int &g, int &b)
{
    const float *lut = linearLut();
    double lr = lut[255 - qRed(behind)], lg = lut[255 - qGreen(behind)], lb = lut[255 - qBlue(behind)];
    const double y = 0.2126 * lr + 0.7152 * lg + 0.0722 * lb;
    const double yt = yFromLstar(targetL);
    if (yt > y) {
        const double k = (yt - y) / std::max(1e-6, 1.0 - y); // 向白混
        lr += (1.0 - lr) * k;
        lg += (1.0 - lg) * k;
        lb += (1.0 - lb) * k;
    } else {
        const double k = yt / std::max(1e-6, y); // 向黑压
        lr *= k;
        lg *= k;
        lb *= k;
    }
    r = linearToSrgb8(lr);
    g = linearToSrgb8(lg);
    b = linearToSrgb8(lb);
}

} // namespace

namespace ContrastInk {

void Analysis::stats(const QRect &r0, double &mean, double &sd) const
{
    mean = 50.0;
    sd = 0.0;
    const QRect r = r0.intersected(QRect(0, 0, w, h));
    if (r.isEmpty())
        return;
    const auto at = [this](const std::vector<double> &t, int x, int y) { return t[size_t(y) * size_t(w + 1) + size_t(x)]; };
    const int x0 = r.left(), y0 = r.top(), x1 = r.right() + 1, y1 = r.bottom() + 1;
    const double n = double(r.width()) * r.height();
    const double s = at(sum, x1, y1) - at(sum, x0, y1) - at(sum, x1, y0) + at(sum, x0, y0);
    const double s2 = at(sumSq, x1, y1) - at(sumSq, x0, y1) - at(sumSq, x1, y0) + at(sumSq, x0, y0);
    mean = s / n;
    sd = std::sqrt(std::max(0.0, s2 / n - mean * mean));
}

Analysis analyze(const QImage &background, Scheme scheme, qreal dpr)
{
    Analysis a;
    if (background.isNull())
        return a;
    const QImage bg = background.format() == QImage::Format_RGB32 ? background
                                                                  : background.convertToFormat(QImage::Format_RGB32);
    a.w = bg.width();
    a.h = bg.height();
    const size_t stride = size_t(a.w + 1);
    a.sum.assign(stride * size_t(a.h + 1), 0.0);
    a.sumSq.assign(stride * size_t(a.h + 1), 0.0);
    const float *lut = linearLut();
    for (int y = 0; y < a.h; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(bg.constScanLine(y));
        double rs = 0.0, rs2 = 0.0;
        for (int x = 0; x < a.w; ++x) {
            const QRgb c = line[x];
            const double l = lstarFromY(0.2126 * lut[qRed(c)] + 0.7152 * lut[qGreen(c)] + 0.0722 * lut[qBlue(c)]);
            rs += l;
            rs2 += l * l;
            const size_t i = size_t(y + 1) * stride + size_t(x + 1);
            a.sum[i] = a.sum[i - stride] + rs;
            a.sumSq[i] = a.sumSq[i - stride] + rs2;
        }
    }
    if (scheme == Scheme::Color) {
        // 字色取“身后颜色”的补色：先模糊到笔画尺度以上，字里不再出现背景纹理
        QImage tint = bg.copy();
        GlassBackdrop::boxBlur(tint, std::max(1, qRound(3.0 * dpr)), 3);
        a.tint = tint;
    }
    return a;
}

RowMask rowMask(const QString &text, const QFont &pixelFont, int mw, int mh, Qt::Alignment align, bool monospace)
{
    RowMask row;
    row.mask = QImage(std::max(1, mw), std::max(1, mh), QImage::Format_ARGB32_Premultiplied);
    row.mask.fill(Qt::transparent);
    if (text.isEmpty())
        return row;
    if (monospace) {
        // 等距：每个字符居中放进自己的格子；格子即“字”的横向范围（逐字选墨色、跳秒渐变都按它）
        std::vector<qreal> lefts, widths;
        ClockGlyphs::monoLayout(pixelFont, text, &lefts, &widths);
        const double total = ClockGlyphs::layoutWidth(pixelFont, text, true);
        double x0 = 0.0;
        if (align & Qt::AlignRight)
            x0 = mw - total;
        else if (align & Qt::AlignHCenter)
            x0 = (mw - total) / 2.0;
        QPainter p(&row.mask);
        p.setFont(pixelFont);
        p.setPen(Qt::white);
        for (int i = 0; i < text.size(); ++i) {
            const QRectF r(x0 + lefts[size_t(i)], 0.0, widths[size_t(i)], mh);
            p.drawText(r, Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(text.at(i)));
            if (!text.at(i).isSpace())
                row.cells.append({std::clamp(int(std::floor(r.left())), 0, mw), std::clamp(int(std::ceil(r.right())), 0, mw)});
        }
        return row;
    }
    {
        QPainter p(&row.mask);
        p.setFont(pixelFont);
        p.setPen(Qt::white);
        p.drawText(row.mask.rect(), align | Qt::AlignVCenter | Qt::TextSingleLine, text);
    }
    // 每个字的横向范围：与 drawText 同一套度量（单行，按对齐方式定起点）
    const QFontMetrics fm(pixelFont);
    const int total = fm.horizontalAdvance(text);
    int x0 = 0;
    if (align & Qt::AlignRight)
        x0 = mw - total;
    else if (align & Qt::AlignHCenter)
        x0 = (mw - total) / 2;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    int start = 0;
    while (start < text.size()) {
        int end = finder.toNextBoundary();
        if (end <= start)
            end = int(text.size());
        const QString g = text.mid(start, end - start);
        if (!g.trimmed().isEmpty()) {
            const int a = x0 + fm.horizontalAdvance(text.left(start));
            const int b = x0 + fm.horizontalAdvance(text.left(end));
            if (b > a)
                row.cells.append({std::clamp(a, 0, mw), std::clamp(b, 0, mw)});
        }
        start = end;
    }
    return row;
}

QImage composeRow(const Analysis &a, Scheme scheme, const QRect &rowRect, const RowMask &row,
                  const QVector<Decision> &prev, QVector<Decision> *out, qreal dpr)
{
    const QImage &mask = row.mask;
    const int mw = mask.width(), mh = mask.height();
    QImage img(mw, mh, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (out)
        out->clear();
    if (a.isNull() || row.cells.isEmpty())
        return img;

    // 1) 每个字一个决定：身后（字框左右各外扩一点）的 L* 均值定墨色，标准差定杂乱度
    struct Cell
    {
        int x0, x1;
        bool light;
        double halo;
    };
    std::vector<Cell> cells;
    cells.reserve(size_t(row.cells.size()));
    const int pad = std::max(1, qRound(2.0 * dpr));
    const int matchTol = std::max(3, qRound(3.0 * dpr));
    for (const auto &c : row.cells) {
        double mean = 50.0, sd = 0.0;
        a.stats(QRect(rowRect.x() + c.first - pad, rowRect.y(), (c.second - c.first) + 2 * pad, mh), mean, sd);
        const int cx = (c.first + c.second) / 2;
        const Decision *p = nullptr;
        for (const Decision &d : prev) {
            if (std::abs(d.cx - cx) <= matchTol) {
                p = &d;
                break;
            }
        }
        // 分界 L* 50（黑字白字对比度相等的点），迟滞带 ±6：临界处不来回翻
        const bool light = p ? (p->lightInk ? mean < 56.0 : mean < 44.0) : mean < 50.0;
        // 描边强度：身后越接近中灰（字与背景对比越弱）、越杂乱，描边越实
        const double need = light ? smoothstep(24.0, 54.0, mean) : 1.0 - smoothstep(46.0, 76.0, mean);
        const double busy = clamp01((sd - 6.0) / 18.0);
        const double halo = std::clamp(0.20 + 0.62 * need + 0.40 * busy, 0.20, 0.90);
        cells.push_back({c.first, c.second, light, halo});
        if (out)
            out->append({cx, light});
    }

    // 2) 每一列归属最近的字（描边的颜色 / 强度跟着它所围绕的那个字走）
    std::vector<int> cellAt(size_t(mw), 0);
    for (int x = 0; x < mw; ++x) {
        int best = 0, bestD = INT_MAX;
        for (int i = 0; i < int(cells.size()); ++i) {
            const int d = x < cells[size_t(i)].x0 ? cells[size_t(i)].x0 - x
                                                  : (x >= cells[size_t(i)].x1 ? x - cells[size_t(i)].x1 + 1 : 0);
            if (d < bestD) {
                bestD = d;
                best = i;
            }
        }
        cellAt[size_t(x)] = best;
    }

    // 3) 描边场：覆盖率模糊一点（细描边，宽度随字号略变）
    std::vector<float> cov(size_t(mw) * size_t(mh));
    for (int y = 0; y < mh; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(mask.constScanLine(y));
        for (int x = 0; x < mw; ++x)
            cov[size_t(y) * size_t(mw) + size_t(x)] = qAlpha(line[x]) / 255.0f;
    }
    std::vector<float> soft = cov;
    const double sigma = std::clamp(mh / dpr * 0.018, 0.6, 1.2) * dpr;
    LiquidLens::blurField(soft, mw, mh, sigma);

    // 4) 合成：墨色 × 覆盖率 + 反色描边 × 描边强度（只在字外）
    const bool color = scheme == Scheme::Color && !a.tint.isNull();
    for (int y = 0; y < mh; ++y) {
        QRgb *dst = reinterpret_cast<QRgb *>(img.scanLine(y));
        const int by = std::clamp(rowRect.y() + y, 0, a.h - 1);
        const QRgb *tintLine = color ? reinterpret_cast<const QRgb *>(a.tint.constScanLine(by)) : nullptr;
        for (int x = 0; x < mw; ++x) {
            const size_t i = size_t(y) * size_t(mw) + size_t(x);
            const double m = cov[i];
            const Cell &c = cells[size_t(cellAt[size_t(x)])];
            const double hA = std::min(1.0, soft[i] * 2.4) * (1.0 - m) * c.halo;
            if (m <= 0.0 && hA < 0.004)
                continue;
            int ir, ig, ib;
            if (color && m > 0.0) {
                const int bx = std::clamp(rowRect.x() + x, 0, a.w - 1);
                complementAt(tintLine[bx], c.light ? 90.0 : 22.0, ir, ig, ib);
            } else {
                ir = ig = ib = c.light ? 255 : 0;
            }
            const int hv = c.light ? 0 : 255;
            const double A = m + hA;
            dst[x] = qRgba(int(ir * m + hv * hA + 0.5), int(ig * m + hv * hA + 0.5), int(ib * m + hv * hA + 0.5),
                           int(A * 255.0 + 0.5));
        }
    }
    return img;
}

QImage blend(const QImage &from, const QImage &to, double t)
{
    if (from.size() != to.size() || from.format() != to.format())
        return to;
    t = clamp01(t);
    QImage out(to.size(), to.format());
    out.setDevicePixelRatio(to.devicePixelRatio());
    const int k = int(t * 256.0 + 0.5);
    for (int y = 0; y < to.height(); ++y) {
        const QRgb *a = reinterpret_cast<const QRgb *>(from.constScanLine(y));
        const QRgb *b = reinterpret_cast<const QRgb *>(to.constScanLine(y));
        QRgb *d = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < to.width(); ++x) {
            const auto lerp = [k](int u, int v) { return u + (((v - u) * k) >> 8); };
            d[x] = qRgba(lerp(qRed(a[x]), qRed(b[x])), lerp(qGreen(a[x]), qGreen(b[x])), lerp(qBlue(a[x]), qBlue(b[x])),
                         lerp(qAlpha(a[x]), qAlpha(b[x])));
        }
    }
    return out;
}

} // namespace ContrastInk
