#ifndef CLOCKWIDGET_H
#define CLOCKWIDGET_H

#include <vector>

#include <QColor>
#include <QDate>
#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QRect>
#include <QVariantAnimation>
#include <QLabel>
#include <QObject>
#include <QString>
#include <QTimer>

#include "appsettings.h"
#include "clock_glyphs.h"
#include "contrast_ink.h"
#include "schedule.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

class GlassMenu;
class QWidget;
class QVBoxLayout;

// 墨水时钟控制器：管理两个独立的顶层窗口——
//  1) 时钟窗口：文字部分，置顶且鼠标穿透（点击落到其下方的窗口），无右键菜单；
//  2) 拖动窗口：图标部分，用于拖动整体位置和弹出右键菜单，整体更透明。
class SchoolClock : public QObject
{
    Q_OBJECT

public:
    explicit SchoolClock(QObject *parent = nullptr);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;

    void buildUi();
    void buildMenu();
    void showMenu(const QPoint &globalPos); // 右键菜单（液态玻璃弹出菜单）
    void openSettings();
    void applyCaptureExclusion(); // 两个时钟窗口常驻“对捕获不可见”（录屏 / 截图里都没有时钟）
    void applyAlignment(const QString &pos);
    QRect alignedDragGeometry(const QString &pos) const;
    QSize textBlockSize() const;   // 文字块内容尺寸（无布局窗口 sizeHint 无效）
    void alignedRects(const QString &pos, QRect &textRect, QRect &dragRect) const;
    void maintainBounds();
    void refreshTexts();
    void scheduleNextTick(); // 秒表对齐：下一次刷新落在下一整秒刚过的时刻
    // 一行文字在 label 字体下的自然尺寸（= QLabel 文字模式的 sizeHint）。
    // 窗口尺寸 / 行布局一律按它算：高对比度模式下 label 显示的是 pixmap，
    // 其 sizeHint 会被上一拍的图锁死，按 sizeHint 算窗口就再也长不大、缩不小
    QSize textRowSize(const QLabel *label, const QString &text) const;
    void applyTextColor(const QColor &color);
    void startExitAnimation(); // 退出：粒子消散后再 quit
    QString classStatus(const QDateTime &now) const;
    QString dateLineText(const QDateTime &now) const; // 日期 | 农历 | 天气（按设置显示其中几项）
    void loadCountdowns();
    QVector<QString> countdownTexts(const QDate &today) const;
    void syncCountdownLabels();
    void applyTextAlignment();
    void layoutRows(); // 全部行绝对定位摆位（含倒计时行）
    bool isAtTargetPosition() const; // 与“立即更改”同款判定（上次位置模式恒 true=灰）
    static QString remainingText(int seconds);
    QString lunarDateText(const QDate &date) const;

    void adaptToEnvironment();
    QImage grabCleanBackground() const;
    void rebuildInkAnalysis(); // 高对比度：分析当前背景（感知亮度积分图 / 彩色配色的补色源）
    void grabContrastBackground(bool allowFade = true);
    void recompositeContrastLabels();
    QLabel *contrastRowLabel(int row) const; // 0 时间 / 1 课程 / 2 日期 / 3+ 倒计时
    void stepInkFades();                     // 字翻色渐变的一帧
    int contrastIntervalMs() const; // 高对比度检测周期（ms），由设置的刷新率换算
    QDateTime effectiveNow() const; // 有效时间源（跟随系统/网络模式+时区）
    void refreshNetworkTime();      // 从设置的时间服务器拉取 UTC 并记录偏移
public:
    void applyNetworkTimeConfig();  // 时间配置变化后由设置界面调用
    // 外观类设置变化后调用（显示方式、日期行内容、字体字号、等距数字、液态玻璃参数、不透明度；
    // 设置界面改动或“重置”后）：重读设置并立即重排、重新合成
    void applySettings();
    // 拖动“液态玻璃”页的滑块：实时预览参数（不写存储；关掉设置窗口后回到已保存的值）
    void previewGlassParams(const AppSettings::GlassParams &params);
    // 切换到精简模式：整块时钟炸成粒子、大范围飘散，再迅速聚拢重组（粒子爆散—重组，见 particle_burst.h）。
    // 精简版（Rust）尚未接入：目前重组回本时钟此刻的样子
    void switchToLiteMode();
    bool isSwitchingLiteMode() const { return m_liteSwitching; }
    // 课程表文件被编辑器改写后调用：重读并立即刷新课程状态
    void reloadSchedule();
    // 语言切换后调用：右键菜单与时钟文字换成新语言
    void retranslate();
    // 时钟整体不透明度（0.2~1.0，与自适应不透明度相乘；设置里的滑块实时预览）
    void applyUserOpacity(double factor);
private:
    void applyLineFonts();
    QFont lineFontFor(int line) const; // 某一行的实际字体（时间行默认随显示方式）
public:
#ifdef Q_OS_WIN
    // 点击时变透明：全局低级鼠标钩子检测“点击时钟文字区域”（不吞点击，文字窗
    // 保持鼠标穿透设计；Win11 XAML 岛窗压在 topmost 之上，窗口自收鼠标不可靠，
    // 故走钩子）。钩子跑在独立线程（见 clickfade_hook.h），命中后排队回到本线程。
    // 点击进入透明持续设置的时长，期间再次点击重置倒计时
    void updateClickFadeRect();
    void engageClickFade();
    void releaseClickFade();
    QTimer *m_clickFadeTimer = nullptr;  // 透明持续倒计时（单发，到期恢复）
#endif
    bool m_exiting = false;
    bool m_firstAdapt = true; // 启动后的第一次环境判定：颜色/不透明度直接到位，不做渐变
    bool m_captureExcluded = false; // 时钟窗口已常驻“对捕获不可见”：抓身后背景不必再临时切换

