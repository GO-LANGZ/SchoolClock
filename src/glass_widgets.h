#ifndef GLASS_WIDGETS_H
#define GLASS_WIDGETS_H

#include <QAbstractButton>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QFrame>
#include <QGraphicsEffect>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QTimer>

#include <functional>
#include <vector>

#include "glass_backdrop.h"
#include "liquid_lens.h"
#include "spring.h"

class QVBoxLayout;

// ═════════════════════════════════════════════════════════════════════════════
// 液态玻璃 UI 套件
//
// 设计（参照 macOS 26 系统设置 + iOS 26 控制中心）：
//  · 窗口 —— 一整块玻璃：身后画面实时磨砂（DXGI 桌面复制，后面放视频它就实时映出），
//            提饱和、按身后亮度自适应浅/深色；边缘一圈双弧高光 + 柔和投影
//  · 内容 —— 不再“玻璃套玻璃”：分组是平整的半透明底，组内细分隔线
//  · 只有能点的东西是液态玻璃透镜：按钮、下拉、开关旋钮、导航选中胶囊、关闭按钮——
//            折射身后、双弧高光、按压时透镜鼓起，果冻弹簧回弹
//  · 浮在窗口上的弹层 / 子窗口也是玻璃：身后 = 本窗口此刻的样子（同样实时）
// ═════════════════════════════════════════════════════════════════════════════

// ── 主题 ────────────────────────────────────────────────────────────────────
struct GlassTheme
{
    bool dark = false;
    QColor tintColor; // 面板着色（浓度由 GlassDialog 按身后亮度实时调节）
    QColor text, textSecondary, textTertiary, textDisabled;
    QColor accent, accentText, green, red;
    QColor separator;
    QColor groupFill, groupStroke, controlTint, hoverFill;
    QColor fieldFill, fieldFillDisabled, fieldBorder, fieldFocus;
    QColor switchOff;
    QColor shadow;
    QColor popupTint;
    QColor scroll, scrollHover;
    double specular = 0.85;

    static GlassTheme make(bool dark);
};

class GlassDialog;

QString glassStyleSheet(const GlassTheme &t);
// 控件所在的玻璃窗（沿父链找；弹层窗口也能找到）
GlassDialog *glassDialogOf(const QWidget *w);
// 控件所在玻璃窗的当前主题
const GlassTheme &glassThemeOf(const QWidget *w);
// 控件身后的磨砂画面（以控件本地逻辑坐标给出）；version：玻璃窗身后画面版本号
LiquidLens::Source glassBackdropFor(const QWidget *w, quint64 *version = nullptr);
// 控件身后“已经叠上去”的颜色层（窗口面板着色 + 所在分组底色），用作透镜的 underTint
QColor glassUnderTintFor(const QWidget *w);

// 矢量小图标：在给定矩形内用给定颜色绘制
using GlassGlyph = std::function<void(QPainter &, const QRectF &, const QColor &)>;
namespace GlassGlyphs {
GlassGlyph refresh(); // 循环箭头（立即更改 / 立即同步）
GlassGlyph shield();  // 盾牌（高优先级）
GlassGlyph plus();
GlassGlyph gear();
GlassGlyph power();    // 电源（退出程序）
GlassGlyph recenter(); // 准星（重置位置）
GlassGlyph folder();   // 文件夹（打开 / 选择文件夹）
GlassGlyph document(); // 文档（打开日志）
GlassGlyph leaf();     // 叶子（精简模式）
} // namespace GlassGlyphs

// 透镜结果缓存：样式、尺寸、采样位置、以及“控件身后那一小块画面的像素”都没变就直接复用——
// 身后放视频时，只有视频后面的控件会重算
class LensCache
{
public:
    const QImage &render(const QWidget *w, const QRectF &body, const LiquidLens::Style &style);

private:
    QImage m_img;
    quint64 m_key = 0;
};

// ── 果冻变换效果：缩放（可非等比，用于压扁/拉伸）+ 平移 + 透明度 + 流光 ─────────────
class JellyEffect : public QGraphicsEffect
{
public:
    explicit JellyEffect(QObject *parent = nullptr);
    void setParams(qreal sx, qreal sy, const QPointF &translate, qreal opacity);
    void setAnchor(const QPointF &relative);
    void setSheen(qreal pos, const QRectF &rect, qreal radius);

protected:
    void draw(QPainter *painter) override;

private:
    qreal m_sx = 1.0, m_sy = 1.0, m_opacity = 1.0;
    QPointF m_translate;
    QPointF m_anchor{0.5, 0.5};
    qreal m_sheen = -1.0;
    QRectF m_sheenRect;
    qreal m_sheenRadius = 0.0;
};

