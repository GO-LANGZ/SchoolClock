#ifndef PARTICLE_BURST_H
#define PARTICLE_BURST_H

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QPoint>
#include <QRect>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <vector>

// ─────────────────────────────────────────────────────────────────────────────
// 粒子爆散—重组（鸿蒙式）：整块画面碎成粒子，从被点的那一处炸开、大范围飘散成一团缓缓旋转的
// 星尘，再迅速聚拢、一粒粒落回，重组成目标画面（可以是同一个时钟，也可以是另一种外观、另一个位置）。
//
//  · 蓄力（0~0.12 秒）：整块微微向中心一收、开始发亮
//  · 炸开：从起点（被点的按钮）起一道涟漪约 0.14 秒扫过整块，扫到的像素逐个剥离，带着闪光被冲向
//    四周；同时一圈柔光从起点荡开。往屏幕边上飞、空间不够的方向会反弹回屏幕内，粒子不会飞出屏幕
//  · 飘散：阻尼减速，整团星尘绕中心缓缓旋转，粒子略微变大（散景感）并轻轻闪烁，最远飘出约 330 像素
//  · 重组（约 0.95 秒起）：从起点一侧开始一波一波被吸回，先慢后快沿弧线冲向各自的位置，落位时略微
//    越过再归位并闪一下；颜色在途中渐变成目标颜色。最后与目标原图交叉淡入
//  · 首尾无缝：第一帧就是原画面逐像素原样，最后一帧就是目标原图逐像素原样
//
// BurstField 是与宿主无关的引擎（离屏可测）；ParticleBurst 是顶层覆盖窗宿主：拍下源窗口、隐藏它们、
// 播放，粒子归位时通知调用方显示目标窗口，然后自毁
// ─────────────────────────────────────────────────────────────────────────────
class BurstField
{
public:
    // 一张画面：image 为物理像素、预乘 ARGB32（带 devicePixelRatio），topLeft = 它在屏幕上的位置（全局逻辑坐标）
    struct Snapshot
    {
        QImage image;
        QPoint topLeft;
        bool isNull() const { return image.isNull(); }
    };

    // area：粒子活动范围（全局逻辑坐标，即覆盖窗的位置与大小）；origin：爆发起点（全局逻辑坐标）。
    // 粒子数 = 源与目标两者中不透明像素较多的一方（少的一方按扫描顺序均匀复用）
    // lightBackdrop：身后是浅色桌面——光晕改用冷蓝色（白色的光在浅色桌面上看不见），深色桌面上是白光
    BurstField(const QRect &area, qreal dpr, const Snapshot &source, const QPointF &origin, const Snapshot &target,
               quint32 seed = 0, bool lightBackdrop = false);

    // 开始重组前换成目标此刻的样子（时钟在播放途中跳了秒）：粒子按扫描顺序重新对应，不增减粒子
    void retarget(const Snapshot &target);

    // 推进到 t 秒并合成 frame()（物理像素、预乘、整块覆盖窗大小）
    void step(float t);
    const QImage &frame() const { return m_frame; }
    QRect dirtyRect() const { return m_dirty; } // 最近一次 step 改动过的范围（物理像素）

    static constexpr float kBurst = 0.12f;      // 蓄力结束、开始炸开
    static constexpr float kReassemble = 0.95f; // 开始重组
    float retargetTime() const { return kReassemble - 0.06f; } // 该取目标最新样子的时刻
    float arrivedTime() const { return m_arrived; }             // 最后一粒归位
    float endTime() const { return m_arrived + kCrossfade; }    // 交叉淡入目标原图完成
    int particleCount() const { return int(m_particles.size()); }

private:
    static constexpr float kCrossfade = 0.16f;

