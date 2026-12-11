#ifndef SPRING_H
#define SPRING_H

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <functional>

// ─────────────────────────────────────────────────────────────────────────────
// 果冻弹簧：质量为 1 的阻尼谐振子   x'' = −k·(x − target) − c·x'
//
// 阻尼比 ζ = c / (2√k)：ζ < 1 欠阻尼回弹，ζ 越小晃得越久。
// 本程序“比果冻还 Q 弹”的基调取 ζ ≈ 0.22 ~ 0.35（肉眼可见 3~4 次回弹）。
// 积分：2ms 子步的半隐式欧拉——刚度到 900 也稳定，帧间隔抖动不改变轨迹形状。
// 与 QPropertyAnimation+缓动曲线相比，弹簧可以随时改目标而速度连续（不跳变），
// 这正是“连点/来回切换时仍然丝滑”的关键
// ─────────────────────────────────────────────────────────────────────────────
struct Spring
{
    double x = 0.0;      // 当前值
    double v = 0.0;      // 当前速度（单位/秒）
    double target = 0.0; // 目标值
    double k = 400.0;    // 刚度
    double c = 16.0;     // 阻尼
    double eps = 0.001;  // 静止判定阈值（与 x 同量纲）

    Spring() = default;
    Spring(double stiffness, double dampingRatio, double value = 0.0, double restEps = 0.001)
    {
        setParams(stiffness, dampingRatio);
        x = target = value;
        eps = restEps;
    }

    void setParams(double stiffness, double dampingRatio)
    {
        k = stiffness;
        c = 2.0 * dampingRatio * std::sqrt(stiffness);
    }
    void snap(double value)
    {
        x = target = value;
        v = 0.0;
    }
    bool atRest() const { return std::abs(x - target) < eps && std::abs(v) < eps * 8.0; }

    // 推进 dt 秒；返回 true 表示仍在运动
    bool step(double dt)
    {
        if (atRest()) {
            x = target;
            v = 0.0;
            return false;
        }
        const int n = std::max(1, int(std::ceil(dt / 0.002)));
        const double h = dt / n;
        for (int i = 0; i < n; ++i) {
            const double a = -k * (x - target) - c * v;
            v += a * h;
            x += v * h;
        }
        if (atRest()) {
            x = target;
            v = 0.0;
            return false;
        }
        return true;
    }
};

// 线性/缓出补间（透明度这类不该回弹的量）
struct Tween
{
    double from = 0.0, to = 0.0, value = 0.0;
    double duration = 0.15, elapsed = 0.0;
    bool active = false;

    void start(double fromValue, double toValue, double seconds)
    {
        from = fromValue;
        to = toValue;
        value = fromValue;
        duration = std::max(0.001, seconds);
        elapsed = 0.0;
        active = true;
    }
    void snap(double v)
    {
        from = to = value = v;
        active = false;
    }
    // 返回 true 表示仍在进行
    bool step(double dt)
    {
        if (!active)
            return false;
        elapsed += dt;
        const double t = std::min(1.0, elapsed / duration);
        const double e = 1.0 - (1.0 - t) * (1.0 - t); // easeOutQuad
        value = from + (to - from) * e;
        if (t >= 1.0) {
            value = to;
            active = false;
        }
        return active;
    }
};

// 帧驱动：运动期间以约 60fps 回调 tick(dt)；tick 返回 false（全部静止）即自动停表。
// 一个控件一个驱动，静止时零开销
class SpringDriver : public QObject
{
public:
    SpringDriver(QObject *parent, std::function<bool(double)> tick)
        : QObject(parent)
        , m_tick(std::move(tick))
    {
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(15);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            double dt = m_clock.isValid() ? m_clock.restart() / 1000.0 : 0.016;
            dt = std::clamp(dt, 0.001, 0.05); // 卡顿一帧也不让弹簧“爆冲”
            if (!m_tick(dt))
                m_timer.stop();
        });
    }
    void kick()
    {
        if (m_timer.isActive())
            return;
        m_clock.start();
        m_timer.start();
    }
    void stop() { m_timer.stop(); }
    bool isRunning() const { return m_timer.isActive(); }

private:
    std::function<bool(double)> m_tick;
    QTimer m_timer;
    QElapsedTimer m_clock;
};

#endif // SPRING_H
