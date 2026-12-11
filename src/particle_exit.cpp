#include "particle_exit.h"

#include <QGraphicsEffect>
#include <QGuiApplication>
#include <QPaintEvent>
#include <QPainter>
#include <QRandomGenerator>
#include <QScreen>
#include <QtMath>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// 粒子在内容四周的飞行空间（逻辑像素）
constexpr int kMarginSide = 260;
constexpr int kMarginTop = 220;
constexpr int kMarginBottom = 90;

constexpr float kPreDelay = 0.07f; // 原样停留一瞬再开始扫（避免与菜单收起 / 按钮回弹抢戏）
constexpr float kSweep = 0.66f;    // 前沿扫完整块的时长
constexpr float kRagged = 0.11f;   // 前沿参差（秒）：让消散边缘像被风撕开而不是刀切
constexpr float kLifeMin = 0.55f;
constexpr float kLifeMax = 1.15f;
constexpr int kTabMargin = 64; // 湍流表在图外留的余量（逻辑 px）；更远处按边缘取值（早已看不见）

inline float frand(QRandomGenerator *g, float a, float b)
{
    return a + float(g->generateDouble()) * (b - a);
}

// 平滑一维噪声 ∈ [0,1]，沿前沿方向制造参差
inline float ridge(float p)
{
    return 0.5f + 0.28f * std::sin(p * 1.7f + 1.3f) + 0.22f * std::sin(p * 0.61f + 4.1f);
}

// 预乘 src over dst。两个通道并在一个 32 位数里同时乘（与 Qt 内部 BYTE_MUL 相同的舍入），
// 每像素 2 次乘法；src、dst 都是合法预乘色（各通道 ≤ alpha），相加不会溢出
inline void blendPixel(QRgb &dst, QRgb src)
{
    const uint sa = qAlpha(src);
    if (sa == 0)
        return;
    if (sa >= 255) {
        dst = src;
        return;
    }
    const uint inv = 255 - sa;
    const uint d = dst;
    uint rb = (d & 0x00ff00ffu) * inv;
    rb = ((rb + ((rb >> 8) & 0x00ff00ffu) + 0x00800080u) >> 8) & 0x00ff00ffu;
    uint ag = ((d >> 8) & 0x00ff00ffu) * inv;
    ag = (ag + ((ag >> 8) & 0x00ff00ffu) + 0x00800080u) & 0xff00ff00u;
    dst = src + (ag | rb);
}

// 把 src 的 r 区域原样拷进 dst（两图同尺寸、同为 32 位格式）
void copyRect(const QImage &src, QImage &dst, QRect r)
{
    r &= dst.rect();
    if (r.isEmpty())
        return;
    const size_t bytes = size_t(r.width()) * sizeof(QRgb);
    for (int y = r.top(); y <= r.bottom(); ++y)
        std::memcpy(reinterpret_cast<QRgb *>(dst.scanLine(y)) + r.left(),
                    reinterpret_cast<const QRgb *>(src.constScanLine(y)) + r.left(), bytes);
}

// 把 dst 的 r 区域清成全透明
void clearRect(QImage &dst, QRect r)
{
    r &= dst.rect();
    if (r.isEmpty())
        return;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(dst.scanLine(y)) + r.left();
        std::fill(line, line + r.width(), QRgb(0));
    }
}

// 物理像素范围 → 盖住它的逻辑像素范围（外扩 1px 余量）
QRect logicalCover(const QRect &phys, qreal dpr)
{
    const int x0 = int(std::floor(phys.left() / dpr)) - 1;
    const int y0 = int(std::floor(phys.top() / dpr)) - 1;
    const int x1 = int(std::ceil((phys.left() + phys.width()) / dpr)) + 1;
    const int y1 = int(std::ceil((phys.top() + phys.height()) / dpr)) + 1;
    return QRect(x0, y0, x1 - x0, y1 - y0);
}

