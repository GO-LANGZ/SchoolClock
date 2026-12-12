#ifndef ICON_EGG_H
#define ICON_EGG_H

#include <QImage>
#include <QPointer>
#include <QWidget>

#include "spring.h"

// ─────────────────────────────────────────────────────────────────────────────
// “关于”页图标彩蛋
//
//  · 点图标：像果冻一样被按塌——按下处凹陷、整体下沉并向两侧鼓出，松手后回弹、表面荡起波纹、
//    左右晃几下才停（逐像素反向映射形变，不是简单缩放）。第 4 下起图标开始“松动”：每点一下
//    歪一点、往下滑一点
//  · 第 7 下：图标从槽里脱落——轻轻弹起、带着旋转掉出设置窗口，一路落到屏幕底部（任务栏上沿）。
//    下落是一个真正的刚体：重力、圆角方块的四个圆角与地面 / 屏幕两侧碰撞（冲量法 + 库仑摩擦），
//    所以会弹几下、翻滚、最终平躺；每次撞击按撞击速度被压扁再 Q 弹回来
//  · 图标可以抓起来：抓住哪一点就由那一点被拖着走（软约束“鼠标关节”），会在指针下摆动、
//    甩出去还会飞；拖到原来的槽附近，槽会发光、把它吸过去——落位时图标转正、
//    被按进槽里压扁一下，再荡出一圈光环，装回原处
// ─────────────────────────────────────────────────────────────────────────────

class EggIcon;
class FallingIcon;

// 控制器：属于设置窗口（切换语言重建页面时，槽换成新控件，掉出去的图标和点击计数都保留）
class AboutIconEgg : public QObject
{
public:
    explicit AboutIconEgg(QWidget *dialog);
    ~AboutIconEgg() override;

    static constexpr int kIconSize = 76; // 图标边长（逻辑 px）
    static constexpr int kClicksToDrop = 7;

    void setSlot(EggIcon *slot); // 页面建好的图标控件来登记
    bool isOut() const { return m_out; }
    int clicks() const { return m_clicks; }
    // 槽里的图标被点了一下（松手时）；返回 true = 这一下让它掉了下来
    bool registerClick();
    // 掉出去的图标窗口（关闭设置窗口时一起化作粒子）；没掉出去时为空
    QWidget *fallingWindow() const;

    // —— 掉出去的图标回调 ——
    QPointF slotCenterGlobal() const;  // 槽中心（全局逻辑坐标）
    bool slotAvailable() const;        // 槽此刻在屏幕上（设置窗口开着且停在“关于”页）
    void proximity(const QPointF &iconCenterGlobal, bool dragging); // 槽据此发光
    void installed();                  // 图标已落回槽里

private:
    void detach();

    QWidget *m_dialog = nullptr;
    QPointer<EggIcon> m_slot;
    QPointer<FallingIcon> m_falling;
    bool m_out = false;
    int m_clicks = 0;
};

// 页面里的图标（及其槽）
class EggIcon : public QWidget
{
public:
    // 控件比图标大一圈：压扁时向两侧鼓出、回弹时向上越过原高度、松动时倾斜，都画在这圈余量里
    static constexpr int kMarginX = 16;
    static constexpr int kMarginTop = 14;
    static constexpr int kMarginBottom = 16;

    EggIcon(AboutIconEgg *egg, QWidget *parent);
    ~EggIcon() override;

    QRectF iconRect() const; // 图标在控件内的位置（逻辑 px）
    double tilt() const { return m_tilt.x; }  // 当前倾角（弧度）
    double slip() const { return m_slip.x; }  // 松动下滑量（逻辑 px）
    int looseSide() const { return m_side; }
    void syncState();                         // 按控制器状态显示图标 / 空槽
    void setGlow(double glow);                // 掉出去的图标靠近时，槽发光（0..1）
    void seat();                              // 图标装回：压扁 + 光环

