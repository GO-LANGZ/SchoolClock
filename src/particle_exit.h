#ifndef PARTICLE_EXIT_H
#define PARTICLE_EXIT_H

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QPainterPath>
#include <QPoint>
#include <QPointer>
#include <QRandomGenerator>
#include <QRect>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// 粒子消散（鸿蒙式“流沙”）
//
// 消散前沿从起点一侧扫过整块内容，前沿处的像素逐个剥离成粒子——剥离瞬间发亮（前沿辉光），
// 随后被“风”吹向前沿推进方向并缓缓上浮，叠加旋涡湍流、空气阻尼，边飘边淡出缩小。
// 未被扫到的部分始终是原图原像素（不是粒子拼的近似），所以起始帧零跳变。
//
// ParticleField 是与宿主无关的引擎；下面两个宿主共用它，观感完全一致：
//  · ParticleDissolve —— 退出：顶层覆盖窗接管整块时钟，粒子飞满屏幕
//  · WidgetDissolve   —— 窗口内：把某个子控件（如被删除的倒计时行）就地化作粒子
// ─────────────────────────────────────────────────────────────────────────────
class ParticleField
{
public:
    // image：原图（物理像素、预乘 ARGB32、已设 devicePixelRatio；四周留好飞行空间——
    //        飞出图外的粒子直接丢弃）
    // origin：消散起点（图内物理像素坐标，可在图外）；dir：风向（单位向量 = 前沿推进方向）
    // composite：true  = frame() 是“尚未剥离的原图 + 粒子”合成好的整帧（退出：一张覆盖窗全画）；
    //            false = frame() 只有粒子，尚未剥离的原图由 remaining() 另给（窗口内：两层分开画）
    // grain：粒子颗粒的边长（逻辑 px；默认 1 = 每个逻辑像素一粒。大窗口用 2 左右，粒子数降到约 1/4）
    ParticleField(QImage image, const QPointF &origin, const QPointF &dir, bool composite = true, qreal grain = 1.0);

    // 风向：从 from 指向 to（两点太近时朝右）
    static QPointF windDirection(const QPointF &from, const QPointF &to);

    bool isEmpty() const { return m_particles.empty(); }
    // 推进到 t 秒（自 0 起单调递增）并合成 frame()
    void step(float t);
    const QImage &frame() const { return m_frame; }
    // 最近一次 step 里 frame() 改动过的范围（物理像素，含被擦掉的上一帧粒子），供局部重绘
    QRect dirtyRect() const { return m_dirty; }
    const QImage &remaining() const { return m_remaining; } // 尚未剥离的原图
    QRect remainingDirty() const { return m_remainingDirty; } // 最近一次 step 从原图上抠掉的范围
    float sweepEnd() const { return m_sweepEnd; } // 最后一格剥离：此后原图已全部化作粒子
    float endTime() const { return m_endTime; }   // 最后一粒消失

private:
    struct Particle
    {
        float x, y;     // 当前位置（物理像素，图内坐标）
        float vx, vy;   // 速度（物理像素/秒）
        float delay;    // 剥离时刻（秒）
        float life;     // 寿命（秒）
        float seed;     // 随机相位（闪烁/湍流错相）
        float cs, ss;   // cos/sin(seed)：湍流相位（和角公式拆开，逐帧不再调用三角函数）
        float c3, s3;   // cos/sin(3·seed)：闪烁相位
        QRgb color;     // 预乘颜色
        quint16 cx, cy; // 所属网格单元（左上角，物理像素）
        bool released = false;
    };
    // 低于粒子阈值的淡像素格（投影外缘、抗锯齿余晕）：不化作粒子，前沿扫过时直接抹掉——
    // 否则扫过之后还会留着一圈淡淡的轮廓
    struct FaintCell
    {
        quint16 cx, cy;
        float delay;
        bool cleared = false;
    };

    std::vector<Particle> m_particles;
    std::vector<FaintCell> m_faint;
    QImage m_remaining; // 尚未剥离的原图（物理像素，预乘）
    QImage m_frame;     // 当前帧
    int m_cell = 1;     // 网格边长（物理像素）
    qreal m_dpr = 1.0;
    float m_dirX = 1.f, m_dirY = 0.f;
    float m_sweepEnd = 0.f;
    float m_endTime = 0.04f;
    float m_lastT = 0.f;
    bool m_composite = true;
    bool m_cleared = false; // 扫完后整张原图已清空（连同低于粒子阈值、从未化作粒子的淡边）
    QRect m_drawn;          // 上一帧粒子画到的范围
    QRect m_dirty;
    QRect m_remainingDirty;

