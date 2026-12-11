#include "clock_widget.h"

#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QGuiApplication>
#include <QApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QTextStream>
#include <QScreen>
#include <QTimeZone>
#include <QVBoxLayout>

#include <QThread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QtMath>

#include "tyme.h"

#include "appsettings.h"
#include "clickfade_hook.h"
#include "glass_backdrop.h"
#include "glass_menu.h"
#include "liquid_glass_widget.h"
#include "liquid_lens.h"
#include "logger.h"
#include "particle_burst.h"
#include "particle_exit.h"
#include "scheduleswap.h"
#include "settings_dialog.h"
#include "timesync.h"
#include "weather.h"

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {
// 点击窗口时的临时透明度（按下生效、松开恢复；任何主题下都适用）
constexpr double kClickFadeTextAlpha = 0.20;
constexpr double kClickFadeDragAlpha = 0.10;
// 拖动图标窗口边长
constexpr int kDragSize = 30;
// 拖动窗在按钮四周多留的边（逻辑 px）：容纳玻璃投影/外扩成品不被窗口裁切。
// 窗口= kDragSize + 2×margin，玻璃控件居中缩进
constexpr int kGlassMargin = 12;  // ≥ 投影 pad(10)+软化尾巴，保证透明区完整
// 拖动按钮本体中心距文字块顶部的垂直距离（逻辑 px）：
// 旧版 45px 图 + ipady15、anchor=north → 图心在块顶下方 37.5；
// 玻璃版缩小到 30px 后若顶边贴块顶，中心只有 15。取两者中间 = 26
constexpr int kDragIconCenterY = 26;
// 拖动开始时的一次性宽幅抓屏半径（逻辑 px）：
// 拖动全程用这张图平移采样，鼠标移动路径上不再抓屏
constexpr int kDragGrabPad = 160;

// 把 src 的 [x0, x1) 列拷到 dst（同尺寸同格式；时间行跳秒的“只渐变变化的字”用）
void copyColumns(QImage &dst, const QImage &src, int x0, int x1)
{
    x0 = std::clamp(x0, 0, dst.width());
    x1 = std::clamp(x1, 0, dst.width());
    if (x1 <= x0 || src.size() != dst.size() || src.format() != dst.format() || dst.depth() != 32)
        return;
    for (int y = 0; y < dst.height(); ++y)
        std::memcpy(reinterpret_cast<QRgb *>(dst.scanLine(y)) + x0,
                    reinterpret_cast<const QRgb *>(src.constScanLine(y)) + x0, size_t(x1 - x0) * sizeof(QRgb));
}
} // namespace

SchoolClock::SchoolClock(QObject *parent)
    : QObject(parent)
{
    // 启动对齐方式来自设置页存储的默认值（未设置时为“右上”）；
    // “上次位置”模式解析为上次会话结束时的对齐方式
    m_posName = AppSettings::defaultAlignment();
    m_lastPosMode = (m_posName == QStringLiteral("上次位置"));
    if (m_lastPosMode)
        m_posName = AppSettings::lastPosition();
    // 会话结束时记录当前对齐方式与窗口几何（“上次位置”模式恢复用：
    // 拖动过的位置也能在下次启动回来）
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        AppSettings::setLastPosition(m_posName);
        AppSettings::setLastGeometry(m_dragWindow->geometry(), m_textWindow->geometry());
    });
    m_monoTime = AppSettings::timeMonospace();
    m_glassParams = AppSettings::glassParams();
    m_timeMode = AppSettings::timeDisplay();
    m_detailMode = AppSettings::detailDisplay();
    m_showDate = AppSettings::showDate();
    m_showLunar = AppSettings::showLunar();
    m_showWeather = AppSettings::showWeather();
    Log::info("clock", QStringLiteral("display: time %1, details %2; date %3, lunar %4, weather %5")
                           .arg(m_timeMode).arg(m_detailMode).arg(m_showDate).arg(m_showLunar).arg(m_showWeather));
    buildUi();
    buildMenu();
    if (m_schedule.isValid())
        Log::info("schedule", QStringLiteral("timetable loaded from %1").arg(QDir::toNativeSeparators(Schedule::activeFilePath())));
    else
        Log::warning("schedule", QStringLiteral("no usable timetable (schedule.csv) next to the program"));
    // 玻璃时间的液态形变：变化那 0.34 秒里以 ~60fps 只重合成时间行
    m_glassMorphTimer = new QTimer(this);
    m_glassMorphTimer->setTimerType(Qt::PreciseTimer);
    m_glassMorphTimer->setInterval(16);
    connect(m_glassMorphTimer, &QTimer::timeout, this, [this] {
        if (!m_glassStyle || !m_contrastActive || m_contrastBg.isNull() || m_exiting) {
            m_glassMorphTimer->stop();
            return;
        }
        recomposeGlassTime();
    });
    // 高对比度：身后变化让某个字从白翻黑（或反过来）时，用 ~0.18 秒渐变过去而不是硬切
    m_inkFadeTimer = new QTimer(this);
    m_inkFadeTimer->setTimerType(Qt::PreciseTimer);
    m_inkFadeTimer->setInterval(16);
    connect(m_inkFadeTimer, &QTimer::timeout, this, [this] { stepInkFades(); });

    m_userOpacity = AppSettings::clockOpacity() / 100.0; // 设置里“时钟不透明度”滑块
    m_textWindow->setWindowOpacity(m_currentAlpha * m_userOpacity);
    // 拖动窗不设 windowOpacity：玻璃控件逐像素合成自带透明度，
    // 再叠整窗不透明度会把透明区抬成灰幕（两层 alpha 相乘）

#ifdef Q_OS_WIN
    // 点击时变透明：全局低级鼠标钩子（不吞点击，文字窗保持穿透设计）；
    // Win11 的 XAML 岛窗（DesktopChildSiteBridge 等）压在 topmost 之上，
    // 靠窗口自身收鼠标不可靠。点击进入透明持续设置的时长，期间再点重置。
    // 钩子在独立线程：GUI 线程再忙（抓屏/玻璃合成/UAC 等待）也不拖累全系统鼠标
    m_clickFadeTimer = new QTimer(this);
    m_clickFadeTimer->setSingleShot(true);
    connect(m_clickFadeTimer, &QTimer::timeout, this, &SchoolClock::releaseClickFade);
    updateClickFadeRect();
    ClickFadeHook::start(this, [this] { engageClickFade(); });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [] { ClickFadeHook::stop(); });
#endif

    // 秒刷新：单发精确定时器，每次都对齐到下一整秒。
    // 旧实现是 1000ms 周期的粗定时器（Windows 上会被合并延后最多 5%，且按 15.6ms
    // 节拍量化）——相位每拍漂一点，约每分钟就有一秒被“跳过”（显示 :41 → :43）
    m_clockTimer.setSingleShot(true);
    m_clockTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_clockTimer, &QTimer::timeout, this, [this] {
        refreshTexts();
        scheduleNextTick();
    });
    scheduleNextTick();

    connect(&m_envTimer, &QTimer::timeout, this, &SchoolClock::adaptToEnvironment);
    loadCountdowns();
    m_envTimer.start(1200);

    // 天气：拉到新数据就重排日期行（文字变了，窗口宽度随之调整）
    connect(Weather::Service::instance(), &Weather::Service::updated, this, [this] {
        if (!m_exiting)
            refreshTexts();
    });
    Weather::Service::instance()->setEnabled(m_showWeather);


    // 等布局计算完成后按初始位置显示
    QTimer::singleShot(0, this, [this] {
        refreshTexts();
        applyAlignment(m_posName);
        // “上次位置”模式：恢复上次会话的窗口几何（拖动过的位置也能回来）；
        // 记录不在屏幕内（换显示器等）则放弃恢复，按九宫格位置显示
        if (m_lastPosMode) {
            QRect drag, text;
            if (AppSettings::lastGeometry(drag, text)) {
                const QRect sg = QGuiApplication::primaryScreen()->geometry();
                if (sg.contains(drag.topLeft()) && sg.contains(drag.bottomRight())
                    && sg.contains(text.topLeft()) && sg.contains(text.bottomRight())) {
                    m_dragWindow->setGeometry(drag);
                    m_textWindow->setGeometry(text);
                }
            }
        }
        refreshTexts(); // 对齐/窗口宽度定型后再摆一次（行宽跟随）
        m_textWindow->show();
        m_dragWindow->show();
        applyCaptureExclusion(); // 录屏 / 截图里没有时钟：抓身后背景也不必再临时切换（录屏不再闪）
#ifdef Q_OS_WIN
        updateClickFadeRect(); // 点击淡出命中矩形随初始几何更新
#endif
        refreshGlassBackground(); // 按钮身后背景就位后再显示玻璃
        // 立即做一次环境判定：文字颜色/不透明度直接按桌面背景到位，
        // 不必先以默认白字闪 1.2 秒再渐变过去
        adaptToEnvironment();
        // 网络时间模式：启动即拉取一次；拉取成功前先用系统时间显示
        if (!AppSettings::followSystemTime())
            refreshNetworkTime();
    });
}

void SchoolClock::scheduleNextTick()
{
    if (m_exiting)
        return;
    // 网络模式的“整秒”以校准后的时间为准（时区偏移都是整分钟，不影响秒边界）
    qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!AppSettings::followSystemTime())
        nowMs += m_netOffsetMs;
    const int msToNext = 1000 - int(((nowMs % 1000) + 1000) % 1000);
    m_clockTimer.start(msToNext + 3); // +3ms：确保落在新一秒之内而不是边界前
}

#ifdef Q_OS_WIN
void SchoolClock::updateClickFadeRect()
{
    // 文字窗物理矩形（钩子回调给的是物理像素屏幕坐标）推给钩子线程
    RECT r = {0, 0, 0, 0};
    if (GetWindowRect(reinterpret_cast<HWND>(m_textWindow->winId()), &r))
        ClickFadeHook::setRect(r.left, r.top, r.right, r.bottom);
}

void SchoolClock::engageClickFade()
{
    if (m_exiting)
        return;
    // 透明中再次点击 = 重置倒计时（时长取当前设置值）
    const int durationMs = AppSettings::clickTransparencyDuration() * 1000;
    if (m_clickFadeActive) {
        m_clickFadeTimer->start(durationMs);
        return;
    }
    if (!AppSettings::clickTransparencyEnabled())
        return;
    m_clickFadeActive = true;
    m_clickFadeSavedAlpha = m_currentAlpha;
    m_textWindow->setWindowOpacity(kClickFadeTextAlpha * m_userOpacity);
    m_clickFadeSavedDrag = m_dragWindow->windowOpacity();
    m_dragWindow->setWindowOpacity(kClickFadeDragAlpha);
    m_clickFadeTimer->start(durationMs);
}

void SchoolClock::releaseClickFade()
{
    if (!m_clickFadeActive)
        return;
    m_clickFadeActive = false;
    m_clickFadeTimer->stop();
    m_textWindow->setWindowOpacity(m_clickFadeSavedAlpha * m_userOpacity);
    m_dragWindow->setWindowOpacity(m_clickFadeSavedDrag);
    m_currentAlpha = m_clickFadeSavedAlpha;
    if (std::fabs(m_targetAlpha - m_currentAlpha) > 0.02)
        startAlphaAnimation(); // 透明期间被暂停的动画续跑
}
#endif