    // 自检用
    void pressAt(const QPointF &pos);
    void releaseAt(const QPointF &pos);
    bool isAnimating() const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    bool tick(double dt);
    const QImage &sourceImage(); // 图标原图（物理像素）
    void renderWarp(QImage &out, double dpr);

    QPointer<AboutIconEgg> m_eggGuard;
    AboutIconEgg *m_egg = nullptr;
    QImage m_src;
    double m_srcDpr = 0.0;
    QImage m_warp;
    bool m_pressed = false;
    double m_dentX = 0.5; // 按下点（图标宽度的比例）
    // 形变：塌陷（整体下沉）、按下处凹陷、左右晃（剪切）、表面波纹
    Spring m_squash{230.0, 0.15, 0.0, 0.0012};
    Spring m_dent{300.0, 0.18, 0.0, 0.0012};
    Spring m_wobble{150.0, 0.13, 0.0, 0.004};
    double m_ripple = 0.0;   // 波纹幅度（指数衰减）
    double m_phase = 0.0;    // 波纹相位
    // 松动：倾斜 + 下滑（第 4 下起）
    Spring m_tilt{120.0, 0.28, 0.0, 0.0002};
    Spring m_slip{120.0, 0.30, 0.0, 0.01};
    int m_side = 1;
    // 空槽：发光、装回时的光环
    Spring m_glow{200.0, 0.8, 0.0, 0.002};
    double m_ring = -1.0; // 光环进度 0..1；<0 = 没有
    bool m_showIcon = true;
    SpringDriver *m_driver = nullptr;
};

// 掉出去的图标：独立的顶层小窗（属于设置窗口，模态期间也能点），按物理规律运动
class FallingIcon : public QWidget
{
public:
    FallingIcon(AboutIconEgg *egg, QWidget *owner);

    // 从槽里脱落：中心（全局逻辑坐标）、倾角、初速度（px/s）、角速度（rad/s）
    void launch(const QPointF &center, double angle, const QPointF &velocity, double omega);
    void flyHome(); // 被放回槽附近：吸过去装上
    bool isHoming() const { return m_mode == Homing; }
    bool isSleeping() const { return m_sleeping; }
    QPointF center() const { return m_pos; }
    double angle() const { return m_angle; }
    QPointF velocity() const { return m_vel; }
    double squash() const { return m_squash.x; }

    // 自检用：用全局坐标模拟抓取 / 拖动 / 松手；推进模拟 t 秒（不等计时器）
    void grabAt(const QPointF &global);
    void dragTo(const QPointF &global);
    void releaseAt(const QPointF &global);
    void advance(double seconds);
    QRectF floorBounds() const { return m_bounds; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    enum Mode { Physics, Grab, Homing };
    bool tick(double dt);
    void substep(double h);
    void solveWalls(double h);
    void solveGrab(double h);
    void placeWindow();
    void updateBounds();
    const QImage &iconImage(double dpr);

    AboutIconEgg *m_egg;
    Mode m_mode = Physics;
    QPointF m_pos, m_vel;
    double m_angle = 0.0, m_omega = 0.0;
    QPointF m_grabLocal; // 抓点（图标本地坐标，未旋转）
    QPointF m_target;    // 指针位置
    QRectF m_bounds;     // 活动范围（所在屏幕的工作区：底边 = 任务栏上沿）
    bool m_sleeping = false;
    double m_restTime = 0.0;
    // 撞击压扁：沿接触法线压扁、切向鼓出，锚在接触点一侧
    Spring m_squash{520.0, 0.16, 0.0, 0.0004};
    QPointF m_squashNormal{0.0, -1.0};
    // 回槽：位置 / 角度弹簧
    Spring m_hx{200.0, 0.80, 0.0, 0.05};
    Spring m_hy{200.0, 0.80, 0.0, 0.05};
    Spring m_ha{170.0, 0.82, 0.0, 0.001};
    QImage m_img;
    double m_imgDpr = 0.0;
    int m_side = 0; // 窗口边长（逻辑 px）
    SpringDriver *m_driver = nullptr;
};

#endif // ICON_EGG_H