    // ── 显示方式（时间行 / 其余详细信息行各自选择，见 AppSettings::DisplayMode）──
    // 两者都是黑白：文字模式（QLabel 直接画字，窗口不透明度随背景复杂度变）。
    // 否则进入合成模式（m_contrastActive）：抓文字窗身后的背景，每一行合成为 pixmap——
    // 液态玻璃时间行 = 折射身后的玻璃数字；高对比度 = 逐字墨色 + 按需描边；黑白 = 纯色字 + 柔光晕
    int m_timeMode = AppSettings::DisplayGlass;
    int m_detailMode = AppSettings::DisplayMono;
    int m_composedTime = -1;   // 当前 pixmap 按哪种显示方式合成的（变了就整体重合成）
    int m_composedDetail = -1;
    bool m_showDate = true, m_showLunar = true, m_showWeather = true;
    AppSettings::GlassParams m_glassParams; // 液态玻璃参数（滑块预览时临时改它）
    bool m_glassStyle = false;       // 合成模式下时间行是玻璃
    bool m_glassBgLight = false;     // 背景偏亮 → 黑白行用深色字
    bool m_monoTime = true;          // 时间数字等距（AppSettings::timeMonospace 的缓存）
    std::vector<float> m_glassCover; // 当前时间文字覆盖率场
    ClockGlyphs::Cells m_glassCells; // 当前时间文字每个字符的横向范围
    ClockGlyphs::Morph m_glassMorph; // 跳秒的液态形变（只在变化的字上）
    int m_glassW = 0, m_glassH = 0;
    QString m_glassText;
    qint64 m_glassMorphStart = 0;
    QTimer *m_glassMorphTimer = nullptr;
    // 磨砂：时间行身后画面的模糊缓存（背景、几何或磨砂程度变了才重算）
    QImage m_frostImg;
    qint64 m_frostBgKey = 0;
    QRect m_frostRect;
    int m_frostRadius = -1;
    void resetGlassTimeState();
    void resetInkState();
    void recomposeGlassTime();
    QImage composeMonoRow(const std::vector<float> &cover, int mw, int mh, bool lightInk) const;
    std::vector<float> glyphCover(const QLabel *label, const QString &text, int mw, int mh, QFont font,
                                  bool monospace = false, ClockGlyphs::Cells *cells = nullptr) const;

