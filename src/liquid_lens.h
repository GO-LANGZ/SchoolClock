#ifndef LIQUID_LENS_H
#define LIQUID_LENS_H

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QSizeF>

#include <vector>

// ═════════════════════════════════════════════════════════════════════════════
// Apple Liquid Glass 风格的透镜渲染器（CPU 逐像素）
//
// 要点（对照 iOS 26 控制中心）：
//  · 透镜：玻璃边缘是一圈圆弧形斜面（四分之一圆截面）。视线穿过斜面按折射定律
//    向内偏折——边缘看到的是更靠里的背景，内容被“拉”着沿边缘弯曲（凸透镜放大），
//    越贴边偏折越猛（圆弧下垂量 1 − √(1 − t²)），RGB 三通道偏折量略有差异 = 色散彩边
//  · 高光：不是一圈白描边，而是两段弧——朝光一侧（左上）一段亮弧，对侧（右下）
//    一段稍弱的反射弧，沿轮廓按与光线夹角衰减；弧心落在边缘内侧一点点，带柔光晕
//  · 着色：浅色着色/有色玻璃（激活态的蓝），边缘处着色减弱，让折射透出来
//  · 没有硬描边：轮廓只靠折射、高光与最外缘一丝“弯月面”压暗来勾勒
// ═════════════════════════════════════════════════════════════════════════════
namespace LiquidLens {

// 玻璃“身后”的画面
struct Source
{
    QImage image;             // RGB32 / ARGB32_Premultiplied
    QPointF origin;           // image 像素 (0,0) 在“玻璃本地逻辑坐标”里的位置
    qreal pxPerLogical = 1.0; // image 每逻辑像素对应的像素数
    bool isNull() const { return image.isNull(); }
};

struct Style
{
    qreal radius = 12.0;      // 圆角（逻辑 px；≥ 短边一半 = 胶囊 / 圆）
    qreal bevel = 10.0;       // 圆弧斜面带宽（逻辑 px）
    qreal refraction = 8.0;   // 贴边处最大向内偏折（逻辑 px）
    qreal magnify = 1.0;      // 整体放大（>1 = 透镜放大身后内容）
    qreal dispersion = 0.12;  // RGB 色散（相对偏折量）
    QColor underTint = QColor(0, 0, 0, 0); // 采样后先叠一层（模拟下层托盘）
    QColor tint = QColor(0, 0, 0, 0);      // 玻璃自身着色（alpha = 浓度）
    qreal tintRimFade = 0.45; // 边缘处着色减弱比例
    qreal milk = 0.04;        // 乳白提亮
    qreal specular = 0.9;     // 双弧高光强度
    qreal backLight = 0.62;   // 对侧弧相对强度
    qreal fresnel = 0.14;     // 越贴边越亮
    qreal edgeShade = 0.08;   // 最外缘一丝压暗（弯月面）
    QPointF light{-0.66, -0.75}; // 光来的方向（屏幕坐标，y 向下）
};

// 渲染一块玻璃（尺寸 = size 逻辑像素，返回带 DPR 的预乘图）
QImage render(const Source &src, const QSizeF &size, const Style &style, qreal dpr);

// 只有光照的覆盖层（双弧高光 + 菲涅尔 + 弯月面压暗，预乘：白提亮、黑压暗）。
// 给“底图每帧都变、形状不变”的大面板用：光照只算一次，每帧只叠一张图
QImage lightingOverlay(const QSizeF &size, const Style &style, qreal dpr);

// 静止态玻璃（半透明）：着色 + 乳白 + 光照覆盖层，不采样身后。
// 叠在已经画好的磨砂面板上，与 render() 的内部完全一致，只少了边缘那圈折射——
// 浓雾磨砂下折射本就几乎看不出来，换来的是身后实时变化时零重算
QImage renderStatic(const QSizeF &size, const Style &style, qreal dpr);

// 圆角矩形的柔和投影图：返回图覆盖 (size + 2·pad)，pad = 3·blur；
// 调用方在 (-pad, -pad) + 偏移处绘制
QImage shadow(const QSizeF &size, qreal radius, qreal blur, const QColor &color, qreal dpr, qreal *padOut);

// ── 任意形状（文字）的液态玻璃 ──────────────────────────────────────────────
// 与 render() 同一套光学：覆盖率场 → 精确欧氏距离变换（到轮廓的内距离）→
// 四分之一圆斜面（只有贴边一圈弯曲，中间是平的、清澈的）→ 向内折射 + 色散 +
// 外轮廓上的双弧高光 + 菲涅尔 + 弯月面压暗；外加柔和投影
struct FieldStyle
{
    qreal bevel = 5.5;        // 斜面带宽（逻辑 px）
    qreal refraction = 7.0;   // 贴边最大偏折（逻辑 px）
    qreal dispersion = 0.16;
    QColor body = QColor(255, 255, 255, 30); // 玻璃体着色
    qreal milk = 0.03;
    qreal specular = 1.0;
    qreal backLight = 0.62;
    qreal fresnel = 0.18;
    qreal edgeShade = 0.12;   // 轮廓一丝压暗：亮背景上也能看清字形
    qreal shadow = 0.36;      // 外投影浓度
    qreal shadowSigma = 2.4;  // 外投影模糊（逻辑 px）
    qreal shadowDy = 1.4;     // 外投影下偏（逻辑 px）
    qreal grain = 0.0;        // 磨砂颗粒（0~1，固定在像素上的细噪点：不随帧闪烁）
    QPointF light{-0.66, -0.75};
};

// cover：W×H 覆盖率（0~1）；bg：同尺寸身后画面（RGB32，物理像素）
QImage renderField(const std::vector<float> &cover, int W, int H, const QImage &bg,
                   const FieldStyle &style, qreal dpr);

// 工具：一维/二维盒式模糊（3 次 ≈ 高斯），float 场
void blurField(std::vector<float> &f, int W, int H, double sigmaPx);

} // namespace LiquidLens

#endif // LIQUID_LENS_H
