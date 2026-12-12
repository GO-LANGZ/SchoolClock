#include "icon_egg.h"

#include <QDateTime>
#include <QGuiApplication>
#include <QIcon>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QScreen>

#include <algorithm>
#include <cmath>

#include "glass_backdrop.h"
#include "glass_widgets.h"
#include "logger.h"

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kS = AboutIconEgg::kIconSize;      // 图标边长（逻辑 px）
constexpr double kCornerRatio = 0.215;              // 图标圆角 / 边长（与 app_*.png 的圆角一致）

// —— 物理常数（逻辑 px、秒）——
constexpr double kGravity = 3000.0;      // 重力加速度：约 0.8 秒落下一块 1000px 高的屏幕
constexpr double kRestitution = 0.5;     // 恢复系数：每次弹起约为上一次高度的 1/4
constexpr double kBounceMinSpeed = 140;  // 接近速度低于它时不反弹（静止接触不抖）
constexpr double kFriction = 0.55;       // 库仑摩擦系数
constexpr double kSubstep = 1.0 / 600.0; // 子步长

QImage iconSource(double physSize)
{
    const int px = std::max(1, int(std::lround(physSize)));
    QImage src = QIcon(QStringLiteral(":/assets/icon/app_256.png")).pixmap(QSize(256, 256)).toImage();
    if (src.isNull()) {
        src = QImage(px, px, QImage::Format_ARGB32_Premultiplied);
        src.fill(QColor(80, 120, 220));
    }
    src = src.convertToFormat(QImage::Format_ARGB32_Premultiplied)
              .scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return src;
}

inline QPointF rotate(const QPointF &v, double a)
{
    const double c = std::cos(a), s = std::sin(a);
    return {v.x() * c - v.y() * s, v.x() * s + v.y() * c};
}
inline double cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
inline double dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
inline double len(const QPointF &v) { return std::sqrt(dot(v, v)); }
// ω × r（平面）
inline QPointF crossW(double w, const QPointF &r) { return {-w * r.y(), w * r.x()}; }