void SchoolClock::buildUi()
{
    // ---- 时钟窗口：鼠标穿透（2026-11-14 定稿：点击检测走全局鼠标钩子，
    // 不吞点击、不改穿透设计，见 clickFade 钩子相关成员）----
    m_textWindow = new QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                                            | Qt::Tool | Qt::WindowTransparentForInput);
    m_textWindow->setAttribute(Qt::WA_TranslucentBackground);
    m_textWindow->setAttribute(Qt::WA_ShowWithoutActivating);
    m_textWindow->setWindowTitle(QStringLiteral("SchoolClock"));

    // 各行字体来自设置（“文字”页；未设置时为默认：微软雅黑 36 粗 / 14 / 16 粗）
    auto makeLabel = [this](int line) {
        QLabel *lbl = new QLabel;
        lbl->setFont(lineFontFor(line));
        return lbl;
    };
    // 时间行：等距格子排布 + 跳秒只有变化的数字渐变（ClockTimeLabel）
    m_timeLabel = new ClockTimeLabel;
    m_timeLabel->setFont(lineFontFor(AppSettings::LineTime));
    m_timeLabel->setMonospace(m_monoTime);
    m_classLabel = makeLabel(AppSettings::LineStatus);
    m_dateLabel = makeLabel(AppSettings::LineDate);
    // 文字颜色设在文字窗本身，所有行（含之后动态新增的倒计时行）都从窗口继承。
    // 旧实现只在颜色动画里逐个 label 设调色板：启动时从未设过（显示的是系统默认
    // 字色——浅色系统主题下是黑字，程序却以为是白字），新建的倒计时行也一直是默认色
    applyTextColor(m_currentColor);

    // 时间/课程/日期三行绝对定位：y 坐标固定（时间行高为常量），布局系统对
    // 它们的位置零控制权——倒计时增删引发的任何布局重排/窗口尺寸拉锯都
    // 不可能再把课程栏顶进时间行。倒计时行才由 m_textLayout 管理（自日期
    // 行下方顺序向下排）。行位置在 layoutFixedRows()（resize 时调用）统一摆放
    m_timeLabel->setParent(m_textWindow);
    m_classLabel->setParent(m_textWindow);
    m_dateLabel->setParent(m_textWindow);
    m_timeLabel->show();
    m_classLabel->show();
    m_dateLabel->show();

    // 全手动几何：无 QVBoxLayout（布局系统对行位置/窗口尺寸零控制权）

    // ---- 拖动窗口：可交互 ----
    m_dragWindow = new QWidget(nullptr, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                                            | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
    m_dragWindow->setAttribute(Qt::WA_TranslucentBackground);
    m_dragWindow->setAttribute(Qt::WA_ShowWithoutActivating);

    // 液态玻璃拖动按钮：SVG 图标画在玻璃层上，背景由 SchoolClock 供给
    // 玻璃控件自带投影留白（与 kGlassMargin 同宽），故铺满整个拖动窗：
    // QPainter 只能画在控件矩形内，控件小于窗口会让阴影在边界被裁成方角
    m_glass = new LiquidGlassWidget(m_dragWindow);
    m_glass->setFixedSize(kDragSize + 2 * kGlassMargin, kDragSize + 2 * kGlassMargin);
    m_dragWindow->setCursor(Qt::SizeAllCursor);
    m_dragLabel = m_glass; // 拖动逻辑的旧钩子位（保留成员名）

    auto *iconLayout = new QHBoxLayout(m_dragWindow);
    iconLayout->setContentsMargins(0, 0, 0, 0);
    iconLayout->addWidget(m_glass);

    // 拖动/右键全部挂在顶层拖动窗上：玻璃子控件不接收鼠标事件，
    // 事件冒泡到窗口统一处理（一条路径，读起来就是“窗口被拖走”）
    m_glass->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_dragWindow->installEventFilter(this);
    m_textWindow->installEventFilter(this);
}