// 最小的 n（≤ 8）使 n·dpr 为整数：逻辑坐标取 n 的倍数即落在整物理像素上
int pixelGrid(qreal dpr)
{
    for (int n = 1; n <= 8; ++n) {
        const double v = n * dpr;
        if (std::abs(v - std::round(v)) < 1e-3)
            return n;
    }
    return 1;
}

inline int floorMod(int a, int n)
{
    return ((a % n) + n) % n;
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// ParticleField：消散引擎
// ═════════════════════════════════════════════════════════════════════════════
QPointF ParticleField::windDirection(const QPointF &from, const QPointF &to)
{
    const QPointF d = to - from;
    const double len = std::hypot(d.x(), d.y());
    return len < 4.0 ? QPointF(1.0, 0.0) : d / len;
}

ParticleField::ParticleField(QImage image, const QPointF &origin, const QPointF &dir, bool composite, qreal grain)
    : m_remaining(std::move(image))
    , m_dirX(float(dir.x()))
    , m_dirY(float(dir.y()))
    , m_composite(composite)
{
    m_dpr = m_remaining.devicePixelRatio();
    if (m_remaining.format() != QImage::Format_ARGB32_Premultiplied) {
        m_remaining = m_remaining.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        m_remaining.setDevicePixelRatio(m_dpr);
    }

    // 网格化：每格（≈grain 逻辑像素）一个粒子，颜色取格内平均（预乘）
    m_cell = std::max(1, int(std::lround(m_dpr * std::max<qreal>(0.5, grain))));
    const int W = m_remaining.width(), H = m_remaining.height();
    const float ox = float(origin.x()), oy = float(origin.y());
    struct Cell
    {
        quint16 x, y;
        QRgb color;
        float proj, perp;
    };
    std::vector<Cell> cells, faint;
    cells.reserve(size_t(W / m_cell) * size_t(H / m_cell) / 4);
    float pmin = 1e9f, pmax = -1e9f;
    const int n = m_cell * m_cell;
    for (int y = 0; y + m_cell <= H; y += m_cell) {
        for (int x = 0; x + m_cell <= W; x += m_cell) {
            uint a = 0, r = 0, g = 0, b = 0;
            for (int yy = 0; yy < m_cell; ++yy) {
                const QRgb *line = reinterpret_cast<const QRgb *>(m_remaining.constScanLine(y + yy)) + x;
                for (int xx = 0; xx < m_cell; ++xx) {
                    a += qAlpha(line[xx]);
                    r += qRed(line[xx]);
                    g += qGreen(line[xx]);
                    b += qBlue(line[xx]);
                }
            }
            if (a == 0)
                continue;
            const float cx = x + m_cell * 0.5f - ox;
            const float cy = y + m_cell * 0.5f - oy;
            const float proj = cx * m_dirX + cy * m_dirY;
            const float perp = -cx * m_dirY + cy * m_dirX;
            if (a / n < 6) {
                faint.push_back({quint16(x), quint16(y), 0, proj, perp});
                continue;
            }
            cells.push_back({quint16(x), quint16(y), qRgba(int(r / n), int(g / n), int(b / n), int(a / n)),
                             proj, perp});
            pmin = std::min(pmin, proj);
            pmax = std::max(pmax, proj);
        }
    }

    m_rng.seed(QRandomGenerator::global()->generate());
    QRandomGenerator *rng = &m_rng;
    const float span = std::max(1.0f, pmax - pmin);
    const float perpScale = 1.0f / (24.0f * float(m_dpr));
    // 前沿扫到这一格的时刻（扫掠进度按可见内容的范围归一；淡边在范围外的按两端算）
    const auto sweepDelay = [&](const Cell &c) {
        const float norm = std::clamp((c.proj - pmin) / span, 0.0f, 1.0f);
        const float d = kPreDelay + kSweep * norm + kRagged * (ridge(c.perp * perpScale) - 0.5f) * 2.0f
                        + frand(rng, 0.0f, 0.05f);
        return std::max(kPreDelay * 0.5f, d);
    };
    m_particles.reserve(cells.size());
    float end = 0.0f;
    for (const Cell &c : cells) {
        Particle p;
        p.cx = c.x;
        p.cy = c.y;
        p.x = c.x;
        p.y = c.y;
        p.vx = p.vy = 0.0f;
        p.delay = sweepDelay(c);
        p.life = frand(rng, kLifeMin, kLifeMax);
        p.seed = frand(rng, 0.0f, 6.2831853f);
        p.cs = std::cos(p.seed);
        p.ss = std::sin(p.seed);
        p.c3 = std::cos(p.seed * 3.0f);
        p.s3 = std::sin(p.seed * 3.0f);
        p.color = c.color;
        m_particles.push_back(p);
        m_sweepEnd = std::max(m_sweepEnd, p.delay);
        end = std::max(end, p.delay + p.life);
    }
    m_faint.reserve(faint.size());
    for (const Cell &c : faint) {
        FaintCell f;
        f.cx = c.x;
        f.cy = c.y;
        f.delay = sweepDelay(c);
        m_faint.push_back(f);
        m_sweepEnd = std::max(m_sweepEnd, f.delay);
    }
    m_endTime = std::max(end, m_sweepEnd) + 0.04f;

    // 湍流表：行 / 列各覆盖整张图（逻辑 px）外加四周余量；与时间无关的两张现在就算好
    m_tabCols = int(std::ceil(W / m_dpr)) + 2 * kTabMargin;
    m_tabRows = int(std::ceil(H / m_dpr)) + 2 * kTabMargin;
    for (auto *v : {&m_sinC, &m_cosC, &m_sinD, &m_cosD, &m_sinE, &m_cosE})
        v->resize(size_t(m_tabCols));
    for (auto *v : {&m_sinF, &m_cosF, &m_sinA, &m_cosA, &m_sinB, &m_cosB})
        v->resize(size_t(m_tabRows));
    for (int i = 0; i < m_tabCols; ++i) {
        const float c = float(i - kTabMargin) * 0.017f;
        m_sinC[i] = std::sin(c);
        m_cosC[i] = std::cos(c);
    }
    for (int i = 0; i < m_tabRows; ++i) {
        const float f = float(i - kTabMargin) * 0.019f;
        m_sinF[i] = std::sin(f);
        m_cosF[i] = std::cos(f);
    }

    if (m_composite) {
        m_frame = m_remaining.copy();
    } else {
        m_frame = QImage(m_remaining.size(), QImage::Format_ARGB32_Premultiplied);
        m_frame.fill(Qt::transparent);
    }
    m_frame.setDevicePixelRatio(m_dpr);
}

void ParticleField::step(float t)
{
    const float dt = std::clamp(t - m_lastT, 0.001f, 0.05f);
    m_lastT = t;
    const float s = float(m_dpr);
    const int W = m_frame.width(), H = m_frame.height();
    QRandomGenerator *rng = &m_rng;

    // 1) 前沿扫到的格子剥离：从“剩余原图”上抠掉，变成自由粒子
    QRect released; // 这一步从剩余原图上抠掉的范围
    const auto clearCell = [&](int cx, int cy) {
        for (int yy = 0; yy < m_cell; ++yy) {
            QRgb *line = reinterpret_cast<QRgb *>(m_remaining.scanLine(cy + yy)) + cx;
            std::fill(line, line + m_cell, QRgb(0));
        }
        released |= QRect(cx, cy, m_cell, m_cell);
    };
    for (Particle &p : m_particles) {
        if (p.released || t < p.delay)
            continue;
        p.released = true;
        clearCell(p.cx, p.cy);
        const float speed = frand(rng, 30.0f, 135.0f) * s;
        const float side = frand(rng, -55.0f, 55.0f) * s;
        p.vx = m_dirX * speed - m_dirY * side;
        p.vy = m_dirY * speed + m_dirX * side - frand(rng, 40.0f, 150.0f) * s;
    }
    for (FaintCell &c : m_faint) {
        if (c.cleared || t < c.delay)
            continue;
        c.cleared = true;
        clearCell(c.cx, c.cy);
    }
    // 扫完：整张原图清空——连同低于粒子阈值、从未化作粒子的淡边与网格余边
    if (!m_cleared && t >= m_sweepEnd) {
        m_cleared = true;
        m_remaining.fill(Qt::transparent);
        released = m_remaining.rect();
    }
    m_remainingDirty = released;

    // 2) 底图：合成模式 = 尚未剥离的原图（原像素，不是近似）；分层模式 = 全透明（原图由宿主另画）。
    //    只需擦掉上一帧画过粒子的地方，以及这一步抠掉的格子
    const QRect erase = m_composite ? (m_drawn | released) : m_drawn;
    if (m_composite)
        copyRect(m_remaining, m_frame, erase);
    else
        clearRect(m_frame, erase);

    // 3) 粒子：顺风 + 上浮 + 旋涡湍流 + 空气阻尼；剥离瞬间发亮（前沿辉光），随后淡出
    const float drag = std::exp(-1.15f * dt);
    QRgb *bits = reinterpret_cast<QRgb *>(m_frame.bits());
    const int stride = int(m_frame.bytesPerLine() / 4);
    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    const auto plot = [&](float fx, float fy, QRgb c, int size) {
        const int x0 = int(fx), y0 = int(fy);
        if (x0 < 0 || y0 < 0 || x0 + size > W || y0 + size > H)
            return;
        minX = std::min(minX, x0);
        minY = std::min(minY, y0);
        maxX = std::max(maxX, x0 + size - 1);
        maxY = std::max(maxY, y0 + size - 1);
        for (int yy = 0; yy < size; ++yy) {
            QRgb *row = bits + (y0 + yy) * stride + x0;
            for (int xx = 0; xx < size; ++xx)
                blendPixel(row[xx], c);
        }
    };

    // 湍流表里随时间变的四张：这一步的值
    for (int i = 0; i < m_tabRows; ++i) {
        const float ly = float(i - kTabMargin);
        const float a = ly * 0.031f + t * 2.1f;
        const float b = ly * 0.071f - t * 3.3f;
        m_sinA[i] = std::sin(a);
        m_cosA[i] = std::cos(a);
        m_sinB[i] = std::sin(b);
        m_cosB[i] = std::cos(b);
    }
    for (int i = 0; i < m_tabCols; ++i) {
        const float lx = float(i - kTabMargin);
        const float d = lx * 0.027f - t * 1.6f;
        const float e = lx * 0.063f + t * 2.7f;
        m_sinD[i] = std::sin(d);
        m_cosD[i] = std::cos(d);
        m_sinE[i] = std::sin(e);
        m_cosE[i] = std::cos(e);
    }
    const float sinT = std::sin(t * 19.0f), cosT = std::cos(t * 19.0f);
    constexpr float kTabBias = 0.5f + kTabMargin; // 逻辑坐标 → 表下标（四舍五入到最近的整像素）

    for (Particle &p : m_particles) {
        if (!p.released)
            continue;
        const float age = t - p.delay;
        if (age >= p.life)
            continue;
        const float f = age / p.life;

        // 旋涡湍流（和角公式查表）：
        //   curlX = sin(ly·0.031 + t·2.1 + seed) + 0.6·sin(ly·0.071 − t·3.3 + lx·0.017)
        //   curlY = cos(lx·0.027 − t·1.6 + seed) + 0.6·cos(lx·0.063 + t·2.7 + ly·0.019)
        const float lx = p.x / s, ly = p.y / s;
        const int ix = std::clamp(int(lx + kTabBias), 0, m_tabCols - 1);
        const int iy = std::clamp(int(ly + kTabBias), 0, m_tabRows - 1);
        const float curlX = (m_sinA[iy] * p.cs + m_cosA[iy] * p.ss)
                            + 0.6f * (m_sinB[iy] * m_cosC[ix] + m_cosB[iy] * m_sinC[ix]);
        const float curlY = (m_cosD[ix] * p.cs - m_sinD[ix] * p.ss)
                            + 0.6f * (m_cosE[ix] * m_cosF[iy] - m_sinE[ix] * m_sinF[iy]);
        const float ax = (m_dirX * 72.0f + curlX * 165.0f) * s;
        const float ay = (m_dirY * 72.0f - 92.0f + curlY * 165.0f) * s;
        p.vx = (p.vx + ax * dt) * drag;
        p.vy = (p.vy + ay * dt) * drag;
        const float px0 = p.x, py0 = p.y;
        p.x += p.vx * dt;
        p.y += p.vy * dt;

        const float u = 1.0f - f;
        const float alpha = u * std::sqrt(u); // (1−f)^1.5
        const float glow = std::max(0.0f, 1.0f - f * 2.4f) * 0.9f;
        const float twinkle = 0.86f + 0.14f * (sinT * p.c3 + cosT * p.s3); // sin(t·19 + 3·seed)
        const float k = alpha * twinkle;
        const float A = float(qAlpha(p.color));
        const float r = qRed(p.color) + (A - qRed(p.color)) * glow; // 预乘白 = (A,A,A)
        const float g = qGreen(p.color) + (A - qGreen(p.color)) * glow;
        const float b = qBlue(p.color) + (A - qBlue(p.color)) * glow;
        const QRgb c = qRgba(int(r * k), int(g * k), int(b * k), int(A * k));
        // 约 1/12 的粒子是“粗砂”，颗粒感更丰富；后半程收缩
        const bool coarse = (int(p.seed * 1000.0f) % 12) == 0;
        const int size = std::max(1, (coarse && f < 0.6f) ? m_cell * 2 : m_cell);
        plot(p.x, p.y, c, size);
        // 短拖尾：前一位置半透明再点一次，运动更连贯
        const QRgb tail = qRgba(int(r * k * 0.35f), int(g * k * 0.35f), int(b * k * 0.35f),
                                int(A * k * 0.35f));
        plot((p.x + px0) * 0.5f, (p.y + py0) * 0.5f, tail, m_cell);
    }

    m_drawn = minX <= maxX ? QRect(QPoint(minX, minY), QPoint(maxX, maxY)) : QRect();
    m_dirty = erase | m_drawn;
}

// ═════════════════════════════════════════════════════════════════════════════
// ParticleDissolve：退出（顶层覆盖窗）
// ═════════════════════════════════════════════════════════════════════════════
void ParticleDissolve::run(const QList<QWidget *> &sources, const QPoint &originGlobal,
                           std::function<void()> onFinished, qreal grain)
{
    QList<QWidget *> visible;
    for (QWidget *w : sources) {
        if (w && w->isVisible() && w->windowOpacity() > 0.01)
            visible.append(w);
    }
    if (visible.isEmpty()) {
        if (onFinished)
            onFinished();
        return;
    }
    auto *fx = new ParticleDissolve(visible, originGlobal, std::move(onFinished), grain);
#ifdef Q_OS_WIN
    // 原窗口对截图 / 录屏不可见（时钟常驻排除、设置窗口实时玻璃）：接管画面的覆盖窗也一样，
    // 否则录屏里会凭空冒出一团粒子
    for (QWidget *w : visible) {
        DWORD affinity = WDA_NONE;
        if (w->internalWinId() && GetWindowDisplayAffinity(reinterpret_cast<HWND>(w->internalWinId()), &affinity)
            && affinity == WDA_EXCLUDEFROMCAPTURE) {
            SetWindowDisplayAffinity(reinterpret_cast<HWND>(fx->winId()), WDA_EXCLUDEFROMCAPTURE);
            break;
        }
    }
#endif
    fx->start();
    // 覆盖窗已接管画面（start 内同步重绘过首帧），此刻隐藏原窗口无缝衔接
    for (QWidget *w : visible)
        w->hide();
}

ParticleDissolve::ParticleDissolve(const QList<QWidget *> &sources, const QPoint &originGlobal,
                                   std::function<void()> onFinished, qreal grain)
    : QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool
                           | Qt::WindowTransparentForInput | Qt::NoDropShadowWindowHint
                           | Qt::WindowDoesNotAcceptFocus)
    , m_onFinished(std::move(onFinished))
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("SchoolClock"));

    QRect block;
    for (QWidget *w : sources)
        block = block.united(w->geometry());
    QScreen *scr = QGuiApplication::screenAt(block.center());
    if (!scr)
        scr = sources.first()->screen();
    const QRect sg = scr ? scr->geometry() : block.adjusted(-kMarginSide, -kMarginTop,
                                                           kMarginSide, kMarginBottom);

    // 风向 = 从拖动按钮指向整块中心：前沿从按钮一侧扫向文字远端，粒子顺风飘走
    const QPointF dir = ParticleField::windDirection(QPointF(originGlobal), QPointF(block.center()));

    QRect area = block.adjusted(-kMarginSide, -kMarginTop, kMarginSide, kMarginBottom).intersected(sg);
    if (!area.contains(block))
        area = area.united(block);
    setGeometry(area);

    // 拍下原窗口当前的样子（含整窗不透明度：时钟文字窗平时就不是 100% 不透明）
    const qreal dpr = sources.first()->devicePixelRatioF();
    const QSize phys(qCeil(area.width() * dpr), qCeil(area.height() * dpr));
    QImage shot(phys, QImage::Format_ARGB32_Premultiplied);
    shot.fill(Qt::transparent);
    shot.setDevicePixelRatio(dpr);
    {
        QPainter p(&shot);
        for (QWidget *w : sources) {
            p.setOpacity(w->windowOpacity());
            p.drawPixmap(QPointF(w->x() - area.x(), w->y() - area.y()), w->grab());
        }
    }
    const QPointF origin((originGlobal.x() - area.x()) * dpr, (originGlobal.y() - area.y()) * dpr);
    m_field = std::make_unique<ParticleField>(std::move(shot), origin, dir, true, grain);

    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(15);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