    // 湍流的三角函数表（按逻辑像素的行 / 列，四周留余量）：湍流各项用和角公式拆成
    // “行项 × 列项 / 粒子相位”，逐粒子不再调用 sin/cos（大窗口消散时粒子数十万级）。
    // 与时间无关的两张（C、F）构造时算好，随时间变的四张（A、B、D、E）每步重算
    int m_tabCols = 0, m_tabRows = 0;
    std::vector<float> m_sinC, m_cosC; // 列：lx·0.017
    std::vector<float> m_sinF, m_cosF; // 行：ly·0.019
    std::vector<float> m_sinA, m_cosA; // 行：ly·0.031 + t·2.1
    std::vector<float> m_sinB, m_cosB; // 行：ly·0.071 − t·3.3
    std::vector<float> m_sinD, m_cosD; // 列：lx·0.027 − t·1.6
    std::vector<float> m_sinE, m_cosE; // 列：lx·0.063 + t·2.7
    QRandomGenerator m_rng; // 本场专用（全局发生器每次取数都要加锁）
};

// 退出动效：把指定顶层窗口当前的样子（含窗口不透明度）拍成一张图，原窗口隐藏，由一个
// 鼠标穿透的置顶覆盖窗接管画面，消散前沿从 origin（拖动按钮）一侧扫过整块时钟。
// 关闭设置窗口也用它（grain 加粗：整块不透明的大窗口粒子数可控）
class ParticleDissolve : public QWidget
{
public:
    static void run(const QList<QWidget *> &sources, const QPoint &originGlobal,
                    std::function<void()> onFinished, qreal grain = 1.0);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    ParticleDissolve(const QList<QWidget *> &sources, const QPoint &originGlobal,
                     std::function<void()> onFinished, qreal grain);
    void start();
    void tick();
    void finish();

    std::unique_ptr<ParticleField> m_field;
    QTimer m_timer;
    QElapsedTimer m_clock;
    std::function<void()> m_onFinished;
    bool m_finished = false;
};

// 窗口内的同款消散：把 source（host 里的任意子控件）此刻露出部分的样子就地化作粒子。分两层画：
//  · 剩余原图层：source 的子控件，换下 source 原有的子控件（run 里藏起）。它跟 source 一起移动、
//    被裁剪，也一起套用 source 及其祖先身上的图形效果——行还在果冻弹入、页面还在果冻切入时删除，
//    没扫到的部分照样随之弹动，接管那一刻逐像素不跳；前沿扫过的格子逐个抠空
//  · 粒子层（本类，host 的子控件）：剥离出的粒子画在这里，可以飞出 source、越过其他控件，
//    鼠标穿透（host 之外的兄弟控件，如设置窗口顶部的提示胶囊，仍在它上面）
// source 应是本身不画东西的容器；调用前先冻住它的尺寸（子控件藏起后布局会立刻把它收小）。
// 占位由调用方在 onSwept 时收起
class WidgetDissolve : public QWidget
{
public:
    struct Options
    {
        QPoint origin;             // 消散起点（host 坐标）：前沿从这里一侧扫向 source 远端
        QRect bounds;              // 粒子可飞的范围（host 坐标；空 = host 整块）
        qreal cornerRadius = 0.0;  // bounds 的圆角：粒子不会画到圆角外
        QWidget *anchor = nullptr; // 尘埃跟随它在 host 里的位移（列表滚动）；它被隐藏（切页）即收尾
        std::function<void()> onSwept;    // 原图已全部化作粒子：调用方此时收起 source 的占位
        std::function<void()> onFinished; // 最后一粒消失（覆盖层随即自毁）
    };

    // 拍下 source 并开始消散。source 不可见 / 不在 host 里 / 没有可消散的像素时返回 false，
    // 此时什么都不动（不藏子控件、不建任何层），也不调用任何回调
    static bool run(QWidget *source, QWidget *host, Options options);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    WidgetDissolve(QWidget *host, const QRect &area, const QRect &bounds,
                   std::shared_ptr<ParticleField> field, QWidget *remain, Options options);
    void tick();
    void finish();

    std::shared_ptr<ParticleField> m_field; // 与剩余原图层共用
    QPointer<QWidget> m_remain;             // source 里的剩余原图层（可能随 source 先被删）
    Options m_options;
    QPointer<QWidget> m_anchor;
    QPoint m_anchorPos;  // anchor 起始位置（host 坐标）
    QPoint m_basePos;    // 覆盖层起始位置（host 坐标）
    QPainterPath m_clip; // 粒子活动范围（host 坐标）
    QTimer m_timer;
    QElapsedTimer m_clock;
    bool m_swept = false;
    bool m_finished = false;
};

#endif // PARTICLE_EXIT_H