double smoothstep(double e0, double e1, double x)
{
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// 预乘像素双线性采样（图外为透明）
inline QRgb sampleBilinear(const QImage &img, double x, double y)
{
    const int w = img.width(), h = img.height();
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    double acc[4] = {0, 0, 0, 0};
    const double wts[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    const int xs[4] = {x0, x0 + 1, x0, x0 + 1};
    const int ys[4] = {y0, y0, y0 + 1, y0 + 1};
    for (int i = 0; i < 4; ++i) {
        if (xs[i] < 0 || ys[i] < 0 || xs[i] >= w || ys[i] >= h || wts[i] <= 0.0)
            continue;
        const QRgb p = reinterpret_cast<const QRgb *>(img.constScanLine(ys[i]))[xs[i]];
        acc[0] += qAlpha(p) * wts[i];
        acc[1] += qRed(p) * wts[i];
        acc[2] += qGreen(p) * wts[i];
        acc[3] += qBlue(p) * wts[i];
    }
    auto c8 = [](double v) { return std::clamp(int(v + 0.5), 0, 255); };
    const int a = c8(acc[0]);
    return qRgba(std::min(c8(acc[1]), a), std::min(c8(acc[2]), a), std::min(c8(acc[3]), a), a);
}

QPainterPath iconPath(const QRectF &r)
{
    QPainterPath path;
    path.addRoundedRect(r, r.width() * kCornerRatio, r.height() * kCornerRatio);
    return path;
}

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 控制器
// ═════════════════════════════════════════════════════════════════════════════
AboutIconEgg::AboutIconEgg(QWidget *dialog)
    : QObject(dialog)
    , m_dialog(dialog)
{
}

AboutIconEgg::~AboutIconEgg()
{
    delete m_falling.data();
}

void AboutIconEgg::setSlot(EggIcon *slot)
{
    m_slot = slot;
    if (slot)
        slot->syncState();
}

bool AboutIconEgg::registerClick()
{
    if (m_out)
        return false;
    ++m_clicks;
    if (m_clicks < kClicksToDrop)
        return false;
    detach();
    return true;
}

QWidget *AboutIconEgg::fallingWindow() const
{
    return (m_out && m_falling && m_falling->isVisible()) ? m_falling.data() : nullptr;
}

QPointF AboutIconEgg::slotCenterGlobal() const
{
    if (!m_slot)
        return {};
    const QRectF r = m_slot->iconRect();
    return QPointF(m_slot->mapToGlobal(QPoint(0, 0))) + r.center();
}

bool AboutIconEgg::slotAvailable() const
{
    return m_slot && m_slot->isVisible() && m_slot->window()->isVisible() && !m_slot->visibleRegion().isEmpty();
}

void AboutIconEgg::proximity(const QPointF &iconCenterGlobal, bool dragging)
{
    if (!m_slot)
        return;
    double glow = 0.0;
    if (dragging && slotAvailable())
        glow = 1.0 - smoothstep(60.0, 260.0, len(iconCenterGlobal - slotCenterGlobal()));
    m_slot->setGlow(glow);
}

void AboutIconEgg::installed()
{
    m_out = false;
    m_clicks = 0;
    if (m_falling) {
        m_falling->hide();
        m_falling->deleteLater();
        m_falling = nullptr;
    }
    if (m_slot) {
        m_slot->setGlow(0.0);
        m_slot->seat();
    }
    Log::info("about", QStringLiteral("icon easter egg: icon put back"));
}

void AboutIconEgg::detach()
{
    if (!m_slot || m_out)
        return;
    // 脱落那一刻的姿态与槽里的图标完全一致（倾角、下滑量），再交给物理
    const QRectF r = m_slot->iconRect();
    const QPointF bottomCenter = QPointF(m_slot->mapToGlobal(QPoint(0, 0))) + QPointF(r.center().x(), r.bottom())
                                 + QPointF(0.0, m_slot->slip());
    const double tilt = m_slot->tilt();
    const QPointF center = bottomCenter + rotate(QPointF(0.0, -kS / 2.0), tilt);
    const int side = m_slot->looseSide();
    auto *rng = QRandomGenerator::global();
    const QPointF vel(side * (150.0 + rng->bounded(60.0)), -(520.0 + rng->bounded(80.0)));
    const double omega = side * (2.4 + rng->bounded(1.2));

    m_out = true;
    if (!m_falling)
        m_falling = new FallingIcon(this, m_dialog);
    m_falling->launch(center, tilt, vel, omega);
    m_slot->syncState();
    Log::info("about", QStringLiteral("icon easter egg: icon fell off"));
}

// ═════════════════════════════════════════════════════════════════════════════
// 页面里的图标
// ═════════════════════════════════════════════════════════════════════════════
EggIcon::EggIcon(AboutIconEgg *egg, QWidget *parent)
    : QWidget(parent)
    , m_eggGuard(egg)
    , m_egg(egg)
{
    setFixedSize(int(kS) + 2 * kMarginX, kMarginTop + int(kS) + kMarginBottom);
    setCursor(Qt::PointingHandCursor);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
    if (egg)
        egg->setSlot(this);
}

EggIcon::~EggIcon() = default;

QRectF EggIcon::iconRect() const
{
    return QRectF(kMarginX, kMarginTop, kS, kS);
}

void EggIcon::syncState()
{
    const bool out = m_eggGuard && m_eggGuard->isOut();
    m_showIcon = !out;
    if (out) {
        m_pressed = false;
        m_squash.snap(0.0);
        m_dent.snap(0.0);
        m_wobble.snap(0.0);
        m_tilt.snap(0.0);
        m_slip.snap(0.0);
        m_ripple = 0.0;
        setCursor(Qt::ArrowCursor);
    } else {
        setCursor(Qt::PointingHandCursor);
        // 重建页面时接上原来的松动程度
        const int n = m_eggGuard ? m_eggGuard->clicks() : 0;
        if (n >= 4) {
            m_tilt.snap(m_side * (n - 3) * 0.045);
            m_slip.snap((n - 3) * 1.6);
        }
    }
    update();
}

void EggIcon::setGlow(double glow)
{
    glow = std::clamp(glow, 0.0, 1.0);
    if (std::abs(m_glow.target - glow) < 1e-4)
        return;
    m_glow.target = glow;
    m_driver->kick();
}

void EggIcon::seat()
{
    m_showIcon = true;
    setCursor(Qt::PointingHandCursor);
    m_tilt.snap(0.0);
    m_slip.snap(0.0);
    m_dent.snap(0.0);
    m_squash.snap(0.0);
    m_squash.v = 3.4; // 被按进槽里：压扁再 Q 弹
    m_wobble.v = (QRandomGenerator::global()->bounded(2) ? 1.0 : -1.0) * 2.2;
    m_ripple = 0.035;
    m_phase = 0.0;
    m_dentX = 0.5;
    m_ring = 0.0;
    m_driver->kick();
    update();
}

void EggIcon::pressAt(const QPointF &pos)
{
    if (!m_showIcon)
        return;
    m_pressed = true;
    m_dentX = std::clamp((pos.x() - kMarginX) / kS, 0.12, 0.88);
    const int n = m_eggGuard ? m_eggGuard->clicks() : 0;
    m_squash.target = 0.19 + 0.014 * n; // 越点越“软”
    m_dent.target = 0.15;
    m_wobble.v += (m_dentX - 0.5) * -2.5;
    m_driver->kick();
}

void EggIcon::releaseAt(const QPointF &pos)
{
    Q_UNUSED(pos)
    if (!m_pressed)
        return;
    m_pressed = false;
    m_squash.target = 0.0;
    m_dent.target = 0.0;
    // 松手：回弹越过原高度、表面荡开波纹、左右晃
    m_ripple = 0.055;
    m_phase = 0.0;
    const double sign = m_dentX < 0.5 ? 1.0 : -1.0;
    m_wobble.v += sign * (3.0 + 6.0 * std::abs(m_dentX - 0.5)) + (QRandomGenerator::global()->bounded(2.0) - 1.0);
    m_driver->kick();
    if (!m_eggGuard)
        return;
    if (m_eggGuard->clicks() == 3)
        m_side = m_dentX < 0.5 ? 1 : -1; // 从被按的那一侧往另一侧歪
    if (m_eggGuard->registerClick())
        return; // 第 7 下：已脱落（syncState 换成空槽）
    const int n = m_eggGuard->clicks();
    if (n >= 4) {
        m_tilt.target = m_side * (n - 3) * 0.045; // 每下约 2.6°
        m_slip.target = (n - 3) * 1.6;
        m_tilt.v += m_side * 0.9; // 歪过去时先晃一下
    }
}

bool EggIcon::isAnimating() const
{
    return m_driver->isRunning();
}

bool EggIcon::tick(double dt)
{
    bool moving = false;
    moving |= m_squash.step(dt);
    moving |= m_dent.step(dt);
    moving |= m_wobble.step(dt);
    moving |= m_tilt.step(dt);
    moving |= m_slip.step(dt);
    moving |= m_glow.step(dt);
    if (m_ripple > 0.0005) {
        m_ripple *= std::exp(-2.6 * dt);
        m_phase += 17.0 * dt;
        moving = true;
    } else {
        m_ripple = 0.0;
    }
    if (m_ring >= 0.0) {
        m_ring += dt / 0.7;
        if (m_ring >= 1.0)
            m_ring = -1.0;
        moving = true;
    }
    if (!m_showIcon && m_glow.x > 0.01)
        moving = true; // 空槽发光时一直呼吸
    if (m_pressed)
        moving = true;
    update();
    return moving;
}

const QImage &EggIcon::sourceImage()
{
    const double dpr = devicePixelRatioF();
    if (m_src.isNull() || std::abs(m_srcDpr - dpr) > 1e-6) {
        m_src = iconSource(kS * dpr);
        m_srcDpr = dpr;
    }
    return m_src;
}

void EggIcon::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::ScreenChangeInternal || event->type() == QEvent::DevicePixelRatioChange)
        m_src = QImage();
}