void ParticleDissolve::start()
{
    show();
    repaint(); // 首帧同步上屏：随后隐藏原窗口时画面无缝
    m_clock.start();
    m_timer.start();
    // 兜底：无论如何 4 秒内收尾（防止计时异常卡住退出）
    QTimer::singleShot(4000, this, [this] { finish(); });
}

void ParticleDissolve::tick()
{
    const float t = m_clock.elapsed() / 1000.0f;
    m_field->step(t);
    // 只重画这一步改动过的范围（大窗口消散时整张覆盖窗每帧全刷太重）
    const QRect dirty = m_field->dirtyRect();
    if (!dirty.isEmpty())
        update(logicalCover(dirty, devicePixelRatioF()));
    if (t >= m_field->endTime())
        finish();
}

void ParticleDissolve::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(QPointF(0, 0), m_field->frame());
}

void ParticleDissolve::finish()
{
    if (m_finished)
        return;
    m_finished = true;
    m_timer.stop();
    hide();
    auto callback = std::move(m_onFinished);
    deleteLater();
    if (callback)
        callback();
}

// ═════════════════════════════════════════════════════════════════════════════
// WidgetDissolve：窗口内（剩余原图层在 source 里，粒子层在 host 里）
// ═════════════════════════════════════════════════════════════════════════════
namespace {

// source 里的剩余原图层：画尚未剥离的原图。它是 source 的子控件，所以跟 source 一起移动、
// 被裁剪，也一起套用 source 及其祖先身上的图形效果
class RemainLayer : public QWidget
{
public:
    // geometry：本层在 source 里的范围；frameOrigin：消散帧的原点在本层坐标里的位置（逻辑像素）
    RemainLayer(QWidget *source, const QRect &geometry, const QPoint &frameOrigin,
                std::shared_ptr<ParticleField> field)
        : QWidget(source)
        , m_field(std::move(field))
        , m_frameOrigin(frameOrigin)
    {
        setObjectName(QStringLiteral("dissolveRemain"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(geometry);
        raise();
        show();
    }

    // 帧上（物理像素）抠掉的范围 → 重绘本层对应的那块
    void refresh(const QRect &framePhys)
    {
        update(logicalCover(framePhys, m_field->remaining().devicePixelRatio()).translated(m_frameOrigin));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.drawImage(QPointF(m_frameOrigin), m_field->remaining());
    }

private:
    std::shared_ptr<ParticleField> m_field;
    QPoint m_frameOrigin;
};

} // namespace

bool WidgetDissolve::run(QWidget *source, QWidget *host, Options options)
{
    if (!source || !host || !source->isVisible() || !host->isAncestorOf(source))
        return false;
    const QRect bounds = options.bounds.isEmpty() ? host->rect() : options.bounds.intersected(host->rect());

    // source 在 host 里的位置，以及被各级祖先（滚动区视口等）裁剪后真正露出来的部分（source 坐标）：
    // 只拍露出来的那块，滚到视口外的半行不会凭空出现在覆盖层上
    QRect vis(QPoint(0, 0), source->size());
    QPoint at(0, 0);
    for (QWidget *w = source; w != host; w = w->parentWidget()) {
        at += w->pos();
        vis &= QRect(-at, w->parentWidget()->size());
    }
    vis &= bounds.translated(-at);
    if (vis.isEmpty())
        return false;
    const QRect shown = vis.translated(at); // host 坐标

    // 消散帧：露出部分四周留出飞行空间，限制在 bounds 内（host 坐标）。
    // 帧原点要落在“source 的内容实际被栅格化的那张画布”的整物理像素上：source 或其祖先里最内层
    // 挂着图形效果的那个（效果先把它整棵子树画进一张以它左上角为原点的图，再整体变换），否则就是
    // 窗口本身。这样拍下的原图与屏幕上的原样逐像素重合——分数缩放、果冻弹到一半都不跳
    QWidget *surface = source->window();
    for (QWidget *w = source; w; w = w->parentWidget()) {
        if (w->graphicsEffect() && w->graphicsEffect()->isEnabled()) {
            surface = w;
            break;
        }
        if (w->isWindow())
            break;
    }
    const qreal dpr = host->devicePixelRatioF();
    QRect area = shown.adjusted(-kMarginSide, -kMarginTop, kMarginSide, kMarginBottom).intersected(bounds);
    const int grid = pixelGrid(dpr);
    const QPoint onSurface = (surface == host || surface->isAncestorOf(host))
                                 ? host->mapTo(surface, area.topLeft())
                                 : surface->mapFrom(host, area.topLeft());
    area.setLeft(area.left() - floorMod(onSurface.x(), grid));
    area.setTop(area.top() - floorMod(onSurface.y(), grid));

    // 拍下 source 此刻的内容：只画 source 自身与子控件，不铺窗口底色（底下的玻璃、分组底仍由窗口
    // 自己画）。source 自己挂着的图形效果先关一下——挂着效果时 QWidget::render 取不到效果里的内容
    // （整张透明）。效果的变换不必拍进来：剩余原图层就在 source 里，效果照样套在它身上
    const QPoint visAt = at - area.topLeft() + vis.topLeft(); // vis 左上角在帧里的位置（逻辑像素）
    QImage shot(QSize(qCeil(area.width() * dpr), qCeil(area.height() * dpr)), QImage::Format_ARGB32_Premultiplied);
    shot.setDevicePixelRatio(dpr);
    shot.fill(Qt::transparent);
    QGraphicsEffect *own = source->graphicsEffect();
    const bool ownOn = own && own->isEnabled();
    if (ownOn)
        own->setEnabled(false);
    source->render(&shot, visAt, QRegion(vis), QWidget::DrawChildren); // sourceRegion 外接矩形左上角对齐 targetOffset
    if (ownOn)
        own->setEnabled(true);

    const QPointF origin = QPointF(options.origin - area.topLeft()) * dpr;
    const QPointF dir = ParticleField::windDirection(QPointF(options.origin), QRectF(shown).center());
    auto field = std::make_shared<ParticleField>(std::move(shot), origin, dir, /*composite=*/false);
    if (field->isEmpty())
        return false;

    // 接管画面：藏起 source 原有的子控件，换上剩余原图层；粒子层叠在 host 上。
    // 全在同一轮事件里完成，下一帧直接是新画面，没有一帧空白或重影
    const auto children = source->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
    for (QWidget *child : children) {
        if (!child->isWindow())
            child->hide();
    }
    auto *remain = new RemainLayer(source, vis, -visAt, field);
    new WidgetDissolve(host, area, bounds, std::move(field), remain, std::move(options));
    return true;
}

WidgetDissolve::WidgetDissolve(QWidget *host, const QRect &area, const QRect &bounds,
                               std::shared_ptr<ParticleField> field, QWidget *remain, Options options)
    : QWidget(host)
    , m_field(std::move(field))
    , m_remain(remain)
    , m_options(std::move(options))
    , m_basePos(area.topLeft())
{
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);

