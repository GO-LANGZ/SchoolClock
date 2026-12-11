#ifndef LIQUIDGLASSWIDGET_H
#define LIQUIDGLASSWIDGET_H

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>

#include "spring.h"

// 苹果液态玻璃按钮（CPU 逐像素实现，按 HuskarUI HusLiquidGlass 的九参数模型）
//
// 参数语义（与 HusLiquidGlass 对齐）：
//   折射 refraction   边缘沿法线向内收的位移量（×含玻璃短边）
//   磨砂 frost        背景高斯模糊强度（σ = 短边 × frost × 0.15）
//   斜面深度 bevelDepth 边缘弯折深度（决定法线倾斜量 → 高光形状）
//   斜面宽度 bevelWidth 边缘弯折带宽度（×短边）
//   高光 specular     顶光 / 轮廓亮边强度系数
//   圆角 radiusBg     绝对像素圆角（逻辑 px，内部 ×DPR）
//   水平/垂直倾斜 tiltX/tiltY 光源方向偏转（度，-45..45）
//   放大 magnify      玻璃内部内容的放大倍率
//
// 管线：抓屏背景 → 可分离高斯模糊 → SDF 圆角矩形 → 斜面折射位移
//      → 法线光照（顶光高光 + 轮廓亮边 + 下缘暗边）→ 软投影 → AA 合成
//
// 手感（果冻弹簧，阻尼很小——像一块真的果冻）：悬停微微鼓起、轻轻一颤；按下横向压扁并抬起成放大镜；
// 松手先弹成竖高、越过原尺寸，再横竖交替 Q 弹三四下才停；拖动时沿速度方向拉长、落后于指针，
// 停下后来回晃几下归位。挤压近似体积守恒（横宽多少、竖向就扁多少）
class LiquidGlassWidget : public QWidget
{
    Q_OBJECT

public:
    explicit LiquidGlassWidget(QWidget *parent = nullptr);

    // 供给身后背景（物理像素，已含外扩 padding，中心对齐控件中心）
    void setBackground(const QImage &screenArea);

    // 拖动中的背景平移（物理像素）：复用按下时那张宽幅抓屏，
    // 只改采样原点，不重新抓屏/模糊——玻璃每帧重算但零阻塞
    void setBackgroundShift(const QPointF &physicalPx);

    // 圆角（逻辑像素）；不调用则用参数表默认值
    void setCornerRadius(int logicalPx);

    // 手感反馈（拖动窗把自己的鼠标事件转述过来；玻璃子控件本身不收鼠标）
    void setHovered(bool on);
    void setPressed(bool on);
    void tap();                                     // 右键等“点一下”：原地 Q 弹
    void dragVelocity(const QPointF &logicalPerSec); // 拖动中窗口的移动速度
    void endDrag();

    // 自检用：当前成品（物理像素，含投影外扩）
    QImage composedImage() const { return m_composed; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void rebuild();
    bool tick(double dt);
    static QImage gaussianBlur(const QImage &src, qreal sigma);

    QImage m_raw;        // 原始背景（物理像素，含 padding）
    QImage m_blurBase;   // 抓屏的模糊缓存（平移采样时复用，不再跑高斯）
    QImage m_composed;   // 成品（物理像素，含投影外扩）
    QPointF m_shift;     // 拖动中的背景平移（物理像素）
    QRectF m_bodyRect;   // 当前（形变后）玻璃本体在控件内的矩形（逻辑 px）
    bool m_hasBackground = false;
    int m_radiusPx = -1; // <0 表示用默认常量
    int m_pad = 0;       // 投影外扩（物理像素）

    bool m_hovered = false;
    bool m_pressed = false;
    Spring m_scale{380.0, 0.17, 1.0, 0.0005};  // 整体大小：悬停 1.06、按下 0.84、松手越过原尺寸再 Q 弹几下
    Spring m_squash{520.0, 0.14, 0.0, 0.0005}; // 挤压：>0 横宽竖扁、<0 竖高横窄（按下压扁、松手弹起后来回晃）
    Spring m_lift{520.0, 0.50, 0.0, 0.002};    // 透镜抬起（放大 / 折射 / 高光增强）
    Spring m_jx{260.0, 0.18, 0.0, 0.0006};     // 拖动形变（随速度拉长、落后；停下后晃几下）
    Spring m_jy{260.0, 0.18, 0.0, 0.0006};
    QElapsedTimer m_velClock;                  // 最近一次速度更新（停手后形变目标归零）
    SpringDriver *m_driver = nullptr;
};

#endif // LIQUIDGLASSWIDGET_H