    bool m_contrastActive = false;
    int m_contrastStaticStreak = 0; // 高对比度下连续静止拍数，用于放宽检测周期
    bool m_lastPosMode = false; // DefaultAlign 为“上次位置”模式
    // 三行文字的当前文本（高对比度模式下 label 用 pixmap 显示，text 被清空，
    // 渲染取文本以此缓存为准）
    QString m_renderTexts[3];
    // 倒计时行：每个未过期倒计时一行动态 label + 对应文案（与 label 一一对应）
    QVector<QString> m_countdownTexts;
    // 高对比度 / 液态玻璃：缓存的文字窗身后背景（物理像素），仅在进主题/窗口移动/背景变化时
    // 重抓，每秒的文字更新直接用缓存合成，避免高频隐字闪烁
    QImage m_contrastBg;
    QImage m_contrastRaw; // 上一拍原始抓图：变化检测基线，静止拍短路用
    QString m_contrastMode; // 合成时使用的配色（彩色/黑白），用于检测模式切换
    QPoint m_contrastBgPos;
    bool m_contrastGrabbing = false;
    // 高对比度字色（见 contrast_ink.h）：背景分析 + 每行每个字上一拍的墨色（迟滞）+ 翻色渐变
    ContrastInk::Analysis m_inkAnalysis;
    bool m_inkMono = true;
    struct InkFade
    {
        QImage from, to;
        qint64 start = 0;
    };
    QVector<QVector<ContrastInk::Decision>> m_inkDecisions;
    QVector<QString> m_inkTexts;  // 每行上一拍的文字（区分“同一行字翻了色”与“文字变了”）
    QVector<QImage> m_inkShown;   // 每行最近一次合成的图（下一次翻色渐变的起点）
    QVector<InkFade> m_inkFades;  // 每行进行中的翻色渐变（from 为空 = 无）
    QTimer *m_inkFadeTimer = nullptr;
    qint64 m_netOffsetMs = 0; // 网络时间 − 本地UTC时钟 的校准偏移（网络模式）
    void startColorAnimation();
    void startAlphaAnimation();
    void colorAnimStep();
    void alphaAnimStep();

    Schedule m_schedule;

    // 时钟窗口（鼠标穿透）
    QWidget *m_textWindow = nullptr;
    ClockTimeLabel *m_timeLabel = nullptr;
    QLabel *m_classLabel = nullptr;
    QLabel *m_dateLabel = nullptr;
    int m_hPadLeft = 0;  // 文字区水平内边距（左）
    int m_hPadRight = 0; // 文字区水平内边距（右）
    QVector<QLabel *> m_countdownLabels; // 每个未过期倒计时一行
    QVector<AppSettings::CountdownItem> m_countdownItems;

    // 拖动窗口（可交互）
    QWidget *m_dragWindow = nullptr;
    QWidget *m_dragLabel = nullptr; // 拖动按钮（液态玻璃控件；兼容旧命名）
    class LiquidGlassWidget *m_glass = nullptr;
    QImage m_glassBg; // 按钮身后背景缓存（WDA 抓取，物理像素）
    bool m_dragging = false; // 左键按住拖动中
    QElapsedTimer m_dragVelClock; // 拖动速度估计（给按钮的果冻形变）
    QPoint m_dragLastGlobal;
    QPointF m_dragVel;
    QPoint m_dragPressGlobal;   // 按下时的全局光标位置
    QPoint m_dragPressWin;      // 按下时的拖动窗位置
    QPoint m_dragPressText;     // 按下时的文字窗位置
    void refreshGlassBackground(int padLogical = -1); // 重抓背景并推给玻璃控件（pad<0=自适应）
    void pushGlassBackground();    // 用缓存背景更新玻璃（移动后偏移复用）
    bool m_dragIconLoaded = false;

    GlassMenu *m_menu = nullptr;         // 右键菜单（每次弹出时按当前语言 / 状态重建条目）
    bool m_settingsOpen = false;
    bool m_liteSwitching = false;        // 精简模式切换动画播放中（两个时钟窗口此刻是隐藏的）
    double m_userOpacity = 1.0;          // 时钟整体不透明度（设置滑块），乘在自适应不透明度上
    QString m_posName = QStringLiteral("右上");

    QColor m_currentColor = Qt::white;
    QColor m_targetColor = Qt::white;
    QColor m_colorFrom = Qt::white;
    int m_colorStep = 0;
    double m_currentAlpha = 0.95;
    double m_targetAlpha = 0.95;
    bool m_clickFadeActive = false;    // 点击变透明：按压期间为 true
    double m_clickFadeSavedAlpha = 0.0;    // 按下时保存的文字窗透明度
    double m_clickFadeSavedDrag = 0.0;     // 按下时保存的拖动窗透明度
    double m_alphaFrom = 0.95;
    int m_alphaStep = 0;
    bool m_colorAnimating = false;
    bool m_alphaAnimating = false;
    double m_lastComplexity = 0.0;

    QTimer m_clockTimer;
    QTimer m_envTimer;
    bool m_boundsGuard = false;
};

#endif // CLOCKWIDGET_H