void SchoolClock::applyCaptureExclusion()
{
#ifdef Q_OS_WIN
    // 两个时钟窗口常驻 WDA_EXCLUDEFROMCAPTURE：屏幕上照常显示，截图 / 录屏里没有时钟。
    // 以前每次抓身后背景都临时开关一次，录屏软件会把这一开一关录成不停的闪烁
    const HWND text = reinterpret_cast<HWND>(m_textWindow->winId());
    const HWND drag = reinterpret_cast<HWND>(m_dragWindow->winId());
    const bool a = SetWindowDisplayAffinity(text, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    const bool b = SetWindowDisplayAffinity(drag, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    m_captureExcluded = a && b;
    if (!m_captureExcluded) {
        // 系统不支持（Windows 10 2004 之前）：恢复原状，背景改用窗口下方条带采样
        SetWindowDisplayAffinity(text, WDA_NONE);
        SetWindowDisplayAffinity(drag, WDA_NONE);
        Log::warning("clock", QStringLiteral("WDA_EXCLUDEFROMCAPTURE unavailable (error %1); using strip sampling")
                                  .arg(GetLastError()));
    } else {
        Log::info("clock", QStringLiteral("clock windows excluded from screen capture"));
    }
#endif
}

void SchoolClock::buildMenu()
{
    // 液态玻璃弹出菜单：条目在每次弹出时按当前语言 / 状态重建（见 showMenu）
    m_menu = new GlassMenu(m_dragWindow);
    connect(m_menu, &GlassMenu::closed, this, [this] {
        if (m_glass)
            m_glass->setHovered(m_dragWindow->underMouse());
    });
}

void SchoolClock::showMenu(const QPoint &globalPos)
{
    if (m_exiting || m_settingsOpen || m_liteSwitching)
        return;
    m_menu->clear();
    // 快速对齐：九宫格“小屏幕”，时钟此刻正好在哪一格就点亮哪一格（拖动过就都不亮）
    const QStringList keys = {
        QStringLiteral("左上"), QStringLiteral("中上"), QStringLiteral("右上"),
        QStringLiteral("左中"), QStringLiteral("中心"), QStringLiteral("右中"),
        QStringLiteral("左下"), QStringLiteral("中下"), QStringLiteral("右下"),
    };
    QStringList labels;
    QString here;
    const QRect cur = m_dragWindow->geometry();
    for (const QString &k : keys) {
        labels << I18n::text(k);
        const QRect want = alignedDragGeometry(k);
        if (here.isEmpty() && qAbs(want.x() - cur.x()) <= 3 && qAbs(want.y() - cur.y()) <= 3)
            here = k;
    }
    m_menu->setAlignGrid(TR("快速对齐"), keys, labels, here, [this](const QString &k) { applyAlignment(k); });
    // 重置位置：回到默认对齐（“上次位置”模式或已在目标位置时置灰，与设置页“立即更改”同一判定）
    m_menu->addItem(TR("重置位置"), GlassGlyphs::recenter(), !isAtTargetPosition(), false,
                    [this] { applyAlignment(AppSettings::defaultAlignment()); });
    m_menu->addSeparator();
    m_menu->addItem(TR("精简模式"), GlassGlyphs::leaf(), true, false, [this] { switchToLiteMode(); });
    m_menu->addItem(TR("设置"), GlassGlyphs::gear(), true, false, [this] { openSettings(); });
    m_menu->addSeparator();
    m_menu->addItem(TR("退出程序"), GlassGlyphs::power(), true, true, [this] { startExitAnimation(); });
    m_menu->popup(globalPos);
}

void SchoolClock::openSettings()
{
    if (m_settingsOpen || m_exiting)
        return;
    m_settingsOpen = true;
    Log::info("settings", QStringLiteral("settings window opened"));
    SettingsDialog dialog(m_dragWindow);
    dialog.setAlignmentApplier([this](const QString &pos) { applyAlignment(pos); });
    // “立即更改”的可用性按时钟当前位置判断（可能被右键菜单临时改过或拖动过）
    dialog.setAlignmentChecker([this](const QString &pos) {
        const QRect want = alignedDragGeometry(pos);
        const QRect cur = m_dragWindow->geometry();
        return qAbs(want.x() - cur.x()) <= 3 && qAbs(want.y() - cur.y()) <= 3;
    });
    // 倒计时列表在设置里被增删后立即重读并刷新显示；用 0ms 定时器脱离
    // 回调调用栈（模态事件循环/背景抓取的 processEvents 重入）后再执行，
    // 保证任何时刻增删都完整走一遍刷新
    dialog.setCountdownsChanged([this] {
        QTimer::singleShot(0, this, [this] {
            loadCountdowns();
            refreshTexts();
            if (m_contrastActive)
                recompositeContrastLabels();
        });
    });
    // 时间配置变化（跟随开关/服务器/时区）与网络时间提交
    dialog.setTimeConfigChanged([this] { applyNetworkTimeConfig(); });
    dialog.setTimeSyncCommit([this](const QDateTime &utc) {
        m_netOffsetMs = utc.toMSecsSinceEpoch() - QDateTime::currentMSecsSinceEpoch();
        refreshTexts();
    });
    // 显示方式 / 日期行内容 / 字体字号 / 等距数字 / 液态玻璃参数 / 不透明度改了（含“重置”）：立即生效
    dialog.setAppearanceChanged([this] {
        QTimer::singleShot(0, this, [this] { applySettings(); });
    });
    // 课程表在编辑器里保存了：重读并刷新课程状态
    dialog.setScheduleChanged([this] {
        QTimer::singleShot(0, this, [this] { reloadSchedule(); });
    });
    // 拖动“时钟不透明度”滑块：实时预览（松手时设置页才写存储）
    dialog.setOpacityPreview([this](int percent) { applyUserOpacity(percent / 100.0); });
    // 拖动“液态玻璃”页的滑块：玻璃数字实时预览
    dialog.setGlassPreview([this](const AppSettings::GlassParams &p) { previewGlassParams(p); });
    // 切换语言：时钟文字立即换成新语言（右键菜单每次弹出时按当前语言重建）
    dialog.setLanguageChanged([this] {
        QTimer::singleShot(0, this, [this] { retranslate(); });
    });
    dialog.exec();
    m_settingsOpen = false;
    Log::info("settings", QStringLiteral("settings window closed"));
    // 在设置里点了“切换到精简模式”：设置窗口已收起，等桌面重画好再炸开时钟
    if (dialog.liteModeRequested())
        QTimer::singleShot(120, this, [this] { switchToLiteMode(); });
    // 窗口关掉时滑块若还按着（拖动中按了 Esc），预览值没有落盘：回到已保存的不透明度 / 玻璃参数
    applyUserOpacity(AppSettings::clockOpacity() / 100.0);
    if (m_glassParams != AppSettings::glassParams())
        previewGlassParams(AppSettings::glassParams());
}

void SchoolClock::switchToLiteMode()
{
    if (m_exiting || m_liteSwitching || m_dragging || m_settingsOpen || !m_textWindow->isVisible())
        return;
    m_liteSwitching = true;
    Log::info("lite", QStringLiteral("switching to lite mode"));
#ifdef Q_OS_WIN
    releaseClickFade(); // 透明中切换：先恢复正常不透明度，炸开的是“平时的样子”
#endif
    m_envTimer.stop(); // 播放期间窗口是隐藏的：不抓屏、不重合成
    ParticleBurst::Options opt;
    opt.sources = {m_textWindow, m_dragWindow};
    opt.origin = m_dragWindow->geometry().center(); // 从拖动按钮（被点的地方）炸开
    // 身后是浅色桌面（黑白文字模式下字是黑的 / 合成模式下判定为亮背景）：光晕用冷蓝色
    opt.lightBackdrop = m_contrastActive ? m_glassBgLight : m_targetColor == QColor(Qt::black);
    // 精简版（Rust）接入点：现在 target 为空 = 粒子重组回本时钟此刻的样子。接入后把 target 换成精简版
    // 第一帧的画面与位置（opt.target），并在 onReassembled 里启动精简版、退出本程序（不再显示本时钟）
    opt.onReassembled = [this] {
        // 覆盖窗此刻画的就是时钟原样：显示并同步重画两个窗口，随后覆盖窗撤下，逐像素无缝
        m_textWindow->show();
        m_dragWindow->show();
        m_textWindow->repaint();
        m_dragWindow->repaint();
    };
    opt.onFinished = [this] {
        m_liteSwitching = false;
        if (m_exiting)
            return;
#ifdef Q_OS_WIN
        updateClickFadeRect();
#endif
        if (m_glass)
            m_glass->setHovered(m_dragWindow->underMouse());
        m_envTimer.start(m_contrastActive ? contrastIntervalMs() : 1200);
        Log::info("lite", QStringLiteral("lite mode transition finished (the Rust lite clock is not available yet)"));
    };
    ParticleBurst::run(std::move(opt));
}

void SchoolClock::retranslate()
{
    refreshTexts(); // 课程状态、日期、倒计时、天气按新语言重写（窗口宽度随之调整）
}

// 时钟整体不透明度（设置“透明度”页滑块）：与自适应不透明度相乘
void SchoolClock::applyUserOpacity(double factor)
{
    m_userOpacity = std::clamp(factor, 0.2, 1.0);
    if (!m_clickFadeActive)
        m_textWindow->setWindowOpacity(m_currentAlpha * m_userOpacity);
}

// 退出：时钟化作粒子被“风”吹散（鸿蒙式消散），播完再真正退出
void SchoolClock::startExitAnimation()
{
    if (m_exiting)
        return;
#ifdef Q_OS_WIN
    releaseClickFade(); // 透明中退出：先恢复正常不透明度，消散的是“平时的样子”
    ClickFadeHook::stop();
    m_clickFadeTimer->stop();
#endif
    m_exiting = true;
    Log::info("app", QStringLiteral("quit requested"));
    m_clockTimer.stop();
    m_envTimer.stop();
    // 会话位置此刻就记下（aboutToQuit 时窗口已隐藏，几何仍有效，也会再记一次）
    AppSettings::setLastPosition(m_posName);
    AppSettings::setLastGeometry(m_dragWindow->geometry(), m_textWindow->geometry());
    const QPoint origin = m_dragWindow->geometry().center();
    ParticleDissolve::run({m_textWindow, m_dragWindow}, origin, [] { QCoreApplication::quit(); });
}

void SchoolClock::applyTextColor(const QColor &color)
{
    QPalette pal = m_textWindow->palette();
    pal.setColor(QPalette::WindowText, color);
    m_textWindow->setPalette(pal);
}

QSize SchoolClock::textRowSize(const QLabel *label, const QString &text) const
{
    // 与 QLabel 纯文本单行的 sizeHint 同一算法（QLabelPrivate::sizeForWidth）
    const QFontMetrics fm(label->font());
    if (text.isEmpty())
        return QSize(0, fm.height());
    const QSize natural = fm.boundingRect(QRect(0, 0, 2000, 2000), Qt::AlignLeft | Qt::AlignTop, text).size();
    // 时间行等距：宽 = 格子宽 × 字数（与 ClockTimeLabel / 玻璃 / 反色合成同一排布）
    if (label == m_timeLabel && m_monoTime)
        return QSize(qCeil(ClockGlyphs::layoutWidth(label->font(), text, true)) + 1, natural.height());
    return natural;
}

// 文字块内容尺寸（不含左右内边距）。无布局窗口的 sizeHint() 返回 (-1,-1)，
// 对齐计算一律走这里，别再直接问 sizeHint。
// 各行尺寸按“文字本身”量（textRowSize），不问 label：高对比度模式下 label 显示的
// 是与自身同宽的 pixmap，sizeHint 被上一拍的图锁死——窗口宽度从此冻结，文字变长
// 时只能被缩小字号硬塞进去（课程状态从“下节课…”变成更长的“正在上课…”就会变小）
QSize SchoolClock::textBlockSize() const
{
    if (!m_timeLabel || !m_classLabel || !m_dateLabel)
        return QSize();
    const QSize t = textRowSize(m_timeLabel, m_renderTexts[0]);
    const QSize c = textRowSize(m_classLabel, m_renderTexts[1]);
    // 日期行的三项（日期 / 农历 / 天气）都隐藏时整行不占位
    const QSize d = m_renderTexts[2].isEmpty() ? QSize(0, -2) : textRowSize(m_dateLabel, m_renderTexts[2]);
    int h = t.height() + 2 + c.height() + 2 + d.height() + 2;
    int w = qMax(qMax(t.width(), c.width()), d.width());
    for (int i = 0; i < m_countdownLabels.size(); ++i) {
        const QSize s = textRowSize(m_countdownLabels[i], m_countdownTexts.value(i));
        h += s.height();
        w = qMax(w, s.width());
    }
    return QSize(w, h);
}

// 九宫格摆放的唯一真源：给定对齐方式 → 文字窗 / 拖动窗几何。
// 中列（中上/中心/中下）**以主窗口为准对齐屏幕中线**，按钮挂在中线外侧、
// 不参与中线计算（否则文字会被按钮的宽度顶偏半个按钮宽）
void SchoolClock::alignedRects(const QString &pos, QRect &textRect, QRect &dragRect) const
{
    QScreen *scr = QGuiApplication::primaryScreen();
    const QRect sg = scr ? scr->geometry() : QRect(0, 0, 1920, 1080);
    const QSize cs = textBlockSize();

    const bool isRight = pos.contains(QStringLiteral("右"));
    const bool isLeft = pos.contains(QStringLiteral("左"));
    const int padL = isRight ? 20 : 0;
    const int padR = isRight ? 0 : 20;
    const int winW = cs.width() + padL + padR;
    const int winH = cs.height();

    int by;
    if (pos.contains(QStringLiteral("上")))
        by = 20;
    else if (pos.contains(QStringLiteral("下")))
        by = sg.height() - winH - 70;
    else
        by = (sg.height() - winH) / 2;

    // 先钉按钮（本体锚在 20px 边距上，整块窗口——含四周 kGlassMargin 的
    // 投影留白——再往外让，文字从窗口外侧推出去）。
    // 反过来的话，按钮本体能贴到离屏只剩 8px 的地方，而且窗口会压字
    int textX, dragX;
    if (isRight) {
        dragX = sg.width() - 20 - kDragSize - kGlassMargin; // 本体右缘距屏 20
        textX = dragX - winW;                               // 文字右缘 = 窗口左缘
    } else if (isLeft) {
        dragX = 20 - kGlassMargin;                          // 本体左缘距屏 20
        textX = dragX + kDragSize + 2 * kGlassMargin;        // 文字左缘 = 窗口右缘
    } else {
        textX = (sg.width() - cs.width()) / 2 - padL;        // 中列：主窗口居中
        dragX = textX - (kDragSize + 2 * kGlassMargin);      // 按钮挂在中线外侧
    }
    const int dragY = by + kDragIconCenterY - kDragSize / 2 - kGlassMargin;

    textRect = QRect(textX, by, winW, winH);
    dragRect = QRect(dragX, dragY, kDragSize + 2 * kGlassMargin,
                     kDragSize + 2 * kGlassMargin);
}

QRect SchoolClock::alignedDragGeometry(const QString &pos) const
{
    QRect t, d;
    alignedRects(pos, t, d);
    return d;
}

// 文字在窗口内的水平对齐（窗口宽度已按 pos 预留左右 20 内边距，
// 这里只管短行在整块宽度里往哪边靠）
void SchoolClock::applyTextAlignment()
{
    Qt::Alignment a = Qt::AlignHCenter;
    if (m_posName.contains(QStringLiteral("左")))
        a = Qt::AlignLeft;
    else if (m_posName.contains(QStringLiteral("右")))
        a = Qt::AlignRight;

    if (m_timeLabel) m_timeLabel->setAlignment(a);
    if (m_classLabel) m_classLabel->setAlignment(a);
    if (m_dateLabel) m_dateLabel->setAlignment(a);
    for (QLabel *lbl : m_countdownLabels)
        lbl->setAlignment(a);
}

void SchoolClock::applyAlignment(const QString &pos)
{
    m_posName = pos;
    applyTextAlignment();

    const bool isRight = pos.contains(QStringLiteral("右"));
    // 水平内边距（layoutRows/maintainBounds 使用）：右对齐时文字左侧留 20，
    // 其余对齐在文字右侧留 20
    m_hPadLeft = isRight ? 20 : 0;
    m_hPadRight = isRight ? 0 : 20;

    QRect tr, dr;
    alignedRects(pos, tr, dr);
    // 关键顺序：设置文字窗会同步触发 Resize → maintainBounds，它会按拖动窗
    // 的**当前**位置反推文字位置。拖动窗这时还没挪，会拿旧位置算 → 文字先被
    // 摆错一段、等下一次刷新才归位（"重置位置偏移一段再恢复"）。用 boundsGuard
    // 让这中间的 maintainBounds 直接返回
    m_boundsGuard = true;
    m_textWindow->setGeometry(tr);
    m_dragWindow->setGeometry(dr);
    m_boundsGuard = false;
    // 内边距（m_hPadLeft/Right）随对齐方式变化，行几何必须当拍重排：
    // 不排的话短行会停在旧的 x 上（20px 偏差），要等下一秒 refreshTexts
    // 里的 layoutRows 才归位——"重置位置偏移一段再恢复"就是它
    layoutRows();
}

// 文本刷新导致时钟窗口尺寸变化时，锚定相应边缘
// （右对齐锚图标右缘、底部对齐锚下缘），避免撑出屏幕
void SchoolClock::maintainBounds()
{
    if (m_boundsGuard)
        return;
    m_boundsGuard = true;

    // 内容尺寸自算（无布局）：textBlockSize() = 各段行 sizeHint 之和
    const QSize cs = textBlockSize();
    const QSize target(cs.width() + m_hPadLeft + m_hPadRight, cs.height());

    int tx, ty = m_textWindow->y();
    if (m_posName.contains(QStringLiteral("右")))
        tx = m_dragWindow->x() - target.width();
    else
        tx = m_dragWindow->x() + m_dragWindow->width();

    const int vShift = m_textWindow->height() - target.height();
    if (m_posName.contains(QStringLiteral("下")))
        ty += vShift; // 底行：加高向上顶
    else if (!m_posName.contains(QStringLiteral("上")))
        ty += vShift / 2; // 中行：上下各半
    // 顶行：ty 不变，向下伸

    // 尺寸或位置任一不符都要纠正（位置曾被外部改动而尺寸未变时也要重新锚定）
    if (target != m_textWindow->size() || m_textWindow->pos() != QPoint(tx, ty))
        m_textWindow->setGeometry(tx, ty, target.width(), target.height());

    m_boundsGuard = false;
}

// 全部未过期倒计时的逐行文案（列表已按日期升序）；过期事件自动消失
QVector<QString> SchoolClock::countdownTexts(const QDate &today) const
{
    QVector<QString> texts;
    for (const AppSettings::CountdownItem &item : m_countdownItems) {
        if (item.date < today)
            continue;
        const int days = static_cast<int>(today.daysTo(item.date));
        texts.append(I18n::textN(QStringLiteral("距离 %1 还剩 %2 天"), days).arg(item.name).arg(days));
    }
    return texts;
}

void SchoolClock::loadCountdowns()
{
    m_countdownItems = AppSettings::countdowns();
}

// 对齐倒计时行 label 数量与文案数量（幂等，数量不变时零开销）
// 全部行绝对定位：时间/课程/日期从 y=0 依次向下（各按 sizeHint 高度+2px 呼吸），
// 倒计时行接在日期行下方。行宽=窗口内容宽（对齐由各 label 的 alignment 处理）。
// 课程行 y 只依赖时间行高（常量）——倒计时增删影响不到它
void SchoolClock::layoutRows()
{
    const int w = m_textWindow->width() - m_hPadLeft - m_hPadRight;
    int y = 0;
    const int hTime = qMax(1, textRowSize(m_timeLabel, m_renderTexts[0]).height());
    m_timeLabel->setGeometry(m_hPadLeft, y, w, hTime);
    y += hTime + 2;
    const int hCls = qMax(1, textRowSize(m_classLabel, m_renderTexts[1]).height());
    m_classLabel->setGeometry(m_hPadLeft, y, w, hCls);
    y += hCls + 2;
    if (m_renderTexts[2].isEmpty()) {
        m_dateLabel->hide(); // 日期 / 农历 / 天气都不显示：整行收起，倒计时行顶上来
    } else {
        const int hDate = qMax(1, textRowSize(m_dateLabel, m_renderTexts[2]).height());
        m_dateLabel->setGeometry(m_hPadLeft, y, w, hDate);
        m_dateLabel->show();
        y += hDate + 2;
    }
    for (int i = 0; i < m_countdownLabels.size(); ++i) {
        const int h = qMax(1, textRowSize(m_countdownLabels[i], m_countdownTexts.value(i)).height());
        m_countdownLabels[i]->setGeometry(m_hPadLeft, y, w, h);
        y += h;
    }
}

// 与设置页“立即更改”完全同一套判定：时钟是否已在目标位置。
// 上次位置模式与“立即更改”一致——恒视为已就位（灰）；
// 九宫格模式目标=DefaultAlign 的九宫格位（±3px 容差）
bool SchoolClock::isAtTargetPosition() const
{
    const QString mode = AppSettings::defaultAlignment();
    if (mode == QStringLiteral("上次位置"))
        return true;
    const QRect want = alignedDragGeometry(mode);
    const QRect cur = m_dragWindow->geometry();
    return qAbs(want.x() - cur.x()) <= 3 && qAbs(want.y() - cur.y()) <= 3;
}

void SchoolClock::syncCountdownLabels()
{
    while (m_countdownLabels.size() > m_countdownTexts.size()) {
        QLabel *lbl = m_countdownLabels.takeLast();
        lbl->setParent(nullptr); // 脱离窗口（无布局），等 deleteLater 回收
        lbl->deleteLater();
    }
    while (m_countdownLabels.size() < m_countdownTexts.size()) {
        // 字色从文字窗继承（applyTextColor），新行天然与其他行同色；字体取“倒计时”行设置
        QLabel *lbl = new QLabel(m_textWindow);
        lbl->setFont(lineFontFor(AppSettings::LineCountdown));
        lbl->show();
        m_countdownLabels.append(lbl);
    }
    // 文字模式才写 text；高对比度模式下 label 显示反色 pixmap（text/pixmap 互斥，
    // 写 text 会清掉 pixmap），由 recompositeContrastLabels 负责
    if (!m_contrastActive) {
        for (int i = 0; i < m_countdownLabels.size(); ++i)
            m_countdownLabels[i]->setText(m_countdownTexts[i]);
    }
    applyTextAlignment();
    layoutRows();
}

void SchoolClock::refreshTexts()
{
    const QDateTime now = effectiveNow();

    m_renderTexts[0] = now.time().toString(QStringLiteral("HH:mm:ss"));
    m_renderTexts[1] = classStatus(now);

    m_renderTexts[2] = dateLineText(now);
    m_countdownTexts = countdownTexts(now.date());
    syncCountdownLabels();

    // 高对比度模式下 label 显示反色 pixmap（text/pixmap 互斥），文本走缓存；
    // 其余主题用普通文字渲染
    if (!m_contrastActive) {
        m_timeLabel->setText(m_renderTexts[0]);
        m_classLabel->setText(m_renderTexts[1]);
        m_dateLabel->setText(m_renderTexts[2]);
        for (int i = 0; i < m_countdownLabels.size(); ++i)
            m_countdownLabels[i]->setText(m_countdownTexts[i]);
    }

    // 先按文字定窗口尺寸，再按最终几何摆全部行（宽度变化也跟随）
    maintainBounds();
    layoutRows();

    // 高对比度模式：时钟被移动过、或窗口因文字变长/变短而改了尺寸，缓存的反色底
    // 已对不上——立即按新几何重抓（WDA 下零可见），再合成本拍文字
    if (m_contrastActive) {
        const qreal dpr = m_textWindow->devicePixelRatioF();
        const QSize physSize(qRound(m_textWindow->width() * dpr), qRound(m_textWindow->height() * dpr));
        if (m_textWindow->pos() != m_contrastBgPos || m_contrastBg.size() != physSize)
            grabContrastBackground(false); // 新位置/新尺寸直接生效，不渐变
        recompositeContrastLabels();
    }
}

// 日期行：按设置显示“日期 | 农历 · 节气 | 天气”中的几项（当前语言）。
// 中文 “12月05日 星期六 | 十月廿七 | 多云 7℃”，英文 “Sat, Dec 5 | Lunar 10/27 | Cloudy 7°C”
QString SchoolClock::dateLineText(const QDateTime &now) const
{
    QStringList parts;
    if (m_showDate) {
        if (I18n::isEnglish())
            parts << QLocale(QLocale::English).toString(now.date(), QStringLiteral("ddd, MMM d"));
        else
            parts << now.date().toString(QStringLiteral("MM月dd日")) + QLatin1Char(' ')
                         + I18n::weekdayLong(now.date().dayOfWeek() - 1);
    }
    if (m_showLunar) {
        const QString lunar = lunarDateText(now.date());
        if (!lunar.isEmpty())
            parts << lunar;
    }
    if (m_showWeather) {
        const QString weather = Weather::Service::instance()->displayText();
        if (!weather.isEmpty())
            parts << weather;
    }
    return parts.join(QStringLiteral(" | "));
}

QString SchoolClock::lunarDateText(const QDate &date) const
{
    try {
        const tyme::SolarDay solarDay =
            tyme::SolarDay::from_ymd(date.year(), date.month(), date.day());
        const tyme::LunarDay lunarDay = solarDay.get_lunar_day();
        const tyme::LunarMonth lunarMonth = lunarDay.get_lunar_month();

        QString suffix;
        if (I18n::isEnglish()) {
            // 农历月日没有通行的英文名：写成数字（闰月注明）
            suffix = QStringLiteral("Lunar %1%2/%3")
                         .arg(lunarMonth.is_leap() ? QStringLiteral("leap ") : QString())
                         .arg(std::abs(lunarMonth.get_month()))
                         .arg(lunarDay.get_day());
        } else {
            suffix = I18n::lunarName(QString::fromStdString(lunarMonth.get_name()))
                     + I18n::lunarName(QString::fromStdString(lunarDay.get_name()));
        }

        // 当天恰为节气日时追加节气名
        const tyme::SolarTermDay termDay = solarDay.get_term_day();
        if (termDay.get_day_index() == 0)
            suffix += QStringLiteral(" · ")
                      + I18n::lunarName(QString::fromStdString(termDay.get_solar_term().get_name()));
        return suffix;
    } catch (...) {
        return QString();
    }
}

QString SchoolClock::remainingText(int seconds)
{
    const int h = seconds / 3600;
    const int m = (seconds % 3600) / 60;
    const int s = seconds % 60;

    QString res;
    if (h > 0)
        res += TR("%1时").arg(h);
    res += TR("%1分%2秒").arg(m).arg(s);
    return res;
}

QString SchoolClock::classStatus(const QDateTime &now) const
{
    if (!m_schedule.isValid())
        return TR("未能成功载入课程表");

    const int weekday = now.date().dayOfWeek() - 1; // 0=周一
    // 调休：今日临时改用所选星期的课表。每天的课与时间各自独立（课程表按星期分别设置）；
    // 周六 / 周日没排课就是“周末愉快”，排了课（如周六补课）则与平日一样显示
    const int swapDay = ScheduleSwap::activeDay();
    const int schedDay = (swapDay >= 0) ? swapDay : weekday;
    const QVector<ClassPeriod> &daySched = m_schedule.day(schedDay);
    if (daySched.isEmpty() && schedDay > 4)
        return TR("周末愉快");
    // 倒计时与显示秒数校准：时间标签显示 HH:mm:ss（毫秒截断），课表比较与剩余
    // 秒数也必须用截断到整秒的时间——否则 msecsTo/1000 向下取整会让“还剩0秒”
    // 在显示秒 59 时提前出现（应为 1），00 秒才归零
    const QTime raw = now.time();
    const QTime nowTime = QTime(raw.hour(), raw.minute(), raw.second());
    // 上下课时间补偿：正数提前（铃早响 → 倒计时相应提前归零），负数延后。
    // 边界时刻统一平移，上课判定与剩余秒数共用同一套有效边界
    const int offsetMs = qRound(AppSettings::timeOffsetSeconds() * 1000.0);

    for (const ClassPeriod &item : daySched) {
        const QTime effStart = item.start.addMSecs(-offsetMs);
        const QTime effEnd = item.end.addMSecs(-offsetMs);
        if (effStart <= nowTime && nowTime <= effEnd)
            return TR("正在上课：%1 还剩%2下课")
                .arg(item.name,
                     remainingText(static_cast<int>(nowTime.msecsTo(effEnd) / 1000)));
        if (nowTime < effStart)
            return TR("下节课：%1 还剩%2上课")
                .arg(item.name,
                     remainingText(static_cast<int>(nowTime.msecsTo(effStart) / 1000)));
    }

    // 当天课程已结束：预告次日第一节课（按次日自己的课表）；次日没有课则只显示“已放学”
    const QDate tomorrow = now.date().addDays(1);
    const QVector<ClassPeriod> &nextDay = m_schedule.day(tomorrow.dayOfWeek() - 1); // 0=周一
    if (!nextDay.isEmpty())
        return TR("明日第一节课：%1").arg(nextDay.first().name);
    return TR("已放学");
}

bool SchoolClock::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_textWindow) {
        if (event->type() == QEvent::Resize) {
            // 文字窗尺寸被任何一方改动后立即重新锚定，杜绝“右缘压进拖动按钮”的瞬态
            maintainBounds();
#ifdef Q_OS_WIN
            updateClickFadeRect(); // 点击淡出的命中矩形跟随窗口几何
#endif
            return false;
        }
        return false;
    }

    // ── 拖动按钮：按压 / 拖动 / 松开全部在顶层拖动窗上处理 ──────────────
    // 玻璃子控件设了 WA_TransparentForMouseEvents，鼠标事件直达窗口；
    // 命中判定收在玻璃本体的矩形内（外圈 12px 是投影留白，不算按钮）
    if (watched == m_dragWindow) {
        switch (event->type()) {
        case QEvent::MouseButtonPress: {
            auto *me = static_cast<QMouseEvent *>(event);
            // 命中区 = 玻璃本体（控件四周 kGlassMargin 是投影留白，不算按钮）
            const QRect bodyRect = m_glass
                ? m_glass->geometry().adjusted(kGlassMargin, kGlassMargin,
                                               -kGlassMargin, -kGlassMargin)
                : QRect();
            if (me->button() == Qt::LeftButton && bodyRect.contains(me->position().toPoint())) {
                m_dragPressGlobal = me->globalPosition().toPoint();
                m_dragPressWin = m_dragWindow->pos();
                m_dragPressText = m_textWindow->pos();
                m_dragging = true;
                m_envTimer.stop(); // 拖动期间停环境抓屏/反色（最贵），保跟手
                // 按下时一次宽幅抓屏（±160px），拖动期间靠它平移采样——
                // 抓屏/模糊全程不再进入鼠标移动路径，窗口才真的贴光标走
                refreshGlassBackground(kDragGrabPad);
                m_dragWindow->setCursor(Qt::ClosedHandCursor);
                // 手感：按下压扁成透镜；拖动速度从这一刻开始估计
                m_dragLastGlobal = m_dragPressGlobal;
                m_dragVel = QPointF();
                m_dragVelClock.start();
                if (m_glass)
                    m_glass->setPressed(true);
                return true;
            }
            break;
        }
        case QEvent::MouseMove: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (m_dragging && (me->buttons() & Qt::LeftButton)) {
                const QPoint delta = me->globalPosition().toPoint() - m_dragPressGlobal;
                m_dragWindow->move(m_dragPressWin + delta);
                m_textWindow->move(m_dragPressText + delta);
                // 玻璃重绘 = 纯像素管线（复用按下时的模糊图），零抓屏、零阻塞
                if (m_glass) {
                    const qreal dpr = m_dragWindow->devicePixelRatioF();
                    m_glass->setBackgroundShift(QPointF(delta.x() * dpr,
                                                        delta.y() * dpr));
                    // 速度（逻辑 px/s，轻度平滑）→ 按钮沿运动方向拉长、略落后于指针
                    const qint64 dtMs = std::max<qint64>(1, m_dragVelClock.restart());
                    const QPoint g = me->globalPosition().toPoint();
                    const QPointF v = QPointF(g - m_dragLastGlobal) * (1000.0 / double(dtMs));
                    m_dragLastGlobal = g;
                    m_dragVel = m_dragVel * 0.45 + v * 0.55;
                    m_glass->dragVelocity(m_dragVel);
                }
                return true;
            }
            break;
        }
        case QEvent::MouseButtonRelease: {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() == Qt::LeftButton && m_dragging) {
                m_dragging = false;
                m_dragWindow->setCursor(Qt::SizeAllCursor);
                if (m_glass) {
                    m_glass->setBackgroundShift(QPointF(0, 0));
                    m_glass->setPressed(false); // 松手：越过原尺寸 Q 弹回弹
                    m_glass->endDrag();         // 拉长的形变晃几下归位
                }
                refreshGlassBackground(); // 落定后按新位置重抓一次（清掉平移余量）
                m_envTimer.start(m_contrastActive ? contrastIntervalMs() : 1200);
                return true;
            }
            break;
        }
        case QEvent::Enter:
            if (m_glass)
                m_glass->setHovered(true); // 悬停：微微鼓起
            break;
        case QEvent::Leave:
            if (m_glass && !m_dragging)
                m_glass->setHovered(false);
            break;
        default:
            break;
        }
    }

    if (watched == m_dragWindow && event->type() == QEvent::ContextMenu) {
        auto *ce = static_cast<QContextMenuEvent *>(event);
        if (m_glass)
            m_glass->tap(); // 右键也给一下 Q 弹反馈
        showMenu(ce->globalPos()); // 不阻塞：菜单关掉时（closed）按鼠标位置恢复悬停态
        return true;
    }
    return QObject::eventFilter(watched, event);
}