// ── 玻璃窗基类 ──────────────────────────────────────────────────────────────
class GlassFrame;
class GlassToast;

class GlassDialog : public QDialog
{
    Q_OBJECT

public:
    GlassDialog(QWidget *parent, const QSize &cardSize, int cornerRadius = 28);
    ~GlassDialog() override;

    QWidget *card() const { return m_card; }
    const GlassTheme &theme() const { return m_theme; }
    const GlassBackdrop &backdrop() const { return m_backdrop; }
    quint64 glassVersion() const { return m_glassVersion; }
    // 面板当前着色（含浓度）
    QColor panelTint() const;
    // 窗口内任意控件身后的磨砂画面（控件本地逻辑坐标）
    LiquidLens::Source backdropFor(const QWidget *w) const;

    // 浮在本窗口之上的弹层 / 子玻璃窗：登记后，实时取帧区域会把它们也覆盖进来，
    // 它们自己不会被抓进玻璃（实时模式下设为对捕获不可见）
    void addOverlay(QWidget *window);
    void removeOverlay(QWidget *window);
    void overlayMoved();
    // 本窗口某块区域“此刻的样子”（身后磨砂 + 面板 + 全部内容）再磨砂一次——
    // 弹层 / 子玻璃窗用它当自己的身后：与本窗口同步实时更新
    LiveCapture::Frame frameForOverlay(const QRect &regionPhys, double frostSigmaPhys);

    // 实时玻璃：身后画面随屏幕实时更新（代价：本窗口对截图 / 录屏不可见）。默认开
    void setLiveGlass(bool on);
    bool liveGlass() const { return m_liveWanted; }
    bool isLive() const { return m_liveRunning; }

    void setDragHandle(QWidget *handle);
    void shake();                                       // “不行”果冻摇头
    void toast(const QString &text, bool error = false); // 顶部玻璃提示
    void jellyIn(QWidget *w, qreal fromDy, qreal fromScale = 0.96);
    void done(int r) override; // 关闭先播果冻收起，再真正关闭

signals:
    void themeChanged();
    void glassUpdated(); // 身后画面 / 主题更新了（弹层与子玻璃窗据此刷新自己的身后）

protected:
    virtual void applyTheme();
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void moveEvent(QMoveEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class GlassFrame;
    double frostSigmaPhys() const;
    QRect cardRectPhys() const;
    QRect neededRegionPhys() const;
    QList<QWidget *> overlayWindows() const;
    void updateLiveRegion(bool force);
    void startLive();
    void stopLive();
    void onLiveFrame();
    bool recaptureStatic();
    void refreshFromParent();
    void backdropChanged();
    void ensureContentLayer();
    void setExcluded(bool on);
    void evaluateTheme(bool force);
    bool tickJelly(double dt);
    void ensureEffect();
    void applyEffectParams();

    GlassFrame *m_frame = nullptr;
    QWidget *m_card = nullptr;
    GlassToast *m_toast = nullptr;
    QWidget *m_dragHandle = nullptr;
    QPoint m_dragOffset;
    QPoint m_dragPressPos;
    bool m_dragging = false;
    bool m_dragMoved = false;
    GlassBackdrop m_backdrop;
    quint64 m_glassVersion = 0;
    quint64 m_lastSeq = 0;
    GlassTheme m_theme;
    QString m_styleSheet;
    int m_radius = 28;

    // 身后画面来源
    QPointer<GlassDialog> m_glassParent; // 子玻璃窗：身后 = 父玻璃窗的样子
    bool m_liveWanted = true;
    bool m_liveRunning = false;
    bool m_excluded = false;
    QRect m_liveRegion;
    QList<QPointer<QWidget>> m_overlays;
    QImage m_contentLayer; // 本窗口内容（不含面板），给弹层 / 子窗口当身后
    bool m_contentDirty = true;
    QObject *m_popupWatcher = nullptr; // 实时模式：本程序弹出的菜单 / 提示框也设为对捕获不可见
    QTimer m_staticTimer;              // 静态模式：定时重抓
    QTimer m_parentTimer;              // 子玻璃窗：父窗更新后合并刷新
    QTimer m_moveTimer;                // 静态模式：拖动停下后重抓

    // 自适应着色（亮度时间平滑 + 迟滞 + 最短停留 + 浓度死区，播视频时不闪、不白白重绘）
    QElapsedTimer m_clock;
    double m_lumaEma = -1.0;
    double m_sdEma = 0.0;
    qint64 m_lumaStamp = 0;
    qint64 m_lastFlip = -100000;
    double m_tint = 0.4;
    QTimer m_settleTimer; // 身后不再出帧时，让平滑后的亮度继续收敛到位

    QPointer<JellyEffect> m_effect;
    SpringDriver *m_driver = nullptr;
    Spring m_scale{300.0, 0.30, 1.0, 0.0004};
    Spring m_wobble{520.0, 0.20, 0.0, 0.0004};
    Spring m_shakeX{900.0, 0.15, 0.0, 0.05};
    Tween m_opacity;
    double m_sheen = -1.0;
    double m_sheenClock = -1.0;
    bool m_opened = false;
    bool m_closing = false;
    int m_doneCode = 0;
};

// ── 侧栏导航：彩色图标方块 + 玻璃选中胶囊（滑动时抬起成放大镜）──────────────────
// 按住胶囊可以上下拖动：胶囊跟手滑动（首尾橡皮筋），经过哪一项就实时切到哪一页，
// 松手吸附到所在项并 Q 弹回弹
class GlassNav : public QWidget
{
    Q_OBJECT

public:
    enum Icon {
        IconPower, IconClock, IconAppearance, IconDrop, IconCalendar, IconHourglass, IconText, IconGear,
        IconGlass, IconLog, IconReset, IconInfo
    };