// 逐像素反向映射：画布上每个像素去原图里找“它是从哪里被挤过来的”。
// 列高度按“塌陷 + 按下处高斯凹陷 + 表面波纹”逐列压低，被挤掉的体积向两侧鼓出，
// 越往上被晃（剪切）得越多——底边始终贴着槽底
void EggIcon::renderWarp(QImage &out, double dpr)
{
    const QImage &src = sourceImage();
    const int sp = src.width();
    const QSize outSize(std::max(1, int(std::ceil(width() * dpr))), std::max(1, int(std::ceil(height() * dpr))));
    if (out.size() != outSize || out.format() != QImage::Format_ARGB32_Premultiplied)
        out = QImage(outSize, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);

    const double ox = kMarginX * dpr;
    const double baseY = (kMarginTop + kS) * dpr;
    const double squash = m_squash.x, dent = m_dent.x, wobble = m_wobble.x;
    const double meanTop = 1.0 - squash - dent * 0.33;
    const double bulgeAmount = std::clamp((1.0 - meanTop) * 0.8, -0.18, 0.45);

    // 逐列的顶高（只与 x 有关）
    std::vector<double> topOf(out.width());
    for (int X = 0; X < out.width(); ++X) {
        const double xn = (X + 0.5 - ox) / sp;
        const double dx = xn - m_dentX;
        const double center = 1.0 - 4.0 * (xn - 0.5) * (xn - 0.5);
        double top = 1.0 - squash * (0.8 + 0.2 * center) - dent * std::exp(-(dx * dx) / (0.26 * 0.26))
                     + m_ripple * std::sin(22.0 * dx - m_phase) * std::exp(-2.2 * std::abs(dx));
        topOf[X] = std::clamp(top, 0.3, 1.45);
    }
    for (int Y = 0; Y < out.height(); ++Y) {
        const double h = baseY - (Y + 0.5);
        if (h <= 0.0)
            continue;
        QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(Y));
        for (int X = 0; X < out.width(); ++X) {
            const double hs = h / topOf[X];
            if (hs >= sp)
                continue;
            const double t = hs / sp;
            const double bw = std::clamp(1.0 + bulgeAmount * (0.55 + 0.45 * std::sin(kPi * t)), 0.8, 1.5);
            const double shear = wobble * sp * 0.10 * std::pow(t, 1.6);
            const double u = X + 0.5 - ox;
            const double us = sp / 2.0 + (u - sp / 2.0 - shear) / bw;
            if (us < -1.0 || us > sp + 1.0)
                continue;
            line[X] = sampleBilinear(src, us, sp - hs);
        }
    }
}

