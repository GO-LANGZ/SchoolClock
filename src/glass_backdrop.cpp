#include "glass_backdrop.h"

#include <QVector>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <vector>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

// 一行（或一列，stride 跨行）滑窗求和的盒式模糊，边界钳位
void blurLine(QRgb *p, int stride, int n, int r, QRgb *tmp)
{
    for (int i = 0; i < n; ++i)
        tmp[i] = p[i * stride];
    const auto at = [&](int i) { return tmp[std::clamp(i, 0, n - 1)]; };
    int sa = 0, sr = 0, sg = 0, sb = 0;
    for (int i = -r; i <= r; ++i) {
        const QRgb c = at(i);
        sa += qAlpha(c);
        sr += qRed(c);
        sg += qGreen(c);
        sb += qBlue(c);
    }
    const int win = 2 * r + 1;
    for (int i = 0; i < n; ++i) {
        p[i * stride] = qRgba(sr / win, sg / win, sb / win, sa / win);
        const QRgb add = at(i + r + 1);
        const QRgb sub = at(i - r);
        sa += qAlpha(add) - qAlpha(sub);
        sr += qRed(add) - qRed(sub);
        sg += qGreen(add) - qGreen(sub);
        sb += qBlue(add) - qBlue(sub);
    }
}

#ifdef GLASS_TEST_HOOKS
QImage g_testImage;
QRect g_testRegion;
#endif

} // namespace

void GlassBackdrop::boxBlur(QImage &img, int radius, int passes)
{
    if (radius < 1 || img.isNull())
        return;
    if (img.format() != QImage::Format_ARGB32_Premultiplied && img.format() != QImage::Format_ARGB32
        && img.format() != QImage::Format_RGB32)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int W = img.width(), H = img.height();
    const int stride = int(img.bytesPerLine() / 4);
    std::vector<QRgb> tmp(size_t(std::max(W, H)));
    QRgb *base = reinterpret_cast<QRgb *>(img.bits());
    for (int pass = 0; pass < passes; ++pass) {
        for (int y = 0; y < H; ++y)
            blurLine(base + y * stride, 1, W, radius, tmp.data());
        for (int x = 0; x < W; ++x)
            blurLine(base + x, stride, H, radius, tmp.data());
    }
}

void GlassBackdrop::vibrance(QImage &img, double k)
{
    if (img.isNull())
        return;
    for (int y = 0; y < img.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const QRgb c = line[x];
            const double l = 0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c);
            const auto boost = [&](int ch) { return std::clamp(int(std::lround(l + (ch - l) * k)), 0, 255); };
            line[x] = qRgba(boost(qRed(c)), boost(qGreen(c)), boost(qBlue(c)), qAlpha(c));
        }
    }
}

QRect GlassBackdrop::windowRectPhys(const QWidget *window)
{
    if (!window)
        return QRect();
    window = window->window();
#ifdef Q_OS_WIN
    RECT r;
    if (window->internalWinId() && GetWindowRect(reinterpret_cast<HWND>(window->internalWinId()), &r)
        && r.right > r.left)
        return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
#endif
    const qreal dpr = window->devicePixelRatioF();
    const QRect g = window->frameGeometry();
    return QRect(qRound(g.x() * dpr), qRound(g.y() * dpr), qRound(g.width() * dpr), qRound(g.height() * dpr));
}

bool GlassBackdrop::setExcludedFromCapture(QWidget *window, bool exclude)
{
#ifdef Q_OS_WIN
    if (!window)
        return false;
#ifdef GLASS_TEST_HOOKS
    if (!g_testImage.isNull())
        return true; // 预览工程：离屏平台没有真实窗口
#endif
    const HWND h = reinterpret_cast<HWND>(window->winId());
    if (!h)
        return false;
    DWORD current = WDA_NONE;
    GetWindowDisplayAffinity(h, &current);
    const DWORD want = exclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
    if (current == want)
        return true;
    return SetWindowDisplayAffinity(h, want) != FALSE;
#else
    Q_UNUSED(window)
    Q_UNUSED(exclude)
    return false;
#endif
}

#ifdef GLASS_TEST_HOOKS
void GlassBackdrop::setTestBackdrop(const QImage &screenImage, const QRect &regionPhys)
{
    g_testImage = screenImage.convertToFormat(QImage::Format_RGB32);
    g_testRegion = regionPhys;
}

bool GlassBackdrop::hasTestBackdrop()
{
    return !g_testImage.isNull();
}
#endif

