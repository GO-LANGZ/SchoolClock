#ifndef CONTRAST_INK_H
#define CONTRAST_INK_H

#include <QFont>
#include <QImage>
#include <QPair>
#include <QRect>
#include <QString>
#include <QVector>

#include <vector>

// ═════════════════════════════════════════════════════════════════════════════
// 高对比度文字（时钟“高对比度”主题的字色算法）
//
// 旧做法：字的每个像素 = 身后对应像素的反色（“黑白”配色再去饱和成灰）。问题：
//  · 字形继承了背景的全部纹理：笔画斑驳，照片 / 文档背景上发脏发花
//  · 中灰是反色的不动点：灰底反出来还是灰，对比度不足 2:1，字几乎消失
//  · 为躲中灰做的“推开”在 128 处是阶跃：渐变背景上一个字被切成半深半浅
//  · 亮度用 gamma 编码值算，与人眼感知不一致
//
// 新做法：每个字一个决定 + 按需描边
//  · 在感知亮度 L*（CIE，按线性光度换算）上评估每个字身后的明暗与杂乱度
//  · 每个字独立选墨色：身后暗 → 亮字，身后亮 → 暗字。分界取 L* 50（黑字、白字在此
//    对比度相等），带迟滞——字不会在临界处来回闪，也不会一个字两种颜色
//  · 黑白配色 = 纯白 / 纯黑；彩色配色 = 身后（模糊后）颜色的补色，但亮度强制拉到
//    很亮 / 很暗：保留色相，同时保证对比度
//  · 每个字一圈反色细描边，强度按需：身后越接近中灰、越杂乱，描边越实——任何背景上
//    都清楚；干净的纯色背景上描边几乎看不见
// ═════════════════════════════════════════════════════════════════════════════
namespace ContrastInk {

enum class Scheme { Mono, Color };

// 背景分析（背景变化时做一次）
struct Analysis
{
    int w = 0, h = 0;
    std::vector<double> sum, sumSq; // L* 与 L*² 的积分图，(w+1)×(h+1)
    QImage tint;                    // 彩色配色：模糊后的背景（字色取其补色）
    bool isNull() const { return w == 0 || h == 0; }
    // 物理像素矩形内 L* 的均值 / 标准差（自动裁到背景内）
    void stats(const QRect &r, double &mean, double &sd) const;
};

Analysis analyze(const QImage &background, Scheme scheme, qreal dpr);

// 一个字的决定（按字中心 x 与上一拍配对，做迟滞）
struct Decision
{
    int cx = 0;
    bool lightInk = true;
};

// 一行文字：覆盖率蒙版 + 每个可见字的横向范围（物理像素，与 QPainter::drawText 同一排版）
struct RowMask
{
    QImage mask;                    // ARGB32_Premultiplied，alpha = 覆盖率
    QVector<QPair<int, int>> cells; // 每个可见字的 [x0, x1)
};
// monospace：等距排布（每个数字居中放进同样宽的格子，冒号只占自身宽度；时间行“等距数字”用，
// 与 ClockGlyphs::monoLayout 同一排布）
RowMask rowMask(const QString &text, const QFont &pixelFont, int mw, int mh, Qt::Alignment align,
                bool monospace = false);

// 合成一行（预乘 ARGB，物理像素）；rowRect = 该行在背景中的物理矩形
QImage composeRow(const Analysis &a, Scheme scheme, const QRect &rowRect, const RowMask &row,
                  const QVector<Decision> &prev, QVector<Decision> *out, qreal dpr);

// 两张同尺寸预乘图的线性混合（字翻色时的短渐变）
QImage blend(const QImage &from, const QImage &to, double t);

} // namespace ContrastInk

#endif // CONTRAST_INK_H