    struct Particle
    {
        float sx, sy;    // 源格子中心（物理像素，覆盖窗坐标）
        float tx, ty;    // 目标格子中心
        float dx, dy;    // 飘散方向 × 距离（相对炸开时的位置）
        float release;   // 炸开时刻
        float arrive;    // 开始飞回的时刻
        float flight;    // 飞回用时
        float swirl;     // 飘散过程中绕中心转过的角度（弧度）
        float curve;     // 飞回路径弯曲（垂直方向偏移 / 距离，带符号）
        float size;      // 飘散时的直径（物理像素）
        float phase;     // 抖动 / 闪烁相位
        QRgb sc, tc;     // 源格子、目标格子的平均色（预乘）：飞行中画成一粒
        quint32 sCell;   // 源格子各像素在 m_srcPool 里的起点（静止时逐像素原样画）
        quint32 tCell;   // 目标格子各像素在 m_dstPool 里的起点（落位后逐像素原样画）
        bool primary;    // 炸开前画在原位（同一源像素复用出来的粒子只在炸开后出现）
        bool hero;       // 少数“主角”光点：大一些、一直带着柔光闪烁（星尘有了远近层次）
    };

    struct Cell
    {
        float x, y;   // 格子中心（物理像素，覆盖窗坐标）
        QRgb avg;     // 平均色（预乘）
        quint32 pool; // 原像素在 pool 里的起点
    };
    void collectCells(const Snapshot &s, std::vector<Cell> &out, std::vector<QRgb> &pool, QImage *faint, QPointF *pos) const;
    void assignTargets(const Snapshot &target);
    QPointF toLocal(const QPoint &globalLogical) const;
    template <typename C>
    void drawGlow(C &cv, float x, float y, QRgb color, float glow) const;

    QRect m_area;
    qreal m_dpr = 1.0;
    int m_cell = 1; // 一粒管几个物理像素（边长）：100% 缩放 1，≥125% 缩放 2——粒子数与缩放无关
    std::vector<QRgb> m_srcPool, m_dstPool; // 每个格子的原像素（cell² 个，预乘）
    QImage m_frame;
    QRect m_dirty, m_drawn;
    std::vector<Particle> m_particles;
    QPointF m_center, m_origin; // 物理像素，覆盖窗坐标
    float m_scale = 1.0f;       // dpr（距离、大小按它放大）
    float m_drift = 0.0f;       // 竖直漂移方向（+1 向下 / -1 向上：朝屏幕里面）
    float m_arrived = 2.0f;
    QImage m_srcFaint, m_dstImage; // 源里不化作粒子的淡像素（炸开时淡出）；目标原图（最后交叉淡入）
    QPointF m_srcPos, m_dstPos;    // 两张图在覆盖窗里的位置（物理像素）
    QRgb m_pulseColor = 0;
    bool m_lightBackdrop = false;
    quint32 m_seed = 1;
};

class ParticleBurst : public QWidget
{
public:
    struct Options
    {
        QList<QWidget *> sources;                 // 炸开的窗口（同时隐藏）
        QPoint origin;                            // 爆发起点（全局逻辑坐标）
        std::function<BurstField::Snapshot()> target; // 重组成什么；空 = 源窗口此刻的样子
        std::function<void()> onReassembled;      // 粒子已归位、画面已是目标原图：此刻显示目标窗口
        std::function<void()> onFinished;         // 覆盖窗已关闭
        quint32 seed = 0;                         // 0 = 每次随机
        bool lightBackdrop = false;               // 身后是浅色桌面（光晕改冷蓝色）
    };

    static void run(Options options);
    // 把若干顶层窗口此刻的样子（含整窗不透明度）拼成一张画面
    static BurstField::Snapshot snapshot(const QList<QWidget *> &windows);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    explicit ParticleBurst(Options options);
    void start();
    void tick();
    void finish();

    Options m_options;
    BurstField *m_field = nullptr;
    QTimer m_timer;
    QElapsedTimer m_clock;
    bool m_retargeted = false;
    bool m_reassembled = false;
    bool m_finished = false;
    int m_frames = 0;
    qint64 m_lastTickMs = 0, m_worstGapMs = 0; // 帧间隔统计（日志里看卡不卡）

public:
    ~ParticleBurst() override;
};

#endif // PARTICLE_BURST_H