void EggIcon::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const GlassTheme &theme = glassThemeOf(this);
    const QRectF ir = iconRect();

    if (!m_showIcon) {
        // 空槽：微微凹下去的圆角方块 + 虚线轮廓；掉出去的图标被拖近时发光、呼吸
        const QPainterPath slot = iconPath(ir.adjusted(1.5, 1.5, -1.5, -1.5));
        QLinearGradient inset(ir.topLeft(), ir.bottomLeft());
        inset.setColorAt(0.0, QColor(0, 0, 0, theme.dark ? 70 : 34));
        inset.setColorAt(1.0, QColor(0, 0, 0, theme.dark ? 30 : 12));
        p.fillPath(slot, inset);
        const double glow = m_glow.x;
        if (glow > 0.01) {
            const double breathe = 0.75 + 0.25 * std::sin(QDateTime::currentMSecsSinceEpoch() / 160.0);
            QColor accent = theme.accent;
            for (int i = 0; i < 6; ++i) {
                QColor c = accent;
                c.setAlphaF(std::clamp(glow * breathe * 0.22 * (1.0 - i / 6.0), 0.0, 1.0));
                p.setPen(QPen(c, 2.0));
                p.setBrush(Qt::NoBrush);
                p.drawPath(iconPath(ir.adjusted(-i * 1.6, -i * 1.6, i * 1.6, i * 1.6)));
            }
            QColor fill = accent;
            fill.setAlphaF(0.16 * glow * breathe);
            p.fillPath(slot, fill);
        }
        QColor dash = glow > 0.01 ? theme.accent : theme.textTertiary;
        dash.setAlphaF(std::clamp(0.55 + 0.45 * glow, 0.0, 1.0));
        QPen pen(dash, 1.4);
        pen.setDashPattern({4.0, 3.5});
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawPath(slot);
        return;
    }

    const double dpr = devicePixelRatioF();
    const bool deformed = std::abs(m_squash.x) > 1e-4 || std::abs(m_dent.x) > 1e-4 || std::abs(m_wobble.x) > 1e-4
                          || m_ripple > 1e-4;
    // 松动：绕底边中点倾斜、往下滑
    p.save();
    const QPointF pivot(ir.center().x(), ir.bottom());
    p.translate(pivot + QPointF(0.0, m_slip.x));
    p.rotate(m_tilt.x * 180.0 / kPi);
    p.translate(-pivot);
    if (deformed) {
        renderWarp(m_warp, dpr);
        p.drawImage(QPointF(0, 0), m_warp);
    } else {
        QImage src = sourceImage();
        src.setDevicePixelRatio(dpr);
        p.drawImage(ir.topLeft(), src);
    }
    p.restore();

    if (m_ring >= 0.0) {
        // 装回：一圈光环从槽边荡开
        const double e = 1.0 - std::pow(1.0 - m_ring, 3.0);
        QColor c = theme.accent;
        c.setAlphaF(std::clamp((1.0 - m_ring) * 0.85, 0.0, 1.0));
        p.setPen(QPen(c, 1.0 + 2.5 * (1.0 - m_ring)));
        p.setBrush(Qt::NoBrush);
        const double grow = 2.0 + 11.0 * e;
        p.drawPath(iconPath(ir.adjusted(-grow, -grow, grow, grow)));
    }
}

