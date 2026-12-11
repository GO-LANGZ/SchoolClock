#include "clock_glyphs.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QPainter>

#include <algorithm>
#include <cmath>

#include "liquid_lens.h"

namespace {
constexpr double kFadeMs = 240.0; // 文字模式下变化数字的渐变时长

inline double smooth01(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// 一种字体的等距度量（每秒都要排版好几次：按字体缓存）
struct MonoMetrics
{
    qreal digit = 0.0; // 数字格宽
    qreal slack = 0.0; // 数字在格子里每侧的平均留白
    QHash<QChar, qreal> other;
};

MonoMetrics &monoMetrics(const QFont &font)
{
    static QHash<QString, MonoMetrics> cache;
    const QString key = font.key();
    auto it = cache.find(key);
    if (it != cache.end())
        return *it;
    if (cache.size() > 64)
        cache.clear();
    MonoMetrics m;
    const QFontMetricsF fm(font);
    for (const QChar c : QStringLiteral("0123456789"))
        m.digit = std::max(m.digit, fm.horizontalAdvance(c));
    qreal sum = 0.0;
    int n = 0;
    for (const QChar c : QStringLiteral("0123456789")) {
        const QRectF ink = fm.tightBoundingRect(QString(c));
        if (ink.width() > 0.0) {
            sum += std::max(0.0, (m.digit - ink.width()) / 2.0);
            ++n;
        }
    }
    m.slack = n > 0 ? sum / n : 0.0;
    return *cache.insert(key, m);
}
} // namespace

namespace ClockGlyphs {

qreal monoCellWidth(const QFont &font)
{
    return monoMetrics(font).digit;
}

qreal monoCharWidth(const QFont &font, QChar c)
{
    MonoMetrics &m = monoMetrics(font);
    if (c.isDigit())
        return m.digit;
    const auto it = m.other.constFind(c);
    if (it != m.other.constEnd())
        return *it;
    const QFontMetricsF fm(font);
    const qreal natural = fm.horizontalAdvance(c);
    const QRectF ink = fm.tightBoundingRect(QString(c));
    // 冒号：字面宽 + 两侧各一份数字的平均留白，但不比字体自己的字宽更宽
    // （Segoe UI Black 的冒号本身就很紧；雅黑的冒号自带很宽的留白，收紧）
    const qreal w = ink.width() > 0.0 ? std::min(natural, ink.width() + 2.0 * std::max(1.0, m.slack)) : natural;
    m.other.insert(c, w);
    return w;
}

void monoLayout(const QFont &font, const QString &text, std::vector<qreal> *lefts, std::vector<qreal> *widths)
{
    if (lefts)
        lefts->clear();
    if (widths)
        widths->clear();
    qreal x = 0.0;
    for (const QChar c : text) {
        const qreal w = monoCharWidth(font, c);
        if (lefts)
            lefts->push_back(x);
        if (widths)
            widths->push_back(w);
        x += w;
    }
}

qreal layoutWidth(const QFont &font, const QString &text, bool monospace)
{
    if (monospace) {
        qreal w = 0.0;
        for (const QChar c : text)
            w += monoCharWidth(font, c);
        return w;
    }
    return QFontMetricsF(font).horizontalAdvance(text);
}

Cells layoutCells(const QFont &font, const QString &text, qreal w, Qt::Alignment align, bool monospace, qreal *x0Out)
{
    Cells cells;
    const qreal total = layoutWidth(font, text, monospace);
    qreal x0 = 0.0;
    if (align & Qt::AlignRight)
        x0 = w - total;
    else if (align & Qt::AlignHCenter)
        x0 = (w - total) / 2.0;
    if (x0Out)
        *x0Out = x0;
    const QFontMetricsF fm(font);
    std::vector<qreal> lefts, widths;
    if (monospace)
        monoLayout(font, text, &lefts, &widths);
    for (int i = 0; i < text.size(); ++i) {
        const qreal a = monospace ? x0 + lefts[size_t(i)] : x0 + fm.horizontalAdvance(text.left(i));
        const qreal b = monospace ? a + widths[size_t(i)] : x0 + fm.horizontalAdvance(text.left(i + 1));
        cells.push_back({int(std::floor(a)), int(std::ceil(b))});
    }
    return cells;
}

std::vector<float> coverField(const QString &text, QFont font, int w, int h, Qt::Alignment align, bool monospace,
                              Cells *cells)
{
    w = std::max(1, w);
    h = std::max(1, h);
    // 放不下就逐像素缩字：文本永远完整落在区域内（右对齐时最左笔画不被裁）
    while (layoutWidth(font, text, monospace) > w && font.pixelSize() > 1)
        font.setPixelSize(font.pixelSize() - 1);
    QImage mask(w, h, QImage::Format_ARGB32_Premultiplied);
    mask.fill(Qt::transparent);
    qreal x0 = 0.0;
    const Cells layout = layoutCells(font, text, w, align, monospace, &x0);
    {
        QPainter p(&mask);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(font);
        p.setPen(Qt::white);
        if (monospace) {
            std::vector<qreal> lefts, widths;
            monoLayout(font, text, &lefts, &widths);
            for (int i = 0; i < text.size(); ++i)
                p.drawText(QRectF(x0 + lefts[size_t(i)], 0.0, widths[size_t(i)], h),
                           Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(text.at(i)));
        } else {
            p.drawText(mask.rect(), align | Qt::AlignVCenter | Qt::TextSingleLine, text);
        }
    }
    if (cells)
        *cells = layout;
    std::vector<float> cover(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(mask.constScanLine(y));
        for (int x = 0; x < w; ++x)
            cover[size_t(y) * w + x] = qAlpha(line[x]) / 255.0f;
    }
    return cover;
}

bool beginMorph(Morph &m, const std::vector<float> &prev, const std::vector<float> &cur, int w, int h,
                const QString &oldText, const QString &newText, const Cells &oldCells, const Cells &newCells,
                double blurSigmaPx)
{
    m = Morph();
    const size_t n = size_t(std::max(0, w)) * size_t(std::max(0, h));
    if (n == 0 || prev.size() != n || cur.size() != n || oldText == newText)
        return false;
    std::vector<float> weight(size_t(w), 0.0f), hard(size_t(w), 0.0f);
    bool stable = oldText.size() == newText.size() && oldCells.size() == size_t(oldText.size())
                  && newCells.size() == size_t(newText.size());
    for (int i = 0; stable && i < newText.size(); ++i) {
        if (oldText.at(i) == newText.at(i) && oldCells[size_t(i)] != newCells[size_t(i)])
            stable = false; // 不变的字也挪了位置（非等距字体）：只能整行一起形变
    }
    if (!stable) {
        std::fill(weight.begin(), weight.end(), 1.0f);
        std::fill(hard.begin(), hard.end(), 1.0f);
    } else {
        const int feather = std::max(1, int(std::lround(blurSigmaPx)));
        for (int i = 0; i < newText.size(); ++i) {
            if (oldText.at(i) == newText.at(i))
                continue;
            const int a = std::clamp(std::min(newCells[size_t(i)].first, oldCells[size_t(i)].first), 0, w);
            const int b = std::clamp(std::max(newCells[size_t(i)].second, oldCells[size_t(i)].second), 0, w);
            for (int x = a; x < b; ++x)
                weight[size_t(x)] = hard[size_t(x)] = 1.0f;
            for (int k = 1; k <= feather; ++k) {
                const float v = 1.0f - float(k) / float(feather + 1);
                if (a - k >= 0)
                    weight[size_t(a - k)] = std::max(weight[size_t(a - k)], v);
                if (b - 1 + k < w)
                    weight[size_t(b - 1 + k)] = std::max(weight[size_t(b - 1 + k)], v);
            }
        }
    }
    m.prev = prev;
    m.w = w;
    m.h = h;
    m.weight = std::move(weight);
    // 黏稠插值的模糊场只含变化字：相邻不变的字不会被“糊”进来
    m.blurPrev.resize(n);
    m.blurCur.resize(n);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            m.blurPrev[i] = prev[i] * hard[size_t(x)];
            m.blurCur[i] = cur[i] * hard[size_t(x)];
        }
    }
    LiquidLens::blurField(m.blurPrev, w, h, blurSigmaPx);
    LiquidLens::blurField(m.blurCur, w, h, blurSigmaPx);
    return true;
}