    explicit GlassNav(QWidget *parent = nullptr);
    void addItem(const QString &text, Icon icon);
    int currentRow() const { return m_current; }
    void setCurrentRow(int row);
    bool isDragging() const { return m_dragging; }

signals:
    void currentRowChanged(int row);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    QSize sizeHint() const override;

private:
    QRectF itemRect(int row) const;
    double rowCenter(int row) const;
    int rowAt(const QPointF &pos) const;
    bool tick(double dt);
    void dragTo(double y);
    void setHoverRow(int row);
    void paintItem(QPainter &p, int row, const QColor &textColor, bool bold) const;
    const QImage &baseImage();

    struct Item
    {
        QString text;
        Icon icon;
        Spring hover{420.0, 0.45, 0.0, 0.003};
    };
    std::vector<Item> m_items;
    int m_current = -1;
    int m_hoverRow = -1;
    double m_dir = 1.0;
    bool m_dragArmed = false;  // 左键按在某一项上（移动超过阈值即进入拖动）
    bool m_dragging = false;   // 正在上下拖动胶囊
    double m_pressY = 0.0;
    double m_grabOffset = 0.0; // 胶囊中心 − 指针：拖动时保持按下时的相对位置，不跳
    Spring m_pillY{340.0, 0.30, 0.0, 0.05};
    Spring m_deform{520.0, 0.22, 0.0, 0.0005};
    Spring m_press{520.0, 0.55, 0.0, 0.002};
    SpringDriver *m_driver = nullptr;
    QImage m_base;
    quint64 m_baseKey = 0;
    QImage m_pillStatic;
    quint64 m_pillKey = 0;
};

// ── 分组：平整的半透明底，组内细分隔线（iOS / macOS 设置的分组列表）─────────────
class GlassGroup : public QFrame
{
public:
    static constexpr int kRadius = 12;
    explicit GlassGroup(QWidget *parent = nullptr);
    QVBoxLayout *rows() const { return m_rows; }
    void addRow(QWidget *row);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QVBoxLayout *m_rows = nullptr;
};

// ── 分组里的一行（纯容器：置灰时整行文字一起变灰）────────────────────────────────
class GlassRow : public QFrame
{
public:
    explicit GlassRow(QWidget *parent = nullptr);
};

// ── iOS 26 液态开关 ─────────────────────────────────────────────────────────
class LiquidSwitch : public QCheckBox
{
public:
    explicit LiquidSwitch(QWidget *parent = nullptr);
    QSize sizeHint() const override { return QSize(64, 32); }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }
    void checkStateSet() override;
    void nextCheckState() override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void syncTarget(bool animate);
    Spring m_pos{520.0, 0.30, 0.0, 0.0008};
    Spring m_press{560.0, 0.42, 0.0, 0.002};
    SpringDriver *m_driver = nullptr;
};