void EggIcon::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_showIcon && iconRect().adjusted(-4, -6, 4, 4).contains(event->position())) {
        pressAt(event->position());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void EggIcon::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_pressed) {
        releaseAt(event->position());
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

// ═════════════════════════════════════════════════════════════════════════════
// 掉出去的图标（刚体）
//
// 形状：圆角方块 = 四个圆角圆（圆心在内缩方块的四角，半径 = 圆角半径）的凸包。
// 与墙（地面 / 屏幕左右边）接触的总是某个圆角圆的最外点，所以碰撞检测就是“圆心到墙的距离 < 半径”。
// 每个子步：重力 → 顺序冲量（法向：带恢复系数的目标速度，累计冲量不为负；切向：库仑摩擦）→
// 积分 → 位置投影消除穿透。质量 1，转动惯量 = 方块 S²/6
// ═════════════════════════════════════════════════════════════════════════════
FallingIcon::FallingIcon(AboutIconEgg *egg, QWidget *owner)
    : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowStaysOnTopHint
                         | Qt::WindowDoesNotAcceptFocus)
    , m_egg(egg)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_DeleteOnClose);
    setCursor(Qt::OpenHandCursor);
    setWindowTitle(QStringLiteral("SchoolClock"));
    m_side = int(std::ceil(kS * 1.75));
    setFixedSize(m_side, m_side);
    m_driver = new SpringDriver(this, [this](double dt) { return tick(dt); });
}

void FallingIcon::launch(const QPointF &center, double angle, const QPointF &velocity, double omega)
{
    m_mode = Physics;
    m_pos = center;
    m_vel = velocity;
    m_angle = angle;
    m_omega = omega;
    m_sleeping = false;
    m_restTime = 0.0;
    m_squash.snap(0.0);
    updateBounds();
    placeWindow();
    show();
    m_driver->kick();
}

void FallingIcon::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // 与设置窗口一样对捕获不可见：否则设置窗口的实时玻璃会把它抓进去，在它身后拖出一个虚影
    GlassBackdrop::setExcludedFromCapture(this, true);
}

void FallingIcon::updateBounds()
{
    QScreen *s = QGuiApplication::screenAt(m_pos.toPoint());
    if (!s && m_bounds.isValid())
        return; // 被抛到屏幕外（上方）：沿用原来那块屏幕
    if (!s)
        s = screen() ? screen() : QGuiApplication::primaryScreen();
    if (!s)
        return;
    const QRect a = s->availableGeometry();
    m_bounds = QRectF(a.x(), a.y(), a.width(), a.height());
}

const QImage &FallingIcon::iconImage(double dpr)
{
    if (m_img.isNull() || std::abs(m_imgDpr - dpr) > 1e-6) {
        m_img = iconSource(kS * dpr);
        m_img.setDevicePixelRatio(dpr);
        m_imgDpr = dpr;
    }
    return m_img;
}

void FallingIcon::grabAt(const QPointF &global)
{
    m_mode = Grab;
    m_sleeping = false;
    m_restTime = 0.0;
    m_grabLocal = rotate(global - m_pos, -m_angle);
    // 抓点限制在图标内（按在透明边角外沿时也抓在边上）
    const double lim = kS / 2.0;
    m_grabLocal = QPointF(std::clamp(m_grabLocal.x(), -lim, lim), std::clamp(m_grabLocal.y(), -lim, lim));
    m_target = global;
    setCursor(Qt::ClosedHandCursor);
    m_driver->kick();
}

