#ifndef APPSETTINGS_H
#define APPSETTINGS_H

#include <QDate>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QVector>

// 程序自身的持久化设置（HKCU\Software\SchoolClock）
namespace AppSettings {

// 设置所在的注册表键（"HKEY_CURRENT_USER\\Software\\SchoolClock"）。自检工程可改到别的键，
// 测试时不碰真实的用户设置；调休（scheduleswap）与高优先级（highpriority）也读写这里
QString settingsKey();
void setSettingsKeyForTesting(const QString &key);

// 启动时调用一次：旧版设置迁移到新键（显示主题 → 时间 / 详细信息各自的显示方式、
// 数字磨砂开关 → 液态玻璃参数里的磨砂程度），并清掉已不再使用的键（实时玻璃开关）
void migrate();

// 倒计时项：事件名 + 目标日期
struct CountdownItem {
    QString name;
    QDate date;
};

// 倒计时列表（JSON 存 Countdowns 键，按日期升序返回）
QVector<CountdownItem> countdowns();
void setCountdowns(const QVector<CountdownItem> &items);

// 启动时钟时使用的九宫格对齐方式；未设置或值非法时返回“右上”。
// DefaultAlign 也可存“上次位置”模式——启动时经 lastPosition() 解析
QString defaultAlignment();
void setDefaultAlignment(const QString &posName);

// 上次会话结束时时钟所处的对齐方式（退出时由 SchoolClock 写入）
QString lastPosition();
void setLastPosition(const QString &posName);

// 上次会话的窗口几何（拖动窗/文字窗），“上次位置”模式启动时恢复；
// 无有效记录返回 false
bool lastGeometry(QRect &drag, QRect &text);
void setLastGeometry(const QRect &drag, const QRect &text);

// —— 显示方式（时间行与其余“详细信息”行各自选择）——
//   黑白：纯黑 / 纯白字（按身后明暗选）；高对比度：逐字按身后明暗选墨色 + 按需描边；
//   液态玻璃（只有时间行可选）：数字是一块块玻璃，折射身后桌面
enum DisplayMode { DisplayMono = 0, DisplayContrast = 1, DisplayGlass = 2 };
int timeDisplay();   // 缺省液态玻璃
void setTimeDisplay(int mode);
int detailDisplay(); // 缺省黑白（只有黑白 / 高对比度）
void setDetailDisplay(int mode);

// 高对比度模式的配色（每个字按身后明暗单独选墨色，见 contrast_ink.h）：
// “黑白”=纯白 / 纯黑字；“彩色”=身后颜色的补色（亮度拉到很亮 / 很暗）。两者都带
// 按需的反色细描边。缺省“彩色”
QString contrastMode();
void setContrastMode(const QString &mode);

// 高对比度模式的蒙版更新频率（Hz，合法区间 1~30，缺省 8）
int contrastRefreshRate();
void setContrastRefreshRate(int hz);

// 主窗口日期行的组成部分（各自可隐藏；全藏起来时整行不占位）。缺省都显示
bool showDate();    // 12月11日 星期五
bool showLunar();   // 农历 · 节气
bool showWeather(); // 天气
void setShowDate(bool on);
void setShowLunar(bool on);
void setShowWeather(bool on);

// 天气城市。provider 为空 = 自动定位（按网络位置）；"cma" = 中国气象局站点（id = 站号）；
// "om" = Open-Meteo（国外，按经纬度）
struct WeatherCity {
    QString provider;
    QString id;
    QString name;   // 显示名（简体）
    QString region; // 省份 / 国家（显示用）
    double lat = 0.0;
    double lon = 0.0;
    bool isAuto() const { return provider.isEmpty(); }
};
WeatherCity weatherCity();
void setWeatherCity(const WeatherCity &city); // provider 为空 = 改回自动定位

// 液态玻璃（时间数字）的参数，均为相对缺省观感的百分比（100 = 缺省）。
// 磨砂 0 = 清透玻璃（不磨砂）
struct GlassParams {
    int refraction = 100; // 折射 0~200
    int thickness = 100;  // 厚度（斜面宽度）30~200
    int frost = 100;      // 磨砂 0~200
    int dispersion = 100; // 色散 0~200
    int highlight = 100;  // 高光 0~200
    int shadow = 100;     // 投影 0~200
    bool operator==(const GlassParams &o) const;
    bool operator!=(const GlassParams &o) const { return !(*this == o); }
};
GlassParams glassParams();
void setGlassParams(const GlassParams &params);
GlassParams clampGlassParams(GlassParams params);

// 点击窗口时临时变透明（缺省开）
bool clickTransparencyEnabled();
void setClickTransparencyEnabled(bool enabled);

// 点击后透明的持续时间（秒，合法区间 1~60，缺省 5）
int clickTransparencyDuration();
void setClickTransparencyDuration(int seconds);

// 上下课时间补偿（秒，整数，合法区间 ±600，缺省 0）。
// 正数=提前（倒计时相应提前归零），负数=延后
double timeOffsetSeconds();
void setTimeOffsetSeconds(double seconds);

// 跟随系统时间（缺省开）。关=启用网络时间：从设置的时间服务器拉取并
// 按设置的时区显示
bool followSystemTime();
void setFollowSystemTime(bool follow);

// 时间服务器供应商（显示名，白名单，缺省“阿里云”）
QString timeServerVendor();
void setTimeServerVendor(const QString &vendor);

// 时区（存“时间”页下拉的显示名，缺省=系统时区对应的显示名）
QString clockTimeZone();
void setClockTimeZone(const QString &display);

// 全部可用时区：Windows 中文显示名 + 对应 IANA id（顺序=系统下拉顺序）
struct TimeZoneEntry {
    QString display;
    QString iana;
};
QVector<TimeZoneEntry> timeZoneTable();

// 显示名 → QTimeZone（表外 id 直接按 IANA 解析；无效回落系统时区）
QTimeZone timeZoneObjectForDisplay(const QString &display);

// 时间服务器供应商显示名列表
QStringList timeServerVendors();

// —— 主窗口文字 ——
// 各行的字体（字族 + 字号，单位 pt）。family 为空 / pointSize 为 0 表示“默认”：
// 时间行默认随显示方式（液态玻璃 Segoe UI Black 40，其余 微软雅黑 粗体 36），
// 课程状态 微软雅黑 14、日期 / 倒计时 微软雅黑 粗体 16
enum Line { LineTime = 0, LineStatus = 1, LineDate = 2, LineCountdown = 3, LineCount = 4 };
struct LineFont {
    QString family;
    int pointSize = 0;
};
LineFont lineFont(int line);
void setLineFont(int line, const LineFont &font);
int minFontSize(int line);
int maxFontSize(int line);

// 时间数字等距（每个数字占同样宽的格子：数字变化时整行宽度不变、不晃动；冒号只占
// 自己那一点宽度，两侧不留空）。缺省开
bool timeMonospace();
void setTimeMonospace(bool on);

// 时钟整体不透明度（百分比 20~100，缺省 100）：与按背景自适应的不透明度相乘
int clockOpacity();
void setClockOpacity(int percent);

// 界面语言："zh-Hans" / "zh-HK" / "zh-TW" / "en"。未设置时：繁体中文系统（港澳 / 台湾）用对应繁体，
// 其余一律简体中文（不因 Windows 是英文就把老用户的界面换成英文）。不受“重置”影响
QString language();
void setLanguage(const QString &code);

// —— 日志 ——
// 目录：0 = 系统（%LOCALAPPDATA%\SchoolClock\Logs）、1 = 程序文件夹（exe 旁的 Logs）、2 = 自定义文件夹
enum LogDirMode { LogDirSystem = 0, LogDirApp = 1, LogDirCustom = 2 };
int logDirMode();
void setLogDirMode(int mode);
QString logCustomDir();
void setLogCustomDir(const QString &dir);
// 级别：0 关闭 / 1 错误 / 2 警告 / 3 信息（缺省）/ 4 调试
int logLevel();
void setLogLevel(int level);

// —— 重置 ——
// 设置窗口的各页（重置页按页恢复默认值）
enum Section {
    SectionStartup = 0,  // 默认对齐方式（开机自启动 / 高优先级不动）
    SectionTime,         // 时间补偿、跟随系统、时间服务器、时区
    SectionAppearance,   // 显示方式、高对比度配色、刷新率、日期行内容（语言与天气城市保留）
    SectionGlass,        // 液态玻璃参数
    SectionText,         // 字体、字号、等距数字
    SectionTransparency, // 时钟不透明度、点击变透明及其时长
    SectionTimetable,    // 调休（课程表文件不动）
    SectionCountdowns,   // 清空倒计时
    SectionLogs,         // 日志目录与级别
    SectionCount
};
void resetSection(Section section);
// 全部设置恢复默认：除倒计时（用户数据）外的每一页；语言、天气城市、开机自启动、
// 上次会话位置不受影响
void resetAll();

} // namespace AppSettings

#endif // APPSETTINGS_H