// ── 玻璃滑块（iOS 液态玻璃风格）────────────────────────────────────────────────
// 粗胶囊轨道 + 强调色填充；静止时旋钮是白色胶囊，按住 / 拖动时“抬起”——变大、变成透明
// 玻璃透镜把轨道放大，沿速度方向拉长；拖过两端有橡皮筋阻尼，松手弹回。点轨道任意处旋钮滑过去。
// valueChanged 实时发（预览），released 在一次操作结束时发（落盘）。滚轮不改值（交给外层）
class GlassSlider : public QWidget
{
    Q_OBJECT

public:
    explicit GlassSlider(QWidget *parent = nullptr);
    void setRange(int minimum, int maximum);
    void setValue(int value); // 程序设置：旋钮弹簧滑过去，不发信号
    int value() const { return m_value; }
    // 轨道两端离控件边缘各 kPad：抬起变大的透镜、拖过端点的橡皮筋都画在这段余量里，不会被裁掉。
    // 放进行里时把行的左右边距相应收小，轨道就与上面的文字对齐
    static constexpr int kPad = 31;
    QSize sizeHint() const override { return QSize(240, 40); }
    QSize minimumSizeHint() const override { return QSize(120, 40); }

signals:
    void valueChanged(int value);
    void released(int value);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    QRectF trackRect() const;
    double xForValue(double v) const;
    int valueForX(double x) const;
    void setFromUser(int v, bool commit);
    bool tick(double dt);

    int m_min = 0;
    int m_max = 100;
    int m_value = 0;
    bool m_dragging = false;
    bool m_keyFocus = false; // 键盘（Tab）带来的焦点才画焦点环；鼠标点过不画（iOS 没有焦点环）
    double m_grab = 0.0;     // 按下点相对旋钮中心的偏移（拖动时保持，不跳）
    Spring m_x{900.0, 0.62, 0.0, 0.05};    // 旋钮中心 x（逻辑 px）
    Spring m_over{420.0, 0.38, 0.0, 0.05}; // 拖过两端的橡皮筋位移
    Spring m_lift{520.0, 0.48, 0.0, 0.002};
    Spring m_hover{420.0, 0.55, 0.0, 0.003};
    SpringDriver *m_driver = nullptr;
};

// ── 玻璃胶囊按钮 ────────────────────────────────────────────────────────────
class GlassButton : public QPushButton
{
public:
    enum Kind { Primary, Ghost, Danger, Subtle, Success };

    GlassButton(const QString &text, Kind kind, QWidget *parent = nullptr);
    void setKind(Kind kind);
    Kind kind() const { return m_kind; }
    void setGlyph(GlassGlyph glyph);
    void setColorOverride(const QColor &color);
    void setOutlined(bool on) { Q_UNUSED(on) } // 玻璃边缘自带轮廓（保留接口）
    void setBusy(bool busy);
    bool isBusy() const { return m_busy; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    QFont labelFont() const;
    Kind m_kind;
    GlassGlyph m_glyph;
    QColor m_override;
    bool m_busy = false;
    double m_spin = 0.0;
    Spring m_press{560.0, 0.22, 0.0, 0.0005};
    Spring m_hover{420.0, 0.55, 0.0, 0.003};
    SpringDriver *m_driver = nullptr;
    LensCache m_lens;
};

// ── 圆形玻璃关闭按钮 ────────────────────────────────────────────────────────
class GlassCloseButton : public QAbstractButton
{
public:
    explicit GlassCloseButton(QWidget *parent = nullptr);
    QSize sizeHint() const override { return QSize(30, 30); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    Spring m_hover{420.0, 0.40, 0.0, 0.003};
    Spring m_press{600.0, 0.24, 0.0, 0.0008};
    SpringDriver *m_driver = nullptr;
    LensCache m_lens;
};

// ── 玻璃下拉框（macOS 弹出按钮样式；弹层也是实时玻璃，当前项打勾）────────────────
class GlassCombo : public QComboBox
{
public:
    explicit GlassCombo(QWidget *parent = nullptr);
    ~GlassCombo() override;
    void setPopupMinWidth(int w) { m_popupMinWidth = w; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *event) override;
    void showPopup() override;
    void hidePopup() override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    bool tick(double dt);
    void refreshPopupBackdrop();
    void detachPopup();
    void stripPopupEffect();
    Spring m_hover{420.0, 0.55, 0.0, 0.003};
    Spring m_press{560.0, 0.24, 0.0, 0.0008};
    Spring m_popY{420.0, 0.34, 0.0, 0.05};
    Tween m_popOpacity;
    QPointer<QWidget> m_popup;
    QPointer<GlassDialog> m_popupOwner;
    QMetaObject::Connection m_popupConn;
    QPoint m_popBase;
    int m_popupMinWidth = 0;
    SpringDriver *m_driver = nullptr;
    LensCache m_lens;
    GlassBackdrop m_popupBackdrop;
};

// ── 玻璃输入框 ──────────────────────────────────────────────────────────────
class GlassLineEdit : public QLineEdit
{
public:
    explicit GlassLineEdit(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    Spring m_focus{380.0, 0.30, 0.0, 0.002};
    SpringDriver *m_driver = nullptr;
};

#endif // GLASS_WIDGETS_H