void FallingIcon::dragTo(const QPointF &global)
{
    if (m_mode != Grab)
        return;
    m_target = global;
    m_driver->kick();
}

void FallingIcon::releaseAt(const QPointF &global)
{
    if (m_mode != Grab)
        return;
    m_target = global;
    m_mode = Physics;
    setCursor(Qt::OpenHandCursor);
    // 甩出去的速度设个上限（指针瞬移时不至于飞出天际）
    const double sp = len(m_vel);
    if (sp > 4200.0)
        m_vel *= 4200.0 / sp;
    m_omega = std::clamp(m_omega, -30.0, 30.0);
    updateBounds();
    // 在槽附近“放下”才装回：慢慢松手（< 1200 px/s），或者几乎正对着槽；从槽旁边甩过去不算
    if (m_egg->slotAvailable()) {
        const double dist = len(m_pos - m_egg->slotCenterGlobal());
        if ((dist < 95.0 && len(m_vel) < 1200.0) || dist < 36.0) {
            flyHome();
            return;
        }
    }
    m_egg->proximity(m_pos, false);
    m_driver->kick();
}

void FallingIcon::flyHome()
{
    m_mode = Homing;
    m_sleeping = false;
    const QPointF goal = m_egg->slotCenterGlobal();
    m_hx.x = m_pos.x();
    m_hx.v = m_vel.x();
    m_hx.target = goal.x();
    m_hy.x = m_pos.y();
    m_hy.v = m_vel.y();
    m_hy.target = goal.y();
    // 转正：转到最近的“正立”角度（不多转圈）
    m_ha.x = m_angle;
    m_ha.v = m_omega;
    m_ha.target = std::round(m_angle / (2.0 * kPi)) * 2.0 * kPi;
    m_egg->proximity(goal, true);
    setCursor(Qt::ArrowCursor);
    m_driver->kick();
}

void FallingIcon::advance(double seconds)
{
    while (seconds > 1e-9 && m_egg->isOut()) { // 装回去以后本窗口即将删除：不再推进
        const double dt = std::min(seconds, 1.0 / 60.0);
        tick(dt);
        seconds -= dt;
    }
}

void FallingIcon::solveGrab(double h)
{
    // 软约束“鼠标关节”（Box2D MouseJoint 的写法）：抓点被一根约 5Hz、阻尼比 0.75 的弹簧拉向指针。
    // 抓点不在质心时，重力让图标绕抓点摆向下方——像真的捏着一角提起来
    const QPointF r = rotate(m_grabLocal, m_angle);
    const QPointF p = m_pos + r;
    const QPointF C = p - m_target;
    const QPointF vp = m_vel + crossW(m_omega, r);
    const double inertia = kS * kS / 6.0;
    const double omega0 = 2.0 * kPi * 5.0;
    const double k = omega0 * omega0, c = 2.0 * 0.75 * omega0;
    const double gamma = 1.0 / (h * (c + h * k));
    const double beta = h * k / (c + h * k);
    const double k11 = 1.0 + r.y() * r.y() / inertia + gamma;
    const double k12 = -r.x() * r.y() / inertia;
    const double k22 = 1.0 + r.x() * r.x() / inertia + gamma;
    const double det = k11 * k22 - k12 * k12;
    if (std::abs(det) < 1e-12)
        return;
    const QPointF rhs = -(vp + C * (beta / h));
    QPointF imp((k22 * rhs.x() - k12 * rhs.y()) / det, (-k12 * rhs.x() + k11 * rhs.y()) / det);
    const double maxImp = 40.0 * kGravity * h;
    const double il = len(imp);
    if (il > maxImp)
        imp *= maxImp / il;
    m_vel += imp;
    m_omega += cross(r, imp) / inertia;
    m_omega *= std::exp(-2.5 * h); // 手里的东西不会一直转
}