    if (m_options.anchor && !host->isAncestorOf(m_options.anchor))
        m_options.anchor = nullptr;
    m_anchor = m_options.anchor;
    if (m_anchor)
        m_anchorPos = m_anchor->mapTo(host, QPoint(0, 0));

    const qreal r = std::clamp<qreal>(m_options.cornerRadius, 0.0, std::min(bounds.width(), bounds.height()) / 2.0);
    m_clip.addRoundedRect(QRectF(bounds), r, r);

    setGeometry(area);
    raise();
    show();

    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(15);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
    m_clock.start();
    m_timer.start();
    // 兜底：无论如何 4 秒内收尾
    QTimer::singleShot(4000, this, [this] { finish(); });
}

void WidgetDissolve::tick()
{
    // 切走了（anchor 所在页被隐藏）/ 窗口收起 / anchor 没了：直接收尾
    if (!isVisible() || (m_options.anchor && (!m_anchor || !m_anchor->isVisible()))) {
        finish();
        return;
    }
    // 列表滚动：尘埃跟着内容走
    if (m_anchor) {
        const QPoint want = m_basePos + (m_anchor->mapTo(parentWidget(), QPoint(0, 0)) - m_anchorPos);
        if (pos() != want)
            move(want);
    }

    const float t = m_clock.elapsed() / 1000.0f;
    m_field->step(t);
    const QRect dirty = m_field->dirtyRect();
    if (!dirty.isEmpty())
        update(logicalCover(dirty, m_field->frame().devicePixelRatio()));
    const QRect cut = m_field->remainingDirty();
    if (m_remain && !cut.isEmpty())
        static_cast<RemainLayer *>(m_remain.data())->refresh(cut);

    if (!m_swept && t >= m_field->sweepEnd()) {
        m_swept = true;
        if (m_options.onSwept)
            m_options.onSwept();
    }
    if (t >= m_field->endTime())
        finish();
}

void WidgetDissolve::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setClipPath(m_clip.translated(-QPointF(pos())));
    p.drawImage(QPointF(0, 0), m_field->frame());
}

void WidgetDissolve::finish()
{
    if (m_finished)
        return;
    m_finished = true;
    m_timer.stop();
    if (m_remain) {
        m_remain->hide();
        m_remain->deleteLater();
    }
    if (!m_swept) {
        m_swept = true;
        if (m_options.onSwept)
            m_options.onSwept();
    }
    hide();
    auto callback = std::move(m_options.onFinished);
    deleteLater();
    if (callback)
        callback();
}