QImage SchoolClock::grabCleanBackground() const
{
    // 返回文字窗口正后方、不含时钟自身的纯背景图（物理分辨率，DPR=1）。
    // WDA_EXCLUDEFROMCAPTURE 使窗口对屏幕捕获不可见（屏幕上照常显示），
    // 因此可以直接抓文字正后方；老系统不支持时退回块下方/上方的条带采样。
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr || m_textWindow->width() < 10)
        return QImage();

    const QRect g = m_textWindow->geometry();
    const QRect sg = scr->geometry();
    const qreal dpr = m_textWindow->devicePixelRatioF();

#ifdef Q_OS_WIN
    if (m_captureExcluded) {
        // 时钟窗口常驻“对捕获不可见”（applyCaptureExclusion），直接抓到的就是纯背景。
        // grabWindow 的宽高参数按物理像素使用（实测），须乘 DPR 才能覆盖整个窗口
        QImage img = scr->grabWindow(0, g.x(), g.y(),
                                     qRound(g.width() * dpr), qRound(g.height() * dpr))
                         .toImage()
                         .convertToFormat(QImage::Format_RGB32);
        if (img.isNull() || img.width() == 0)
            return QImage();
        const int physW = qRound(g.width() * dpr);
        const int physH = qRound(g.height() * dpr);
        if (img.width() > physW || img.height() > physH)
            img = img.copy(0, 0, physW, physH);
        img.setDevicePixelRatio(1.0); // 统一物理坐标
        return img;
    }