bool GlassBackdrop::capture(const QRect &regionPhys, const QList<QWidget *> &exclude, double frostSigmaPhys)
{
#ifdef GLASS_TEST_HOOKS
    if (!g_testImage.isNull()) {
        // 预览：从“假屏幕”上裁出请求区域，走与真实抓取相同的降采样 + 磨砂流程
        const QRect clipped = regionPhys.intersected(g_testRegion);
        if (clipped.width() < 16 || clipped.height() < 16)
            return false;
        const QImage full = g_testImage.copy(clipped.translated(-g_testRegion.topLeft()));
        const int sw = std::max(1, clipped.width() / 4), sh = std::max(1, clipped.height() / 4);
        const QImage small = full.scaled(sw, sh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        setFrame(LiveCapture::makeFrame(small, QRect(clipped.topLeft(), QSize(sw * 4, sh * 4)), regionPhys,
                                        frostSigmaPhys));
        Q_UNUSED(exclude)
        return isValid();
    }
#endif
#ifdef Q_OS_WIN
    // 抓取期间把这些窗口设为对捕获不可见（屏幕上照常显示），抓完无条件恢复——
    // 漏恢复会让窗口对截图/录屏永久隐身。任一排除失败就放弃本次抓取（不把自己抓进玻璃）
    QVector<QWidget *> excluded;
    bool ok = true;
    for (QWidget *w : exclude) {
        if (!w || !w->isVisible() || !w->internalWinId())
            continue;
        DWORD current = WDA_NONE;
        GetWindowDisplayAffinity(reinterpret_cast<HWND>(w->internalWinId()), &current);
        if (current == WDA_EXCLUDEFROMCAPTURE)
            continue; // 已经常驻排除（实时玻璃模式）：不动它
        if (!setExcludedFromCapture(w, true)) {
            ok = false;
            break;
        }
        excluded.append(w);
    }
    QImage small;
    QRect covered;
    if (ok)
        ok = LiveCapture::captureGdiSmall(regionPhys, small, covered);
    for (QWidget *w : excluded)
        setExcludedFromCapture(w, false);
    if (!ok)
        return false;
    setFrame(LiveCapture::makeFrame(small, covered, regionPhys, frostSigmaPhys));
    return isValid();
#else
    Q_UNUSED(regionPhys)
    Q_UNUSED(exclude)
    Q_UNUSED(frostSigmaPhys)
    return false;
#endif
}

void GlassBackdrop::setFrame(const LiveCapture::Frame &frame)
{
    if (frame.isNull())
        return;
    m_frame = frame;
    // 平均色：帧没完全盖住玻璃时（快速拖动的一瞬间）用它补底
    const QImage &s = frame.small;
    if (!s.isNull()) {
        double r = 0, g = 0, b = 0;
        long n = 0;
        for (int y = 0; y < s.height(); y += 3) {
            const QRgb *line = reinterpret_cast<const QRgb *>(s.constScanLine(y));
            for (int x = 0; x < s.width(); x += 3) {
                r += qRed(line[x]);
                g += qGreen(line[x]);
                b += qBlue(line[x]);
                ++n;
            }
        }
        if (n > 0)
            m_mean = QColor(int(r / n), int(g / n), int(b / n));
    }
}

void GlassBackdrop::lumaStats(const QRect &regionPhys, double &mean, double &stddev) const
{
    mean = 128.0;
    stddev = 0.0;
    const QImage &s = m_frame.small;
    if (s.isNull())
        return;
    const double k = m_frame.smallScale;
    QRect r(int((regionPhys.x() - m_frame.regionPhys.x()) * k), int((regionPhys.y() - m_frame.regionPhys.y()) * k),
            std::max(1, int(regionPhys.width() * k)), std::max(1, int(regionPhys.height() * k)));
    r = r.intersected(s.rect());
    if (r.isEmpty())
        return;
    double sum = 0.0, sumSq = 0.0;
    long n = 0;
    for (int y = r.top(); y <= r.bottom(); y += 2) {
        const QRgb *line = reinterpret_cast<const QRgb *>(s.constScanLine(y));
        for (int x = r.left(); x <= r.right(); x += 2) {
            const double l = 0.299 * qRed(line[x]) + 0.587 * qGreen(line[x]) + 0.114 * qBlue(line[x]);
            sum += l;
            sumSq += l * l;
            ++n;
        }
    }
    if (n == 0)
        return;
    mean = sum / n;
    stddev = std::sqrt(std::max(0.0, sumSq / n - mean * mean));
}