void applyMorph(const Morph &m, const std::vector<float> &cur, std::vector<float> &field, double t)
{
    if (!m.active() || cur.size() != m.prev.size() || field.size() != cur.size())
        return;
    const double e = smooth01(t);
    const double goo = 4.0 * e * (1.0 - e); // 中段最“黏”，两端回到原字形，不跳变
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            const double wv = m.weight[size_t(x)];
            if (wv <= 0.0)
                continue;
            const size_t i = size_t(y) * m.w + x;
            const double lin = (1.0 - e) * m.prev[i] + e * cur[i];
            const double mixB = (1.0 - e) * m.blurPrev[i] + e * m.blurCur[i];
            const double k = std::clamp((mixB - 0.40) / 0.20, 0.0, 1.0);
            const double g = k * k * (3.0 - 2.0 * k);
            const double morph = lin + (g - lin) * goo;
            field[i] = float(cur[i] + wv * (morph - cur[i]));
        }
    }
}

LiquidLens::FieldStyle glassTimeStyle(const AppSettings::GlassParams &gp, double px, bool light)
{
    const double kRefr = gp.refraction / 100.0, kThick = gp.thickness / 100.0, kDisp = gp.dispersion / 100.0;
    const double kHigh = gp.highlight / 100.0, kShadow = gp.shadow / 100.0, frost = gp.frost / 100.0;
    const double fr = std::min(1.0, frost);         // 清透 → 磨砂
    const double over = std::max(0.0, frost - 1.0); // 超过 100%：雾更浓
    const auto lerpColor = [](const QColor &a, const QColor &b, double t) {
        return QColor(qRound(a.red() + (b.red() - a.red()) * t), qRound(a.green() + (b.green() - a.green()) * t),
                      qRound(a.blue() + (b.blue() - a.blue()) * t), qRound(a.alpha() + (b.alpha() - a.alpha()) * t));
    };
    LiquidLens::FieldStyle st;
    st.bevel = std::max(1.0, std::max(3.0, px * 0.11) * kThick);
    st.refraction = std::max(4.0, px * 0.16) * kRefr * (1.0 - 0.25 * fr); // 磨砂把光打散，折射位移也收一点
    st.dispersion = 0.18 * kDisp;
    st.body = lerpColor(light ? QColor(10, 12, 18, 22) : QColor(255, 255, 255, 34),
                        light ? QColor(255, 255, 255, 46) : QColor(255, 255, 255, 58), fr);
    st.milk = (light ? 0.07 * fr : 0.03 + 0.09 * fr) * (1.0 + 0.6 * over);
    st.grain = (light ? 0.040 : 0.034) * fr * (1.0 + 0.5 * over);
    st.specular = 1.15 * kHigh;
    st.backLight = 0.65;
    st.fresnel = (light ? 0.16 : 0.22) * kHigh;
    st.edgeShade = light ? 0.22 + 0.06 * fr : 0.10 + 0.02 * fr; // 亮背景上的白磨砂数字靠轮廓压暗托住字形
    st.shadow = std::min(0.95, (light ? 0.32 : 0.45) * kShadow);
    st.shadowSigma = std::max(1.5, px * 0.045);
    st.shadowDy = std::max(1.0, px * 0.03);
    return st;
}