#endif

    // 退回：块正下方 40px 条带（出屏则改正上方）
    const int sampleH = 40;
    const int blockBottom = qMax(m_textWindow->y() + m_textWindow->height(),
                                 m_dragWindow->y() + m_dragWindow->height());
    const int blockTop = qMin(m_textWindow->y(), m_dragWindow->y());
    int sampleY = blockBottom;
    if (sampleY + sampleH > sg.bottom() + 1)
        sampleY = qMax(sg.top(), blockTop - sampleH);
    QImage img = scr->grabWindow(0, m_textWindow->x(), sampleY,
                                 qRound(m_textWindow->width() * dpr),
                                 qRound(sampleH * dpr))
                     .toImage()
                     .convertToFormat(QImage::Format_RGB32);
    if (img.isNull() || img.width() == 0)
        return QImage();
    const int physW = qRound(m_textWindow->width() * dpr);
    if (img.width() > physW)
        img = img.copy(0, 0, physW, img.height());
    img.setDevicePixelRatio(1.0);
    return img;
}

// 高对比度字色的背景分析（算法见 contrast_ink.h）：背景或配色变了才重做
void SchoolClock::rebuildInkAnalysis()
{
    m_inkMono = AppSettings::contrastMode() == QStringLiteral("黑白");
    m_inkAnalysis = ContrastInk::analyze(m_contrastBg,
                                         m_inkMono ? ContrastInk::Scheme::Mono : ContrastInk::Scheme::Color,
                                         m_textWindow->devicePixelRatioF());
}

QLabel *SchoolClock::contrastRowLabel(int row) const
{
    if (row == 0)
        return m_timeLabel;
    if (row == 1)
        return m_classLabel;
    if (row == 2)
        return m_dateLabel;
    return m_countdownLabels.value(row - 3, nullptr);
}

void SchoolClock::stepInkFades()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool running = false;
    for (int i = 0; i < m_inkFades.size(); ++i) {
        InkFade &f = m_inkFades[i];
        if (f.from.isNull())
            continue;
        QLabel *label = contrastRowLabel(i);
        const double t = (now - f.start) / 180.0;
        if (!label || !m_contrastActive || t >= 1.0) {
            if (label && m_contrastActive)
                label->setPixmap(QPixmap::fromImage(f.to));
            f = InkFade();
            continue;
        }
        const double e = t * t * (3.0 - 2.0 * t);
        label->setPixmap(QPixmap::fromImage(ContrastInk::blend(f.from, f.to, e)));
        running = true;
    }
    if (!running)
        m_inkFadeTimer->stop();
}

int SchoolClock::contrastIntervalMs() const
{
    // 设置的刷新率（Hz）换算为检测周期；1Hz 下限保证背景跟随不至于太迟钝，
    // 30Hz 上限防止抓屏频率失控（每拍 ~16ms 墙钟）
    const int hz = AppSettings::contrastRefreshRate();
    return qBound(33, 1000 / qMax(1, hz), 1000);
}

// 有效时间源：跟随系统=本地时间；网络模式=本地 UTC 时钟 + 最近一次网络校准
// 偏移，再换算到所选时区。校准失败/离线时回落系统时间（照常显示）
QDateTime SchoolClock::effectiveNow() const
{
    if (AppSettings::followSystemTime())
        return QDateTime::currentDateTime();
    QDateTime utc = QDateTime::currentDateTimeUtc().addMSecs(m_netOffsetMs);
    const QTimeZone tz = AppSettings::timeZoneObjectForDisplay(AppSettings::clockTimeZone());
    return tz.isValid() ? utc.toTimeZone(tz) : utc.toLocalTime();
}

void SchoolClock::refreshNetworkTime()
{
    // 从设置的时间服务器拉取 UTC；成功后记录“网络 UTC − 本地 UTC 时钟”偏移，
    // 之后每秒的显示都用它推算真实时间
    TimeSync::fetchUtc(AppSettings::timeServerVendor(), this,
                       [this](bool ok, const QDateTime &utc) {
                           if (!ok) {
                               Log::warning("time", QStringLiteral("network time from %1 failed").arg(AppSettings::timeServerVendor()));
                               return;
                           }
                           m_netOffsetMs =
                               utc.toMSecsSinceEpoch() - QDateTime::currentMSecsSinceEpoch();
                           Log::info("time", QStringLiteral("network time from %1: offset %2 ms")
                                                 .arg(AppSettings::timeServerVendor()).arg(m_netOffsetMs));
                           refreshTexts();
                       });
}