void FallingIcon::solveWalls(double h)
{
    Q_UNUSED(h)
    const double inertia = kS * kS / 6.0;
    const double rc = kS * kCornerRatio;
    const double a = kS / 2.0 - rc;
    struct Contact
    {
        QPointF n, r;
        double target = 0.0; // 目标法向速度（反弹）
        double jn = 0.0, jt = 0.0;
    };
    Contact contacts[12];
    int count = 0;
    const QPointF corners[4] = {{-a, -a}, {a, -a}, {a, a}, {-a, a}};
    const struct
    {
        QPointF n;
        double plane; // 墙在法线方向上的位置：点 q 到墙的距离 = dot(q, n) − plane
    } walls[3] = {
        {{0.0, -1.0}, -(m_bounds.bottom())},
        {{1.0, 0.0}, m_bounds.left()},
        {{-1.0, 0.0}, -(m_bounds.right())},
    };
    double hardest = 0.0;
    QPointF hardestNormal(0.0, -1.0);
    for (const auto &w : walls) {
        for (const QPointF &corner : corners) {
            const QPointF c = m_pos + rotate(corner, m_angle);
            const double d = dot(c, w.n) - w.plane;
            if (d > rc + 0.5)
                continue;
            Contact &ct = contacts[count++];
            ct.n = w.n;
            ct.r = c - w.n * rc - m_pos;
            const double vn = dot(m_vel + crossW(m_omega, ct.r), w.n);
            ct.target = vn < -kBounceMinSpeed ? -kRestitution * vn : 0.0;
            if (vn < -hardest) {
                hardest = -vn;
                hardestNormal = w.n;
            }
        }
    }
    if (count == 0)
        return;
    for (int iter = 0; iter < 8; ++iter) {
        for (int i = 0; i < count; ++i) {
            Contact &ct = contacts[i];
            const QPointF t(-ct.n.y(), ct.n.x());
            // 法向
            QPointF vp = m_vel + crossW(m_omega, ct.r);
            const double rn = cross(ct.r, ct.n);
            const double kn = 1.0 + rn * rn / inertia;
            double dj = (ct.target - dot(vp, ct.n)) / kn;
            const double jn0 = ct.jn;
            ct.jn = std::max(0.0, jn0 + dj);
            dj = ct.jn - jn0;
            m_vel += ct.n * dj;
            m_omega += rn * dj / inertia;
            // 切向（库仑摩擦：|jt| ≤ μ·jn）
            vp = m_vel + crossW(m_omega, ct.r);
            const double rt = cross(ct.r, t);
            const double kt = 1.0 + rt * rt / inertia;
            double djt = -dot(vp, t) / kt;
            const double jt0 = ct.jt;
            ct.jt = std::clamp(jt0 + djt, -kFriction * ct.jn, kFriction * ct.jn);
            djt = ct.jt - jt0;
            m_vel += t * djt;
            m_omega += rt * djt / inertia;
        }
    }
    // 撞得够重：沿法线压扁（果冻），幅度随撞击速度
    if (hardest > 260.0) {
        m_squashNormal = hardestNormal;
        m_squash.v = std::max(m_squash.v, std::min(hardest, 3200.0) * 0.0012);
    }
}

void FallingIcon::substep(double h)
{
    m_vel.ry() += kGravity * h;
    if (m_mode == Grab) {
        solveGrab(h);
        m_vel *= std::exp(-0.8 * h);
    } else {
        m_vel *= std::exp(-0.05 * h); // 空气阻力（很小）
        m_omega *= std::exp(-0.25 * h);
    }
    solveWalls(h);
    m_pos += m_vel * h;
    m_angle += m_omega * h;

    // 位置投影：把穿进墙里的部分推出来（不改速度）
    const double rc = kS * kCornerRatio;
    const double a = kS / 2.0 - rc;
    const QPointF corners[4] = {{-a, -a}, {a, -a}, {a, a}, {-a, a}};
    double maxBottom = -1e9, minLeft = 1e9, maxRight = -1e9;
    for (const QPointF &corner : corners) {
        const QPointF c = m_pos + rotate(corner, m_angle);
        maxBottom = std::max(maxBottom, c.y() + rc);
        minLeft = std::min(minLeft, c.x() - rc);
        maxRight = std::max(maxRight, c.x() + rc);
    }
    if (maxBottom > m_bounds.bottom())
        m_pos.ry() -= maxBottom - m_bounds.bottom();
    if (minLeft < m_bounds.left())
        m_pos.rx() += m_bounds.left() - minLeft;
    if (maxRight > m_bounds.right())
        m_pos.rx() -= maxRight - m_bounds.right();

    // 静止判定：贴地、几乎不动、持续一小会儿 → 睡眠（停表，零开销）
    if (m_mode == Physics) {
        const bool onFloor = maxBottom > m_bounds.bottom() - 1.0;
        if (onFloor && len(m_vel) < 6.0 && std::abs(m_omega) < 0.08) {
            m_restTime += h;
            if (m_restTime > 0.35) {
                m_sleeping = true;
                m_vel = QPointF();
                m_omega = 0.0;
            }
        } else {
            m_restTime = 0.0;
        }
    }
}