int glassFrostRadius(const AppSettings::GlassParams &params, double dpr)
{
    return int(std::lround(2.4 * dpr * params.frost / 100.0));
}

} // namespace ClockGlyphs

// ═════════════════════════════════════════════════════════════════════════════
// ClockTimeLabel
// ═════════════════════════════════════════════════════════════════════════════
ClockTimeLabel::ClockTimeLabel(QWidget *parent)
    : QLabel(parent)
{
    m_fadeTimer.setTimerType(Qt::PreciseTimer);
    m_fadeTimer.setInterval(16);
    QObject::connect(&m_fadeTimer, &QTimer::timeout, this, [this] { update(); });
}

void ClockTimeLabel::setMonospace(bool on)
{
    if (m_mono == on)
        return;
    m_mono = on;
    m_from.clear();
    update();
}

void ClockTimeLabel::paintEvent(QPaintEvent *event)
{
    const QString cur = text();
    if (!pixmap().isNull() || cur.isEmpty()) {
        // pixmap 模式（高对比度 / 玻璃）：普通 QLabel 绘制；文字渐变状态作废
        m_shown = cur;
        m_from.clear();
        m_fadeTimer.stop();
        QLabel::paintEvent(event);
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (cur != m_shown) {
        if (!m_shown.isEmpty() && m_shown.size() == cur.size()) {
            m_from = m_shown;
            m_fadeStart = now;
            m_fadeTimer.start();
        } else {
            m_from.clear();
        }
        m_shown = cur;
    }
    double e = 1.0;
    if (!m_from.isEmpty()) {
        const double t = (now - m_fadeStart) / kFadeMs;
        if (t >= 1.0) {
            m_from.clear();
            m_fadeTimer.stop();
        } else {
            e = smooth01(t);
        }
    }

    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(font());
    p.setPen(palette().color(foregroundRole()));
    const QRectF r = contentsRect();
    const Qt::Alignment align = alignment();
    const QFontMetricsF fm(font());
    qreal x0New = 0.0;
    ClockGlyphs::layoutCells(font(), cur, r.width(), align, m_mono, &x0New);
    const auto charRect = [&](const QString &s, int i, qreal x0) {
        qreal a, b;
        if (m_mono) {
            std::vector<qreal> lefts, widths;
            ClockGlyphs::monoLayout(font(), s, &lefts, &widths);
            a = x0 + lefts[size_t(i)];
            b = a + widths[size_t(i)];
        } else {
            a = x0 + fm.horizontalAdvance(s.left(i));
            b = x0 + fm.horizontalAdvance(s.left(i + 1));
        }
        return QRectF(r.left() + a, r.top(), b - a, r.height());
    };
    qreal x0Old = x0New;
    if (!m_from.isEmpty())
        ClockGlyphs::layoutCells(font(), m_from, r.width(), align, m_mono, &x0Old);
    for (int i = 0; i < cur.size(); ++i) {
        const QRectF nr = charRect(cur, i, x0New);
        if (m_from.isEmpty()) {
            p.drawText(nr, Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(cur.at(i)));
            continue;
        }
        const QRectF orr = charRect(m_from, i, x0Old);
        if (m_from.at(i) == cur.at(i) && std::abs(orr.left() - nr.left()) < 0.01) {
            p.drawText(nr, Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(cur.at(i))); // 没变的字：纹丝不动
            continue;
        }
        p.setOpacity(1.0 - e);
        p.drawText(orr, Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(m_from.at(i)));
        p.setOpacity(e);
        p.drawText(nr, Qt::AlignCenter | Qt::TextSingleLine | Qt::TextDontClip, QString(cur.at(i)));
        p.setOpacity(1.0);
    }
}