// 抓取拖动按钮身后的背景（WDA 排除拖动窗自身，抓到纯净背景）并缓存
void SchoolClock::refreshGlassBackground(int padLogical)
{
    if (!m_glass || !m_dragWindow)
        return;
    QScreen *scr = QGuiApplication::primaryScreen();
    if (!scr)
        return;
    const QRect g = m_dragWindow->geometry();
    const qreal dpr = m_dragWindow->devicePixelRatioF();
    // TEMP-TEST: 合成背景自检（桌面锁屏/深色时无法用屏幕取样验证玻璃观感）
    if (qEnvironmentVariableIsSet("SCHOOLCLOCK_GLASSTEST")) {
        const int padL = padLogical > 0 ? padLogical
                                       : qRound(10 + 0.20 * g.width());
        const int padPhys = qRound(padL * dpr);
        const int W = qRound(g.width() * dpr) + 2 * padPhys;
        const int H = qRound(g.height() * dpr) + 2 * padPhys;
        QImage t(W, H, QImage::Format_ARGB32);
        {
            QPainter tp(&t);
            tp.fillRect(t.rect(), QColor(0xF4, 0xF4, 0xF7));
            tp.fillRect(QRect(0, H / 3, W, H / 6), QColor(0xE8, 0x9C, 0x38));
            tp.fillRect(QRect(0, H * 2 / 3, W, H / 7), QColor(0x36, 0x6E, 0xD8));
            // 细网格：用来看清折射位移/放大是否真的发生
            tp.setPen(QPen(QColor(0x30, 0x30, 0x30, 160), qMax(1, int(1 * dpr))));
            for (int i = 0; i < W; i += qRound(6 * dpr))
                tp.drawLine(i, 0, i, H);
            for (int j = 0; j < H; j += qRound(6 * dpr))
                tp.drawLine(0, j, W, j);
            tp.setPen(QPen(QColor(0x11, 0x11, 0x11), qMax(1, int(2 * dpr))));
            tp.drawLine(0, H / 2, W, H / 2);
        }
        m_glassBg = t;
        pushGlassBackground();
        const QString tmpDir = QString::fromLocal8Bit(qgetenv("TEMP"));
        m_glass->grab().save(tmpDir + QStringLiteral("/glass_test.png"));
        m_glass->composedImage().save(tmpDir + QStringLiteral("/glass_composed.png"));
        return;
    }
#ifdef Q_OS_WIN
    // 两个时钟窗口都常驻“对捕获不可见”（applyCaptureExclusion）：抓到的就是纯背景，
    // 按钮旁边的时钟字不会被抓进来再折射出残影
    if (m_captureExcluded) {
        // 抓图区域按物理像素算：窗体外扩 pad，然后裁到屏幕内，
        // 屏幕外的部分用镜像补齐——否则 1:1 抓屏在屏幕边缘返回纯黑，
        // 折射会把这条黑边吸进玻璃（按钮贴屏幕右缘时的黑竖条）
        const int padL = padLogical > 0 ? padLogical
                                       : qRound(10 + 0.20 * g.width());
        const int padPhys = qRound(padL * dpr);
        const QRect screenPhys(0, 0, qRound(scr->geometry().width() * dpr),
                               qRound(scr->geometry().height() * dpr));
        const QRect want(qRound(g.x() * dpr) - padPhys, qRound(g.y() * dpr) - padPhys,
                         qRound(g.width() * dpr) + 2 * padPhys,
                         qRound(g.height() * dpr) + 2 * padPhys);
        const QRect onScreen = want.intersected(screenPhys);
        QImage core;
        if (!onScreen.isEmpty()) {
            // grabWindow：x/y 逻辑坐标、w/h 物理像素（Qt 的既有约定）
            core = scr->grabWindow(0, qRound(onScreen.x() / dpr), qRound(onScreen.y() / dpr),
                                   onScreen.width(), onScreen.height())
                       .toImage()
                       .convertToFormat(QImage::Format_ARGB32);
        }
        if (!core.isNull() && core.width() > 1 && core.height() > 1) {
            // 镜像补边：屏幕外的像素用最近的屏内像素镜像出来
            QImage padded(want.size(), QImage::Format_ARGB32);
            const int offX = onScreen.x() - want.x(), offY = onScreen.y() - want.y();
            const int cw = core.width(), ch = core.height();
            auto mir = [](int i, int n) {
                if (i < 0) i = -i - 1;
                if (i >= n) i = 2 * n - i - 1;
                return qBound(0, i, n - 1);
            };
            for (int y = 0; y < padded.height(); ++y) {
                QRgb *dst = reinterpret_cast<QRgb *>(padded.scanLine(y));
                const QRgb *src = reinterpret_cast<const QRgb *>(
                    core.constScanLine(mir(y - offY, ch)));
                for (int x = 0; x < padded.width(); ++x)
                    dst[x] = src[mir(x - offX, cw)];
            }
            m_glassBg = padded;
            pushGlassBackground();
        }
        return;
    }
#endif
    // 无 WDA：退回纯玻璃底（不抓错内容）
    m_glassBg = QImage();
    pushGlassBackground();
}

// 缓存背景偏移到当前按钮位置后推给玻璃控件（拖动时免重抓）
void SchoolClock::pushGlassBackground()
{
    if (!m_glass)
        return;
    m_glass->setBackground(m_glassBg);
}

void SchoolClock::applyNetworkTimeConfig()
{
    // 时间配置变化（跟随开关/服务器/时区）：跟随模式直接按系统时间刷新；
    // 网络模式立即拉取一次，成功前先用系统时间显示
    if (AppSettings::followSystemTime()) {
        refreshTexts();
        return;
    }
    refreshNetworkTime();
}

void SchoolClock::grabContrastBackground(bool allowFade)
{
    // 抓文字正后方纯背景（WDA 捕获排除，抓取过程屏幕零变化）并缓存；
    // 同时作为 adaptToEnvironment 变化检测的基线（与抓屏输出同格式，operator== 才可比）
    const QImage bg = grabCleanBackground();
    if (bg.isNull())
        return;
    m_contrastRaw = bg;
    m_contrastBg = bg; // 玻璃主题直接折射它；高对比度在它的分析结果上逐字选墨色
    m_contrastMode = AppSettings::contrastMode();
    m_contrastBgPos = m_textWindow->pos();
    if (!allowFade) {
        // 时钟被移动 / 尺寸变了：上一拍的逐字决定属于另一块屏幕区域，
        // 不拿来做迟滞，也不从旧画面渐变（否则会叠出旧位置的残影）
        m_inkDecisions.clear();
        m_inkTexts.clear();
        m_inkShown.clear();
        m_inkFades.clear();
    }
    if (m_timeMode == AppSettings::DisplayContrast || m_detailMode == AppSettings::DisplayContrast)
        rebuildInkAnalysis();
}

void SchoolClock::resetGlassTimeState()
{
    m_glassCover.clear();
    m_glassCells.clear();
    m_glassMorph = ClockGlyphs::Morph();
    m_glassText.clear();
    m_glassW = m_glassH = 0;
    m_frostImg = QImage();
    m_frostBgKey = 0;
    m_frostRadius = -1;
    if (m_glassMorphTimer)
        m_glassMorphTimer->stop();
}

// 逐行合成的“上一拍”（逐字墨色的迟滞、翻色渐变的起点）作废：字形、位置或显示方式变了
void SchoolClock::resetInkState()
{
    m_inkDecisions.clear();
    m_inkTexts.clear();
    m_inkShown.clear();
    m_inkFades.clear();
    if (m_inkFadeTimer)
        m_inkFadeTimer->stop();
}

// 时间行字体：液态玻璃默认用更粗壮的字形（Segoe UI Black），玻璃体更饱满、折射与高光更明显；
// 用户在“文字”页选了字体 / 字号时任何显示方式都按用户的来
QFont SchoolClock::lineFontFor(int line) const
{
    QFont f;
    if (line == AppSettings::LineTime && m_timeMode == AppSettings::DisplayGlass) {
        f = QFont(QStringLiteral("Segoe UI"));
        f.setWeight(QFont::Black);
        f.setPointSize(40);
    } else {
        f.setFamilies({QStringLiteral("Microsoft YaHei UI")});
        switch (line) {
        case AppSettings::LineTime:
            f.setPointSize(36);
            f.setBold(true);
            break;
        case AppSettings::LineStatus:
            f.setPointSize(14);
            f.setBold(false);
            break;
        default: // 日期、倒计时
            f.setPointSize(16);
            f.setBold(true);
            break;
        }
    }
    const AppSettings::LineFont custom = AppSettings::lineFont(line);
    if (!custom.family.isEmpty())
        f.setFamilies({custom.family});
    if (custom.pointSize > 0)
        f.setPointSize(custom.pointSize);
    return f;
}

void SchoolClock::applyLineFonts()
{
    m_timeLabel->setFont(lineFontFor(AppSettings::LineTime));
    m_timeLabel->setMonospace(m_monoTime);
    m_classLabel->setFont(lineFontFor(AppSettings::LineStatus));
    m_dateLabel->setFont(lineFontFor(AppSettings::LineDate));
    for (QLabel *lbl : m_countdownLabels)
        lbl->setFont(lineFontFor(AppSettings::LineCountdown));
    // 字形全变了：玻璃形变 / 逐字墨色的“上一拍”都作废
    resetGlassTimeState();
    resetInkState();
}

// 外观类设置变了（设置窗口里的改动或“重置”）：重读、重排、重新合成，立即生效
void SchoolClock::applySettings()
{
    if (m_exiting)
        return;
    const int oldTime = m_timeMode, oldDetail = m_detailMode;
    m_monoTime = AppSettings::timeMonospace();
    m_glassParams = AppSettings::glassParams();
    m_timeMode = AppSettings::timeDisplay();
    m_detailMode = AppSettings::detailDisplay();
    m_showDate = AppSettings::showDate();
    m_showLunar = AppSettings::showLunar();
    m_showWeather = AppSettings::showWeather();
    Weather::Service::instance()->setEnabled(m_showWeather);
    if (oldTime != m_timeMode || oldDetail != m_detailMode)
        Log::info("clock", QStringLiteral("display: time %1, details %2").arg(m_timeMode).arg(m_detailMode));
    applyLineFonts();
    refreshTexts(); // 日期行内容、窗口尺寸、行位置按新设置重排（合成模式下顺带重抓身后、重新合成）
    if (m_contrastActive) {
        grabContrastBackground(false); // 窗口尺寸可能跟着变了：按新几何重抓身后
        recompositeContrastLabels();
    }
    adaptToEnvironment(); // 显示方式变了：立即进入 / 离开合成模式，不等下一个环境周期
    applyUserOpacity(AppSettings::clockOpacity() / 100.0);
#ifdef Q_OS_WIN
    updateClickFadeRect();
#endif
}

void SchoolClock::previewGlassParams(const AppSettings::GlassParams &params)
{
    m_glassParams = AppSettings::clampGlassParams(params);
    m_frostImg = QImage(); // 磨砂程度可能变了
    if (m_contrastActive && m_glassStyle && !m_contrastBg.isNull())
        recomposeGlassTime();
}

void SchoolClock::reloadSchedule()
{
    m_schedule = Schedule();
    Log::info("schedule", m_schedule.isValid() ? QStringLiteral("timetable reloaded") : QStringLiteral("timetable reload failed"));
    refreshTexts();
}

// 文字 → 覆盖率场（物理像素，与 label 同尺寸、同对齐）；放不下时逐像素缩字，与反色合成同一规则。
// monospace：等距格子排布（时间行）；cells 返回每个字符的横向范围（跳秒只形变变化的字）
std::vector<float> SchoolClock::glyphCover(const QLabel *label, const QString &text, int mw, int mh, QFont font,
                                           bool monospace, ClockGlyphs::Cells *cells) const
{
    const qreal dpr = m_textWindow->devicePixelRatioF();
    if (font.pointSizeF() > 0)
        font.setPixelSize(qMax(1, qRound(font.pointSizeF() * 4.0 / 3.0 * dpr)));
    return ClockGlyphs::coverField(text, font, mw, mh, label->alignment(), monospace, cells);
}