bool FallingIcon::tick(double dt)
{
    bool running = true;
    if (m_mode == Homing) {
        // 槽可能随设置窗口移动：每帧取最新位置
        if (m_egg->slotAvailable()) {
            const QPointF goal = m_egg->slotCenterGlobal();
            m_hx.target = goal.x();
            m_hy.target = goal.y();
        }
        // 很近时“咔哒”吸住：刚度加大
        const double dist = len(QPointF(m_hx.x - m_hx.target, m_hy.x - m_hy.target));
        if (dist < 18.0) {
            m_hx.setParams(520.0, 0.86);
            m_hy.setParams(520.0, 0.86);
        }
        const bool mx = m_hx.step(dt), my = m_hy.step(dt), ma = m_ha.step(dt);
        m_squash.step(dt);
        m_pos = QPointF(m_hx.x, m_hy.x);
        m_angle = m_ha.x;
        if ((!mx && !my && !ma) || (dist < 0.6 && std::abs(m_ha.x - m_ha.target) < 0.004)) {
            m_hx.setParams(200.0, 0.80);
            m_hy.setParams(200.0, 0.80);
            m_mode = Physics;
            placeWindow();
            m_egg->installed(); // 本窗口随即被删除
            return false;
        }
    } else if (!m_sleeping) {
        const int n = std::max(1, int(std::ceil(dt / kSubstep)));
        for (int i = 0; i < n; ++i)
            substep(dt / n);
        if (m_mode == Physics)
            updateBounds(); // 从一块屏幕翻到另一块：按新屏幕的工作区算地面
        m_egg->proximity(m_pos, m_mode == Grab);
    }
    const bool squashing = m_squash.step(dt);
    placeWindow();
    update();
    if (m_mode == Physics && m_sleeping && !squashing)
        running = false;
    return running;
}

void FallingIcon::placeWindow()
{
    const QPoint tl(int(std::floor(m_pos.x() - m_side / 2.0)), int(std::floor(m_pos.y() - m_side / 2.0)));
    if (pos() != tl)
        move(tl);
}

void FallingIcon::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double dpr = devicePixelRatioF();
    const QImage &img = iconImage(dpr);
    // 本窗口左上角落在整数逻辑坐标上，图标中心的小数部分在这里补上（亚像素平滑移动）
    p.translate(m_pos - QPointF(pos()));

    // 压扁：沿接触法线压、切向鼓（体积大致守恒），锚在贴墙的那一侧
    const double s = std::clamp(m_squash.x, -0.16, 0.32);
    if (std::abs(s) > 1e-4) {
        const QPointF n = m_squashNormal;
        const double nAngle = std::atan2(n.y(), n.x()) * 180.0 / kPi;
        const QPointF anchor = -n * (kS / 2.0);
        p.translate(anchor);
        p.rotate(nAngle);
        p.scale(1.0 - s, 1.0 / (1.0 - s * 0.85));
        p.rotate(-nAngle);
        p.translate(-anchor);
    }
    p.rotate(m_angle * 180.0 / kPi);
    p.drawImage(QPointF(-kS / 2.0, -kS / 2.0), img);
}

void FallingIcon::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || m_mode == Homing) {
        QWidget::mousePressEvent(event);
        return;
    }
    grabAt(event->globalPosition());
    event->accept();
}

void FallingIcon::mouseMoveEvent(QMouseEvent *event)
{
    if (m_mode == Grab) {
        dragTo(event->globalPosition());
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void FallingIcon::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_mode == Grab) {
        releaseAt(event->globalPosition());
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}