// 液态玻璃时间行：数字是玻璃——覆盖率场 → 高度场 → 法线 → 折射身后桌面 + 双弧高光 + 柔和外投影；
// 秒数变化时新旧字形的场做“黏稠插值”（模糊后取阈值的等值线在移动）——数字像液体一样融化、
// 再凝成下一个数字，约 0.34 秒。只有变了的字参与（11:40:00 → 01 只有最后一位在变），其余字逐像素不动。
// 折射 / 厚度 / 磨砂 / 色散 / 高光 / 投影按“液态玻璃”页的参数缩放（100% = 缺省观感）；
// 磨砂在“清透”与“磨砂”两种观感之间连续过渡，透过数字看到的身后先模糊，再加乳白与细颗粒
void SchoolClock::recomposeGlassTime()
{
    const qreal dpr = m_textWindow->devicePixelRatioF();
    const QImage &bg = m_contrastBg;
    const QString &text = m_renderTexts[0];
    const QRect lr = m_timeLabel->geometry();
    if (bg.isNull() || text.isEmpty() || lr.width() > m_textWindow->width() || lr.height() > m_textWindow->height())
        return;
    const int mw = qMax(1, qRound(lr.width() * dpr));
    const int mh = qMax(1, qRound(lr.height() * dpr));
    if (text != m_glassText || mw != m_glassW || mh != m_glassH) {
        ClockGlyphs::Cells cells;
        std::vector<float> cover = glyphCover(m_timeLabel, text, mw, mh, m_timeLabel->font(), m_monoTime, &cells);
        // 跳秒：只让变了的字液态形变（模糊场也只含它们），不变的字一个像素都不动
        const bool sameBox = !m_glassCover.empty() && mw == m_glassW && mh == m_glassH;
        if (sameBox
            && ClockGlyphs::beginMorph(m_glassMorph, m_glassCover, cover, mw, mh, m_glassText, text, m_glassCells,
                                       cells, 2.4 * dpr)) {
            m_glassMorphStart = QDateTime::currentMSecsSinceEpoch();
            m_glassMorphTimer->start();
        } else {
            m_glassMorph = ClockGlyphs::Morph();
        }
        m_glassCover = std::move(cover);
        m_glassCells = std::move(cells);
        m_glassW = mw;
        m_glassH = mh;
        m_glassText = text;
    }
    std::vector<float> field = m_glassCover;
    if (m_glassMorph.active()) {
        const double t = (QDateTime::currentMSecsSinceEpoch() - m_glassMorphStart) / 340.0;
        if (t >= 1.0) {
            m_glassMorph = ClockGlyphs::Morph();
            m_glassMorphTimer->stop();
        } else {
            ClockGlyphs::applyMorph(m_glassMorph, m_glassCover, field, t);
        }
    }
    const double px = m_timeLabel->font().pointSizeF() * 4.0 / 3.0;
    const LiquidLens::FieldStyle st = ClockGlyphs::glassTimeStyle(m_glassParams, px, m_glassBgLight);
    const QRect r(qRound(lr.x() * dpr), qRound(lr.y() * dpr), mw, mh);
    QImage behind = bg.copy(r).convertToFormat(QImage::Format_RGB32);
    const int blur = ClockGlyphs::glassFrostRadius(m_glassParams, dpr);
    if (blur >= 1) {
        // 身后的模糊（背景 / 几何 / 磨砂程度不变就复用）
        if (m_frostImg.isNull() || m_frostBgKey != m_contrastBg.cacheKey() || m_frostRect != r || m_frostRadius != blur) {
            m_frostImg = behind;
            GlassBackdrop::boxBlur(m_frostImg, blur, 3);
            m_frostBgKey = m_contrastBg.cacheKey();
            m_frostRect = r;
            m_frostRadius = blur;
        }
        behind = m_frostImg;
    }
    m_timeLabel->setPixmap(QPixmap::fromImage(LiquidLens::renderField(field, mw, mh, behind, st, dpr)));
}

// 黑白行（合成模式下）：纯色字 + 柔和光晕（亮背景深字白晕、暗背景白字黑晕），任何背景上都清楚
QImage SchoolClock::composeMonoRow(const std::vector<float> &cover, int mw, int mh, bool lightInk) const
{
    const qreal dpr = m_textWindow->devicePixelRatioF();
    std::vector<float> soft = cover;
    LiquidLens::blurField(soft, mw, mh, 1.8 * dpr);
    const QColor ink = lightInk ? QColor(Qt::white) : QColor(0x14, 0x14, 0x18);
    const QColor halo = lightInk ? QColor(0, 0, 0) : QColor(255, 255, 255);
    const double haloAlpha = lightInk ? 0.50 : 0.60;
    QImage out(mw, mh, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < mh; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < mw; ++x) {
            const size_t i = size_t(y) * mw + x;
            const double c = cover[i];
            const double h = std::min(1.0, double(soft[i]) * 1.8) * haloAlpha * (1.0 - c);
            const double A = c + h;
            line[x] = qRgba(int(ink.red() * c + halo.red() * h + 0.5), int(ink.green() * c + halo.green() * h + 0.5),
                            int(ink.blue() * c + halo.blue() * h + 0.5), int(std::min(1.0, A) * 255.0 + 0.5));
        }
    }
    out.setDevicePixelRatio(dpr);
    return out;
}

// 合成模式：每一行按自己的显示方式合成 pixmap（时间行可以是玻璃 / 高对比度 / 黑白，其余行高对比度 / 黑白）
void SchoolClock::recompositeContrastLabels()
{
    if (m_contrastBg.isNull()) {
        // 首帧背景未就绪：排队重抓后本函数会随刷新周期再次执行
        QTimer::singleShot(0, this, [this] {
            if (m_contrastActive && m_contrastBg.isNull() && !m_contrastGrabbing)
                grabContrastBackground(false);
        });
        return;
    }

    // 有高对比度行：背景分析与当前背景 / 配色不符（刚进入、尺寸变了、切了黑白 ⇄ 彩色）就先重做
    const bool anyContrast =
        m_timeMode == AppSettings::DisplayContrast || m_detailMode == AppSettings::DisplayContrast;
    if (anyContrast) {
        const bool mono = AppSettings::contrastMode() == QStringLiteral("黑白");
        if (m_inkAnalysis.isNull() || m_inkAnalysis.w != m_contrastBg.width() || m_inkAnalysis.h != m_contrastBg.height()
            || m_inkMono != mono)
            rebuildInkAnalysis();
    }
    const ContrastInk::Scheme scheme = m_inkMono ? ContrastInk::Scheme::Mono : ContrastInk::Scheme::Color;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    struct Row
    {
        QLabel *label;
        const QString *text;
    };
    QVector<Row> rows;
    rows.append({m_timeLabel, &m_renderTexts[0]});
    rows.append({m_classLabel, &m_renderTexts[1]});
    rows.append({m_dateLabel, &m_renderTexts[2]});
    for (int i = 0; i < m_countdownLabels.size(); ++i)
        rows.append({m_countdownLabels[i], &m_countdownTexts[i]});
    const qreal dpr = m_textWindow->devicePixelRatioF();
    m_inkDecisions.resize(rows.size());
    m_inkTexts.resize(rows.size());
    m_inkShown.resize(rows.size());
    m_inkFades.resize(rows.size());

    for (int i = 0; i < rows.size(); ++i) {
        const QString text = *rows[i].text;
        QLabel *label = rows[i].label;
        if (text.isEmpty()) {
            // 这一行不显示了（日期行的三项全关）：清掉旧画面与它的“上一拍”
            label->setPixmap(QPixmap());
            m_inkDecisions[i].clear();
            m_inkTexts[i].clear();
            m_inkShown[i] = QImage();
            m_inkFades[i] = InkFade();
            continue;
        }
        const int mode = i == 0 ? m_timeMode : m_detailMode;
        if (i == 0 && mode == AppSettings::DisplayGlass) {
            recomposeGlassTime();
            continue;
        }
        const QRect lr = label->geometry(); // 相对文字窗口（逻辑）
        // 未布置守卫：新行在 layout 惰性布置前 geometry 仍是构造默认（640x480，
        // 超出父窗口）——用它会生成超大图撑爆窗口、把后续行推到远处。
        // 跳过本拍，下一刷新周期布置完成后正常合成
        if (lr.width() > m_textWindow->width() || lr.height() > m_textWindow->height())
            continue;

        // 字体改为显式像素尺寸：QImage 上的 pointSize 换算与屏幕不一致，
        // 会导致文字度量偏大、被排版矩形错误换行/裁剪
        QFont font = label->font();
        if (font.pointSizeF() > 0)
            font.setPixelSize(qMax(1, qRound(font.pointSizeF() * 4.0 / 3.0 * dpr)));

        const int mw = qMax(1, qRound(lr.width() * dpr));
        const int mh = qMax(1, qRound(lr.height() * dpr));

        // 蒙版字体由 pointSize 换算而来（4/3×dpr 取整），advance 可能比 label 自身渲染宽几像素——
        // 右对齐时最左笔画尖端会被裁。逐像素缩小蒙版字体直到放得进 mw，文本永远完整落在 label 区域内。
        // 时间行“等距数字”：每个数字占同宽格子（与文字模式 / 玻璃同一排布）
        const bool monoRow = (i == 0) && m_monoTime;
        while (ClockGlyphs::layoutWidth(font, text, monoRow) > mw && font.pixelSize() > 1)
            font.setPixelSize(font.pixelSize() - 1);
        const Qt::Alignment align = label->alignment();

        // 每个字的横向范围（翻色渐变、跳秒只渐变变化的字都按它）
        QVector<QPair<int, int>> cells;
        QVector<ContrastInk::Decision> decisions;
        QImage out;
        if (mode == AppSettings::DisplayContrast) {
            // 高对比度：逐字选墨色、按需描边（ContrastInk）
            const ContrastInk::RowMask rm = ContrastInk::rowMask(text, font, mw, mh, align, monoRow);
            const QRect src(qRound(lr.x() * dpr), qRound(lr.y() * dpr), mw, mh);
            out = ContrastInk::composeRow(m_inkAnalysis, scheme, src, rm, m_inkDecisions[i], &decisions, dpr);
            cells = rm.cells;
        } else {
            // 黑白：整行一种墨色（按身后平均明暗），带柔和光晕
            ClockGlyphs::Cells cc;
            const std::vector<float> cover = ClockGlyphs::coverField(text, font, mw, mh, align, monoRow, &cc);
            const bool lightInk = !m_glassBgLight;
            out = composeMonoRow(cover, mw, mh, lightInk);
            decisions.append({0, lightInk});
            for (const auto &c : cc)
                cells.append({c.first, c.second});
        }
        out.setDevicePixelRatio(dpr); // 让 QLabel 以正确的逻辑尺寸显示

        // 同一行字、同尺寸，只是有字因身后变化翻了色 → 约 0.18 秒渐变过去；文字本身变了就直接换
        // （时间行等距排布时例外：跳秒只让变了的那几个字渐变，见下）
        const QString oldText = m_inkTexts[i];
        const QImage oldShown = m_inkShown[i];
        const bool sameText = oldText == text && oldShown.size() == out.size();
        bool flipped = false;
        if (sameText) {
            const int tol = std::max(3, qRound(3.0 * dpr));
            for (const ContrastInk::Decision &d : decisions) {
                for (const ContrastInk::Decision &p : m_inkDecisions[i]) {
                    if (std::abs(p.cx - d.cx) <= tol && p.lightInk != d.lightInk)
                        flipped = true;
                }
            }
        }
        m_inkDecisions[i] = decisions;
        m_inkTexts[i] = text;
        InkFade &fade = m_inkFades[i];
        if (!sameText && monoRow && !oldShown.isNull() && oldShown.size() == out.size()
            && oldText.size() == text.size() && cells.size() == text.size()) {
            // 跳秒：起点 = 新画面，只把变了的字所在的格子换回旧画面——渐变只发生在那几个字上，
            // 不变的字直接就是终态，纹丝不动
            QImage from = out.copy();
            for (int j = 0; j < text.size(); ++j) {
                if (oldText.at(j) != text.at(j))
                    copyColumns(from, oldShown, cells[j].first, cells[j].second);
            }
            fade.from = from;
            fade.to = out;
            fade.start = nowMs;
            label->setPixmap(QPixmap::fromImage(from));
            m_inkFadeTimer->start();
        } else if (!sameText) {
            fade = InkFade();
            label->setPixmap(QPixmap::fromImage(out));
        } else if (flipped) {
            // 渐变途中又翻：从此刻画面接着渐变，不跳回起点
            QImage from = m_inkShown[i];
            if (!fade.from.isNull()) {
                const double t = std::clamp((nowMs - fade.start) / 180.0, 0.0, 1.0);
                from = ContrastInk::blend(fade.from, fade.to, t * t * (3.0 - 2.0 * t));
            }
            fade.from = from;
            fade.to = out;
            fade.start = nowMs;
            label->setPixmap(QPixmap::fromImage(from));
            m_inkFadeTimer->start();
        } else if (!fade.from.isNull()) {
            fade.to = out; // 渐变途中身后又小变：终点跟着更新
        } else {
            label->setPixmap(QPixmap::fromImage(out));
        }
        m_inkShown[i] = out;
    }
}

void SchoolClock::adaptToEnvironment()
{
#ifdef Q_OS_WIN
    updateClickFadeRect(); // 点击淡出命中矩形跟随拖动/对齐移动
#endif
    refreshGlassBackground(); // 液态玻璃背景实时跟随（WDA 零可见）
    // 抓文字正后方的纯背景（WDA 捕获排除，屏幕零变化）；
    // 黑白主题的切换判定与高对比度的反色蒙版都基于这张图
    const QImage bg = grabCleanBackground();
    if (bg.isNull())
        return;

    // 计算亮度均值与标准差（隔点采样降低开销）
    double sum = 0.0, sumSq = 0.0;
    long n = 0;
    for (int yy = 0; yy < bg.height(); yy += 2) {
        const QRgb *line = reinterpret_cast<const QRgb *>(bg.constScanLine(yy));
        for (int xx = 0; xx < bg.width(); xx += 2) {
            const QRgb px = line[xx];
            const double luma = 0.299 * qRed(px) + 0.587 * qGreen(px) + 0.114 * qBlue(px);
            sum += luma;
            sumSq += luma * luma;
            ++n;
        }
    }
    if (n == 0)
        return;

    const double avgLuma = sum / n;
    const double stddev = std::sqrt(qMax(0.0, sumSq / n - avgLuma * avgLuma));

    // 显示方式：两者都是黑白 = 文字模式（极端亮度才换字色、中间保持 + 复杂背景降低不透明度）；
    // 否则 = 合成模式：每一行合成为 pixmap（玻璃时间 / 高对比度逐字墨色 / 黑白纯色字 + 光晕），
    // 按设置的刷新率重抓身后、不透明度恒定
    const bool useGlass = m_timeMode == AppSettings::DisplayGlass;
    const bool anyContrast =
        m_timeMode == AppSettings::DisplayContrast || m_detailMode == AppSettings::DisplayContrast;
    const bool useContrast = m_timeMode != AppSettings::DisplayMono || m_detailMode != AppSettings::DisplayMono;

    if (useContrast) {
        // 合成模式里的黑白行（与玻璃时间并列的其余行等）：亮背景用深色字（迟滞带 110~150 防抖）
        if (avgLuma > 150.0)
            m_glassBgLight = true;
        else if (avgLuma < 110.0)
            m_glassBgLight = false;
        else if (m_firstAdapt)
            m_glassBgLight = avgLuma > 130.0;
        // 进入高对比度：label 切到 pixmap 模式（text 清空，文本在 m_renderTexts）
        if (!m_contrastActive) {
            m_contrastActive = true;
            m_contrastStaticStreak = 0;
            // 实时蒙版：高对比度下环境周期提到设置的刷新率（默认 125ms=8fps），
            // 背景没变时每次只做一次逐像素比较即短路，CPU 开销可控
            m_envTimer.start(contrastIntervalMs());
            // label 切到 pixmap 模式（text/pixmap 互斥）。窗口尺寸按 m_renderTexts
            // 的文字量算（textRowSize），清 text 不会让窗口塌缩，无需锁存尺寸
            for (QLabel *lbl : QVector<QLabel *>{m_timeLabel, m_classLabel, m_dateLabel} + m_countdownLabels)
                lbl->setText(QString());
            m_contrastBg = QImage(); // 强制下方按当前几何重抓
        }
        // 显示方式变了（刚进入合成模式、时间行换成 / 换掉玻璃、某类行在黑白 ⇄ 高对比度间切换）：
        // 时间行字体可能已随之换了（玻璃用更粗的字形）→ 窗口尺寸跟着变，按新几何立即重抓背景再整体
        // 重新合成，旧画面不拿来渐变
        if (m_glassStyle != useGlass || m_composedTime != m_timeMode || m_composedDetail != m_detailMode) {
            m_glassStyle = useGlass;
            m_composedTime = m_timeMode;
            m_composedDetail = m_detailMode;
            resetGlassTimeState();
            resetInkState();
            maintainBounds();
            layoutRows();
            grabContrastBackground(false);
            recompositeContrastLabels();
            m_firstAdapt = false;
            return;
        }
        // 实时变化检测：本次原始抓图与基线逐像素一致（含时钟未移动）时，
        // 跳过分析/合成/上屏，本周期只保留统计刷新——静止背景零合成开销。
        // 配色模式变化也视为变化（否则静态背景下切换彩色/黑白不会重新合成）
        const bool moved = m_textWindow->pos() != m_contrastBgPos;
        const bool changed = (m_contrastBg.isNull() || moved || m_contrastRaw != bg
                              || m_contrastMode != AppSettings::contrastMode());
        if (changed) {
            if (moved) {
                // 换了一块屏幕区域：上一拍的逐字决定不再适用（不做迟滞、不从旧画面渐变）
                m_inkDecisions.clear();
                m_inkTexts.clear();
                m_inkShown.clear();
                m_inkFades.clear();
            }
            m_contrastRaw = bg;
            m_contrastBg = bg; // 玻璃折射原始背景；高对比度在其分析结果上逐字选墨色
            m_contrastMode = AppSettings::contrastMode();
            m_contrastBgPos = m_textWindow->pos();
            if (anyContrast)
                rebuildInkAnalysis();
            recompositeContrastLabels();
        }
        // 静止检测节流：连续 8 拍（约 1s）无变化后把检测周期放宽一倍——静态
        // 桌面下抓屏是唯一大头（实测 ~16ms/拍墙钟），放慢一倍检测即省一半
        // 占用；任何变化（含时钟被拖动）下一拍立即回基准周期
        const int baseMs = contrastIntervalMs();
        if (!changed) {
            ++m_contrastStaticStreak;
            if (m_contrastStaticStreak >= 8 && m_envTimer.interval() != 2 * baseMs)
                m_envTimer.start(2 * baseMs);
        } else {
            m_contrastStaticStreak = 0;
            if (m_envTimer.interval() != baseMs)
                m_envTimer.start(baseMs);
        }
        if (std::fabs(0.96 - m_targetAlpha) > 0.02) {
            m_targetAlpha = 0.96;
            startAlphaAnimation();
        }
        m_firstAdapt = false;
        return;
    }

    // 离开合成模式（两者都改成了黑白）：清合成图、恢复普通文字（颜色由调色板/动画管理）
    if (m_contrastActive) {
        m_contrastActive = false;
        m_glassStyle = false;
        m_composedTime = m_composedDetail = -1;
        resetGlassTimeState();
        m_envTimer.start(1200); // 还原常规环境周期
        m_contrastBg = QImage();
        m_contrastRaw = QImage();
        m_inkAnalysis = ContrastInk::Analysis();
        resetInkState();
        m_timeLabel->setText(m_renderTexts[0]);
        m_classLabel->setText(m_renderTexts[1]);
        m_dateLabel->setText(m_renderTexts[2]);
        for (int i = 0; i < m_countdownLabels.size(); ++i)
            m_countdownLabels[i]->setText(m_countdownTexts[i]);
    }

    // 黑白主题的切换判定（90~170 为迟滞带，防止临界振荡）。
    // 启动后第一次判定处在迟滞带里时按 130 分界选一个，而不是沿用默认白字
    QColor newTarget = m_targetColor;
    if (avgLuma > 170)
        newTarget = Qt::black;
    else if (avgLuma < 90)
        newTarget = Qt::white;
    else if (m_firstAdapt)
        newTarget = avgLuma > 130 ? QColor(Qt::black) : QColor(Qt::white);

    // 复杂度 → 不透明度。m_lastComplexity 是迟滞基准：复杂度变化不足 2.5 不重算
    // （旧实现从不更新它，基准恒为 0，迟滞形同虚设，不透明度目标频繁抖动）
    double newAlpha = m_targetAlpha;
    if (m_firstAdapt || std::fabs(stddev - m_lastComplexity) > 2.5) {
        m_lastComplexity = stddev;
        newAlpha = stddev < 10 ? 0.96 : 0.95 - (qMin(stddev, 50.0) / 50.0) * 0.65;
    }

    if (m_firstAdapt) {
        // 启动首帧：直接到位，不从默认值渐变过去
        m_firstAdapt = false;
        m_targetColor = m_currentColor = newTarget;
        applyTextColor(newTarget);
        m_targetAlpha = m_currentAlpha = newAlpha;
        if (!m_clickFadeActive)
            m_textWindow->setWindowOpacity(newAlpha * m_userOpacity);
        return;
    }

    if (newTarget != m_targetColor) {
        m_targetColor = newTarget;
        startColorAnimation();
    }
    if (std::fabs(newAlpha - m_targetAlpha) > 0.02) {
        m_targetAlpha = newAlpha;
        startAlphaAnimation();
    }
}

// 颜色渐变：动画中途目标又变了，从“当前实际显示的颜色”重新起步——
// 旧实现起点固定、终点却实时读目标，中途改目标会让颜色瞬间跳一截
void SchoolClock::startColorAnimation()
{
    m_colorFrom = m_currentColor;
    m_colorStep = 0;
    if (m_colorAnimating)
        return; // 已有定时链在跑：它会从新起点继续，不另起第二条
    m_colorAnimating = true;
    colorAnimStep();
}

void SchoolClock::colorAnimStep()
{
    if (m_exiting) {
        m_colorAnimating = false;
        return;
    }
    const int total = 20;
    ++m_colorStep;
    const double t = qMin(1.0, m_colorStep / double(total));
    const QColor &from = m_colorFrom;
    const QColor &to = m_targetColor;
    const QColor c(qRound(from.red() + (to.red() - from.red()) * t),
                   qRound(from.green() + (to.green() - from.green()) * t),
                   qRound(from.blue() + (to.blue() - from.blue()) * t));
    m_currentColor = c; // 记录实际显示值，供中途改目标时接续
    applyTextColor(c);

    if (m_colorStep < total) {
        QTimer::singleShot(40, this, &SchoolClock::colorAnimStep);
    } else {
        m_currentColor = to; // 收尾帧精确落到目标色
        applyTextColor(to);
        m_colorAnimating = false;
    }
}

void SchoolClock::startAlphaAnimation()
{
    m_alphaFrom = m_currentAlpha;
    m_alphaStep = 0;
    if (m_alphaAnimating)
        return; // 已有定时链在跑：它会从新起点继续
    m_alphaAnimating = true;
    alphaAnimStep();
}

void SchoolClock::alphaAnimStep()
{
    // 点击变透明期间暂停动画链（恢复后由 releaseClickFade 续跑）。
    // 暂停时必须同时清掉“动画进行中”标记——旧实现直接 return，标记永远停在
    // true：之后每次 startAlphaAnimation 都以为动画还在跑而直接返回，
    // 时钟的不透明度自适应从第一次“动画途中点了一下时钟”起就永久冻结
    if (m_clickFadeActive || m_exiting) {
        m_alphaAnimating = false;
        return;
    }
    const int total = 10;
    ++m_alphaStep;
    const double a = m_alphaFrom + (m_targetAlpha - m_alphaFrom) * qMin(1.0, m_alphaStep / double(total));
    m_currentAlpha = a; // 记录实际显示值（点击变透明保存/恢复、中途改目标都以它为准）
    m_textWindow->setWindowOpacity(a * m_userOpacity);

    if (m_alphaStep < total) {
        QTimer::singleShot(30, this, &SchoolClock::alphaAnimStep);
    } else {
        m_textWindow->setWindowOpacity(m_targetAlpha * m_userOpacity);
        m_currentAlpha = m_targetAlpha;
        m_alphaAnimating = false;
    }
}
