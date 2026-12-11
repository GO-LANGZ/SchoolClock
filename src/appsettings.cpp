#include "appsettings.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSettings>
#include <QStringList>
#include <QTimeZone>
#include <algorithm>

#include "logger.h"

namespace {
QString &keyRef()
{
    static QString key = QStringLiteral("HKEY_CURRENT_USER\\Software\\SchoolClock");
    return key;
}

// 写入一个值并记日志（设置变化一律经过这里，日志里能看到每一次改动）
void put(const QString &name, const QVariant &value, const QString &shown = QString())
{
    QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    settings.setValue(name, value);
    Log::info("settings", QStringLiteral("%1 = %2").arg(name, shown.isEmpty() ? value.toString() : shown));
}

void drop(const QStringList &names)
{
    QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    QStringList removed;
    for (const QString &n : names) {
        if (settings.contains(n)) {
            settings.remove(n);
            removed << n;
        }
    }
    if (!removed.isEmpty())
        Log::info("settings", QStringLiteral("reset: %1").arg(removed.join(QStringLiteral(", "))));
}

QVariant read(const QString &name, const QVariant &fallback = QVariant())
{
    const QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    return settings.value(name, fallback);
}

bool has(const QString &name)
{
    const QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    return settings.contains(name);
}

const QString kAlignValue = QStringLiteral("DefaultAlign");

const QStringList kValidAlignments = {
    QStringLiteral("左上"), QStringLiteral("左中"), QStringLiteral("左下"),
    QStringLiteral("中上"), QStringLiteral("中心"), QStringLiteral("中下"),
    QStringLiteral("右上"), QStringLiteral("右中"), QStringLiteral("右下"),
};

// DefaultAlign 的特殊模式值：启动时经 lastPosition() 解析为上次会话的位置
const QString kLastPositionMode = QStringLiteral("上次位置");

// 旧版命名（上居中/左居中/右居中/下居中）映射到新名，已存储的默认值不丢
const QHash<QString, QString> kLegacyAlignNames = {
    {QStringLiteral("上居中"), QStringLiteral("中上")},
    {QStringLiteral("左居中"), QStringLiteral("左中")},
    {QStringLiteral("右居中"), QStringLiteral("右中")},
    {QStringLiteral("下居中"), QStringLiteral("中下")},
};

const QString kLastPosValue = QStringLiteral("LastPosition");
const QString kLastGeomValue = QStringLiteral("LastGeometry");
const QString kCountdownsValue = QStringLiteral("Countdowns");
const QString kLegacyThemeValue = QStringLiteral("Theme");           // 旧：0 黑白+高对比度 1 黑白 2 高对比度 3 液态玻璃
const QString kLegacyLiveGlassValue = QStringLiteral("LiveGlass");   // 旧：设置窗口实时玻璃开关（现恒开）
const QString kLegacyGlassFrostValue = QStringLiteral("GlassFrost"); // 旧：数字磨砂开关（现为磨砂程度）
const QString kTimeDisplayValue = QStringLiteral("TimeDisplay");
const QString kDetailDisplayValue = QStringLiteral("DetailDisplay");
const QString kContrastModeValue = QStringLiteral("ContrastMode");
const QString kContrastRateValue = QStringLiteral("ContrastRefreshRate");
const QString kShowDateValue = QStringLiteral("ShowDate");
const QString kShowLunarValue = QStringLiteral("ShowLunar");
const QString kShowWeatherValue = QStringLiteral("ShowWeather");
const QString kWeatherCityValue = QStringLiteral("WeatherCity");
const QString kGlassParamsValue = QStringLiteral("GlassParams");
const QString kClickTransparencyValue = QStringLiteral("ClickTransparency");
const QString kClickTransparencyDurationValue = QStringLiteral("ClickTransparencyDuration");
const QString kTimeOffsetValue = QStringLiteral("TimeOffsetSeconds");
const QString kFollowSystemValue = QStringLiteral("FollowSystemTime");
const QString kTimeServerValue = QStringLiteral("TimeServerVendor");
const QString kClockTimeZoneValue = QStringLiteral("ClockTimeZone");
const QString kMonospaceValue = QStringLiteral("TimeMonospace");
const QString kClockOpacityValue = QStringLiteral("ClockOpacity");
const QString kLanguageValue = QStringLiteral("Language");
const QString kLogDirModeValue = QStringLiteral("LogDirMode");
const QString kLogCustomDirValue = QStringLiteral("LogCustomDir");
const QString kLogLevelValue = QStringLiteral("LogLevel");
const QString kSwapDateValue = QStringLiteral("ScheduleSwapDate"); // 调休（见 scheduleswap.cpp）
const QString kSwapDayValue = QStringLiteral("ScheduleSwapDay");

const char *const kLineKeys[AppSettings::LineCount] = {"TimeFont", "StatusFont", "DateFont", "CountdownFont"};

QString lineFamilyKey(int line)
{
    return QString::fromLatin1(kLineKeys[line]) + QStringLiteral("Family");
}

QString lineSizeKey(int line)
{
    return QString::fromLatin1(kLineKeys[line]) + QStringLiteral("Size");
}

QStringList sectionKeys(AppSettings::Section section)
{
    using namespace AppSettings;
    switch (section) {
    case SectionStartup:
        return {kAlignValue};
    case SectionTime:
        return {kTimeOffsetValue, kFollowSystemValue, kTimeServerValue, kClockTimeZoneValue};
    case SectionAppearance:
        return {kTimeDisplayValue, kDetailDisplayValue, kLegacyThemeValue, kContrastModeValue, kContrastRateValue,
                kShowDateValue,    kShowLunarValue,     kShowWeatherValue};
    case SectionGlass:
        return {kGlassParamsValue, kLegacyGlassFrostValue};
    case SectionText: {
        QStringList keys{kMonospaceValue};
        for (int line = 0; line < LineCount; ++line)
            keys << lineFamilyKey(line) << lineSizeKey(line);
        return keys;
    }
    case SectionTransparency:
        return {kClockOpacityValue, kClickTransparencyValue, kClickTransparencyDurationValue};
    case SectionTimetable:
        return {kSwapDateValue, kSwapDayValue};
    case SectionCountdowns:
        return {kCountdownsValue};
    case SectionLogs:
        return {kLogDirModeValue, kLogCustomDirValue, kLogLevelValue};
    default:
        return {};
    }
}
} // namespace

QString AppSettings::settingsKey()
{
    return keyRef();
}

void AppSettings::setSettingsKeyForTesting(const QString &key)
{
    if (!key.isEmpty())
        keyRef() = key;
}

void AppSettings::migrate()
{
    // 旧“显示主题”拆成时间 / 详细信息各自的显示方式：
    // 液态玻璃 → 玻璃时间 + 黑白详细信息（与旧观感一致）；黑白 → 两者黑白；高对比度 → 两者高对比度；
    // 旧的“黑白 + 高对比度”自动切换已取消，按更易读的高对比度迁移
    if (has(kLegacyThemeValue) && !has(kTimeDisplayValue) && !has(kDetailDisplayValue)) {
        const int theme = read(kLegacyThemeValue, 3).toInt();
        int t = DisplayGlass, d = DisplayMono;
        if (theme == 1) {
            t = DisplayMono;
            d = DisplayMono;
        } else if (theme == 0 || theme == 2) {
            t = DisplayContrast;
            d = DisplayContrast;
        }
        put(kTimeDisplayValue, t);
        put(kDetailDisplayValue, d);
        Log::info("settings", QStringLiteral("migrated Theme=%1 to TimeDisplay=%2, DetailDisplay=%3").arg(theme).arg(t).arg(d));
    }
    if (has(kLegacyThemeValue))
        drop({kLegacyThemeValue});
    // 旧“数字磨砂”关 → 磨砂程度 0
    if (has(kLegacyGlassFrostValue)) {
        if (!read(kLegacyGlassFrostValue, true).toBool() && !has(kGlassParamsValue)) {
            GlassParams p;
            p.frost = 0;
            setGlassParams(p);
        }
        drop({kLegacyGlassFrostValue});
    }
    // 实时玻璃不再可关（设置窗口恒为实时玻璃）
    if (has(kLegacyLiveGlassValue))
        drop({kLegacyLiveGlassValue});
}

QString AppSettings::defaultAlignment()
{
    QString value = read(kAlignValue).toString();
    value = kLegacyAlignNames.value(value, value);
    if (value == kLastPositionMode)
        return value; // “上次位置”模式原样返回，由调用方解析
    return kValidAlignments.contains(value) ? value : QStringLiteral("右上");
}

void AppSettings::setDefaultAlignment(const QString &posName)
{
    if (posName != kLastPositionMode && !kValidAlignments.contains(posName))
        return;
    put(kAlignValue, posName);
}

// —— 上次位置（上次会话结束时的对齐方式）——
QString AppSettings::lastPosition()
{
    const QString value = read(kLastPosValue).toString();
    return kValidAlignments.contains(value) ? value : QStringLiteral("右上");
}

void AppSettings::setLastPosition(const QString &posName)
{
    if (!kValidAlignments.contains(posName))
        return;
    QSettings settings(settingsKey(), QSettings::NativeFormat); // 会话状态：不记日志
    settings.setValue(kLastPosValue, posName);
}

// 上次会话窗口几何（JSON：拖动窗 dx/dy/dw/dh + 文字窗 tx/ty/tw/th）
bool AppSettings::lastGeometry(QRect &drag, QRect &text)
{
    const QJsonObject o = QJsonDocument::fromJson(read(kLastGeomValue).toString().toUtf8()).object();
    if (o.isEmpty())
        return false;
    drag = QRect(o.value(QStringLiteral("dx")).toInt(), o.value(QStringLiteral("dy")).toInt(),
                 o.value(QStringLiteral("dw")).toInt(), o.value(QStringLiteral("dh")).toInt());
    text = QRect(o.value(QStringLiteral("tx")).toInt(), o.value(QStringLiteral("ty")).toInt(),
                 o.value(QStringLiteral("tw")).toInt(), o.value(QStringLiteral("th")).toInt());
    return drag.width() > 0 && drag.height() > 0
        && text.width() > 0 && text.height() > 0;
}

void AppSettings::setLastGeometry(const QRect &drag, const QRect &text)
{
    QJsonObject o;
    o.insert(QStringLiteral("dx"), drag.x());
    o.insert(QStringLiteral("dy"), drag.y());
    o.insert(QStringLiteral("dw"), drag.width());
    o.insert(QStringLiteral("dh"), drag.height());
    o.insert(QStringLiteral("tx"), text.x());
    o.insert(QStringLiteral("ty"), text.y());
    o.insert(QStringLiteral("tw"), text.width());
    o.insert(QStringLiteral("th"), text.height());
    QSettings settings(settingsKey(), QSettings::NativeFormat); // 会话状态：不记日志
    settings.setValue(kLastGeomValue, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

// —— 倒计时列表 ——
QVector<AppSettings::CountdownItem> AppSettings::countdowns()
{
    const QJsonDocument doc = QJsonDocument::fromJson(read(kCountdownsValue).toString().toUtf8());
    QVector<CountdownItem> items;
    const auto arr = doc.array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        CountdownItem item;
        item.name = o.value(QStringLiteral("name")).toString().trimmed();
        item.date = QDate::fromString(o.value(QStringLiteral("date")).toString(),
                                      QStringLiteral("yyyy-MM-dd"));
        if (!item.name.isEmpty() && item.date.isValid())
            items.append(item);
    }
    std::sort(items.begin(), items.end(),
              [](const CountdownItem &a, const CountdownItem &b) { return a.date < b.date; });
    return items;
}

void AppSettings::setCountdowns(const QVector<CountdownItem> &items)
{
    QJsonArray arr;
    for (const CountdownItem &item : items) {
        QJsonObject o;
        o.insert(QStringLiteral("name"), item.name);
        o.insert(QStringLiteral("date"), item.date.toString(QStringLiteral("yyyy-MM-dd")));
        arr.append(o);
    }
    put(kCountdownsValue, QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)),
        QStringLiteral("%1 item(s)").arg(items.size()));
}

// —— 显示方式 ——
int AppSettings::timeDisplay()
{
    const int value = read(kTimeDisplayValue, int(DisplayGlass)).toInt();
    return (value >= DisplayMono && value <= DisplayGlass) ? value : int(DisplayGlass);
}

void AppSettings::setTimeDisplay(int mode)
{
    if (mode < DisplayMono || mode > DisplayGlass)
        return;
    put(kTimeDisplayValue, mode);
}

int AppSettings::detailDisplay()
{
    const int value = read(kDetailDisplayValue, int(DisplayMono)).toInt();
    return (value == DisplayMono || value == DisplayContrast) ? value : int(DisplayMono);
}

void AppSettings::setDetailDisplay(int mode)
{
    if (mode != DisplayMono && mode != DisplayContrast)
        return;
    put(kDetailDisplayValue, mode);
}

QString AppSettings::contrastMode()
{
    const QString value = read(kContrastModeValue, QStringLiteral("彩色")).toString();
    return (value == QStringLiteral("黑白")) ? value : QStringLiteral("彩色");
}

void AppSettings::setContrastMode(const QString &mode)
{
    if (mode != QStringLiteral("彩色") && mode != QStringLiteral("黑白"))
        return;
    put(kContrastModeValue, mode);
}

int AppSettings::contrastRefreshRate()
{
    const int value = read(kContrastRateValue, 8).toInt();
    return (value >= 1 && value <= 30) ? value : 8;
}

void AppSettings::setContrastRefreshRate(int hz)
{
    if (hz < 1 || hz > 30)
        return;
    put(kContrastRateValue, hz);
}

// —— 日期行内容 ——
bool AppSettings::showDate()
{
    return read(kShowDateValue, true).toBool();
}

bool AppSettings::showLunar()
{
    return read(kShowLunarValue, true).toBool();
}

bool AppSettings::showWeather()
{
    return read(kShowWeatherValue, true).toBool();
}

void AppSettings::setShowDate(bool on)
{
    put(kShowDateValue, on);
}

void AppSettings::setShowLunar(bool on)
{
    put(kShowLunarValue, on);
}

void AppSettings::setShowWeather(bool on)
{
    put(kShowWeatherValue, on);
}

// —— 天气城市（JSON）——
AppSettings::WeatherCity AppSettings::weatherCity()
{
    WeatherCity c;
    const QJsonObject o = QJsonDocument::fromJson(read(kWeatherCityValue).toString().toUtf8()).object();
    const QString provider = o.value(QStringLiteral("provider")).toString();
    if (provider != QLatin1String("cma") && provider != QLatin1String("om"))
        return c; // 自动定位
    c.provider = provider;
    c.id = o.value(QStringLiteral("id")).toString();
    c.name = o.value(QStringLiteral("name")).toString();
    c.region = o.value(QStringLiteral("region")).toString();
    c.lat = o.value(QStringLiteral("lat")).toDouble();
    c.lon = o.value(QStringLiteral("lon")).toDouble();
    if ((provider == QLatin1String("cma") && c.id.isEmpty()) || c.name.isEmpty())
        return WeatherCity();
    return c;
}

void AppSettings::setWeatherCity(const WeatherCity &city)
{
    if (city.isAuto()) {
        QSettings settings(settingsKey(), QSettings::NativeFormat);
        settings.remove(kWeatherCityValue);
        Log::info("settings", QStringLiteral("%1 = auto").arg(kWeatherCityValue));
        return;
    }
    QJsonObject o;
    o.insert(QStringLiteral("provider"), city.provider);
    o.insert(QStringLiteral("id"), city.id);
    o.insert(QStringLiteral("name"), city.name);
    o.insert(QStringLiteral("region"), city.region);
    o.insert(QStringLiteral("lat"), city.lat);
    o.insert(QStringLiteral("lon"), city.lon);
    put(kWeatherCityValue, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)),
        QStringLiteral("%1 (%2 %3)").arg(city.name, city.provider, city.id));
}

// —— 液态玻璃参数（JSON）——
bool AppSettings::GlassParams::operator==(const GlassParams &o) const
{
    return refraction == o.refraction && thickness == o.thickness && frost == o.frost && dispersion == o.dispersion
        && highlight == o.highlight && shadow == o.shadow;
}

AppSettings::GlassParams AppSettings::clampGlassParams(GlassParams p)
{
    p.refraction = std::clamp(p.refraction, 0, 200);
    p.thickness = std::clamp(p.thickness, 30, 200);
    p.frost = std::clamp(p.frost, 0, 200);
    p.dispersion = std::clamp(p.dispersion, 0, 200);
    p.highlight = std::clamp(p.highlight, 0, 200);
    p.shadow = std::clamp(p.shadow, 0, 200);
    return p;
}

AppSettings::GlassParams AppSettings::glassParams()
{
    GlassParams p;
    const QJsonObject o = QJsonDocument::fromJson(read(kGlassParamsValue).toString().toUtf8()).object();
    if (o.isEmpty())
        return p;
    p.refraction = o.value(QStringLiteral("refraction")).toInt(p.refraction);
    p.thickness = o.value(QStringLiteral("thickness")).toInt(p.thickness);
    p.frost = o.value(QStringLiteral("frost")).toInt(p.frost);
    p.dispersion = o.value(QStringLiteral("dispersion")).toInt(p.dispersion);
    p.highlight = o.value(QStringLiteral("highlight")).toInt(p.highlight);
    p.shadow = o.value(QStringLiteral("shadow")).toInt(p.shadow);
    return clampGlassParams(p);
}

void AppSettings::setGlassParams(const GlassParams &params)
{
    const GlassParams p = clampGlassParams(params);
    QJsonObject o;
    o.insert(QStringLiteral("refraction"), p.refraction);
    o.insert(QStringLiteral("thickness"), p.thickness);
    o.insert(QStringLiteral("frost"), p.frost);
    o.insert(QStringLiteral("dispersion"), p.dispersion);
    o.insert(QStringLiteral("highlight"), p.highlight);
    o.insert(QStringLiteral("shadow"), p.shadow);
    put(kGlassParamsValue, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

bool AppSettings::clickTransparencyEnabled()
{
    // 历史上未写入过该键时视为开启（功能默认可用）
    return read(kClickTransparencyValue, true).toBool();
}

void AppSettings::setClickTransparencyEnabled(bool enabled)
{
    put(kClickTransparencyValue, enabled);
}

int AppSettings::clickTransparencyDuration()
{
    const int value = read(kClickTransparencyDurationValue, 5).toInt();
    return (value >= 1 && value <= 60) ? value : 5;
}

void AppSettings::setClickTransparencyDuration(int seconds)
{
    if (seconds < 1 || seconds > 60)
        return;
    put(kClickTransparencyDurationValue, seconds);
}

double AppSettings::timeOffsetSeconds()
{
    const double value = read(kTimeOffsetValue, 0.0).toDouble();
    return (value >= -600.0 && value <= 600.0) ? value : 0.0;
}

void AppSettings::setTimeOffsetSeconds(double seconds)
{
    if (seconds < -600.0 || seconds > 600.0)
        return;
    put(kTimeOffsetValue, seconds);
}

bool AppSettings::followSystemTime()
{
    // 未写入过该键时视为开启（默认跟随系统）
    return read(kFollowSystemValue, true).toBool();
}

void AppSettings::setFollowSystemTime(bool follow)
{
    put(kFollowSystemValue, follow);
}

QStringList AppSettings::timeServerVendors()
{
    return {QStringLiteral("阿里云"), QStringLiteral("腾讯云"),
            QStringLiteral("百度"),   QStringLiteral("微软"),
            QStringLiteral("苹果"),   QStringLiteral("国家授时中心")};
}

QString AppSettings::timeServerVendor()
{
    const QString value = read(kTimeServerValue, QStringLiteral("阿里云")).toString();
    return timeServerVendors().contains(value) ? value : QStringLiteral("阿里云");
}

void AppSettings::setTimeServerVendor(const QString &vendor)
{
    if (!timeServerVendors().contains(vendor))
        return;
    put(kTimeServerValue, vendor);
}

QVector<AppSettings::TimeZoneEntry> AppSettings::timeZoneTable()
{
    // Windows 系统时区下拉的完整清单（显示名与系统逐字一致，顺序一致）；
    // 潜台词 id 用于取得带夏令时的正确时间
    return {
        {QStringLiteral("(UTC-12:00) 国际日期变更线西"), QStringLiteral("Etc/GMT+12")},
        {QStringLiteral("(UTC-11:00) 协调世界时-11"), QStringLiteral("Etc/GMT+11")},
        {QStringLiteral("(UTC-10:00) 阿留申群岛"), QStringLiteral("America/Adak")},
        {QStringLiteral("(UTC-10:00) 夏威夷"), QStringLiteral("Pacific/Honolulu")},
        {QStringLiteral("(UTC-09:30) 马克萨群岛"), QStringLiteral("Pacific/Marquesas")},
        {QStringLiteral("(UTC-09:00) 阿拉斯加"), QStringLiteral("America/Anchorage")},
        {QStringLiteral("(UTC-09:00) 协调世界时-09"), QStringLiteral("Etc/GMT+9")},
        {QStringLiteral("(UTC-07:00) 太平洋时间(不列颠哥伦比亚省)"), QStringLiteral("America/Vancouver")},
        {QStringLiteral("(UTC-08:00) 太平洋时间(美国和加拿大)"), QStringLiteral("America/Los_Angeles")},
        {QStringLiteral("(UTC-08:00) 下加利福尼亚州"), QStringLiteral("America/Tijuana")},
        {QStringLiteral("(UTC-08:00) 协调世界时-08"), QStringLiteral("Etc/GMT+8")},
        {QStringLiteral("(UTC-06:00) 山地时间(艾伯塔省)"), QStringLiteral("America/Edmonton")},
        {QStringLiteral("(UTC-07:00) 拉巴斯、马扎特兰"), QStringLiteral("America/Mazatlan")},
        {QStringLiteral("(UTC-07:00) 山地时间(美国和加拿大)"), QStringLiteral("America/Denver")},
        {QStringLiteral("(UTC-07:00) 亚利桑那"), QStringLiteral("America/Phoenix")},
        {QStringLiteral("(UTC-07:00) 育空"), QStringLiteral("America/Whitehorse")},
        {QStringLiteral("(UTC-05:00) 马尼托巴"), QStringLiteral("America/Winnipeg")},
        {QStringLiteral("(UTC-06:00) 复活节岛"), QStringLiteral("Pacific/Easter")},
        {QStringLiteral("(UTC-06:00) 瓜达拉哈拉，墨西哥城，蒙特雷"), QStringLiteral("America/Mexico_City")},
        {QStringLiteral("(UTC-06:00) 萨斯喀彻温"), QStringLiteral("America/Regina")},
        {QStringLiteral("(UTC-06:00) 中部时间(美国和加拿大)"), QStringLiteral("America/Chicago")},
        {QStringLiteral("(UTC-06:00) 中美洲"), QStringLiteral("America/Guatemala")},
        {QStringLiteral("(UTC-05:00) 波哥大，利马，基多，里奥布朗库"), QStringLiteral("America/Bogota")},
        {QStringLiteral("(UTC-05:00) 东部时间(美国和加拿大)"), QStringLiteral("America/New_York")},
        {QStringLiteral("(UTC-05:00) 哈瓦那"), QStringLiteral("America/Havana")},
        {QStringLiteral("(UTC-05:00) 海地"), QStringLiteral("America/Port-au-Prince")},
        {QStringLiteral("(UTC-05:00) 切图马尔"), QStringLiteral("America/Cancun")},
        {QStringLiteral("(UTC-05:00) 特克斯和凯科斯群岛"), QStringLiteral("America/Grand_Turk")},
        {QStringLiteral("(UTC-05:00) 印地安那州(东部)"), QStringLiteral("America/Indiana/Indianapolis")},
        {QStringLiteral("(UTC-04:00) 大西洋时间(加拿大)"), QStringLiteral("America/Halifax")},
        {QStringLiteral("(UTC-04:00) 加拉加斯"), QStringLiteral("America/Caracas")},
        {QStringLiteral("(UTC-04:00) 库亚巴"), QStringLiteral("America/Cuiaba")},
        {QStringLiteral("(UTC-04:00) 乔治敦，拉巴斯，马瑙斯，圣胡安"), QStringLiteral("America/La_Paz")},
        {QStringLiteral("(UTC-04:00) 圣地亚哥"), QStringLiteral("America/Santiago")},
        {QStringLiteral("(UTC-03:30) 纽芬兰"), QStringLiteral("America/St_Johns")},
        {QStringLiteral("(UTC-03:00) 阿拉瓜伊纳"), QStringLiteral("America/Araguaina")},
        {QStringLiteral("(UTC-03:00) 巴西利亚"), QStringLiteral("America/Sao_Paulo")},
        {QStringLiteral("(UTC-03:00) 布宜诺斯艾利斯"), QStringLiteral("America/Argentina/Buenos_Aires")},
        {QStringLiteral("(UTC-03:00) 卡宴，福塔雷萨"), QStringLiteral("America/Cayenne")},
        {QStringLiteral("(UTC-03:00) 蒙得维的亚"), QStringLiteral("America/Montevideo")},
        {QStringLiteral("(UTC-03:00) 蓬塔阿雷纳斯"), QStringLiteral("America/Punta_Arenas")},
        {QStringLiteral("(UTC-03:00) 萨尔瓦多"), QStringLiteral("America/El_Salvador")},
        {QStringLiteral("(UTC-03:00) 圣皮埃尔和密克隆群岛"), QStringLiteral("America/Miquelon")},
        {QStringLiteral("(UTC-03:00) 亚松森"), QStringLiteral("America/Asuncion")},
        {QStringLiteral("(UTC-02:00) 格陵兰"), QStringLiteral("America/Godthab")},
        {QStringLiteral("(UTC-02:00) 协调世界时-02"), QStringLiteral("Etc/GMT+2")},
        {QStringLiteral("(UTC-01:00) 佛得角群岛"), QStringLiteral("Atlantic/Cape_Verde")},
        {QStringLiteral("(UTC-01:00) 亚速尔群岛"), QStringLiteral("Atlantic/Azores")},
        {QStringLiteral("(UTC) 协调世界时"), QStringLiteral("Etc/UTC")},
        {QStringLiteral("(UTC+00:00) 都柏林，爱丁堡，里斯本，伦敦"), QStringLiteral("Europe/London")},
        {QStringLiteral("(UTC+00:00) 卡萨布兰卡"), QStringLiteral("Africa/Casablanca")},
        {QStringLiteral("(UTC+00:00) 蒙罗维亚，雷克雅未克"), QStringLiteral("Atlantic/Reykjavik")},
        {QStringLiteral("(UTC+00:00) 圣多美"), QStringLiteral("Africa/Sao_Tome")},
        {QStringLiteral("(UTC+01:00) 阿姆斯特丹，柏林，伯尔尼，罗马，斯德哥尔摩，维也纳"), QStringLiteral("Europe/Berlin")},
        {QStringLiteral("(UTC+01:00) 贝尔格莱德，布拉迪斯拉发，布达佩斯，卢布尔雅那，布拉格"), QStringLiteral("Europe/Prague")},
        {QStringLiteral("(UTC+01:00) 布鲁塞尔，哥本哈根，马德里，巴黎"), QStringLiteral("Europe/Paris")},
        {QStringLiteral("(UTC+01:00) 萨拉热窝，斯科普里，华沙，萨格勒布"), QStringLiteral("Europe/Warsaw")},
        {QStringLiteral("(UTC+01:00) 中非西部"), QStringLiteral("Africa/Lagos")},
        {QStringLiteral("(UTC+02:00) 贝鲁特"), QStringLiteral("Asia/Beirut")},
        {QStringLiteral("(UTC+02:00) 的黎波里"), QStringLiteral("Africa/Tripoli")},
        {QStringLiteral("(UTC+02:00) 哈拉雷，比勒陀利亚"), QStringLiteral("Africa/Johannesburg")},
        {QStringLiteral("(UTC+02:00) 赫尔辛基，基辅，里加，索非亚，塔林，维尔纽斯"), QStringLiteral("Europe/Kiev")},
        {QStringLiteral("(UTC+02:00) 基希讷乌"), QStringLiteral("Europe/Chisinau")},
        {QStringLiteral("(UTC+02:00) 加里宁格勒"), QStringLiteral("Europe/Kaliningrad")},
        {QStringLiteral("(UTC+02:00) 加沙，希伯伦"), QStringLiteral("Asia/Hebron")},
        {QStringLiteral("(UTC+02:00) 喀土穆"), QStringLiteral("Africa/Khartoum")},
        {QStringLiteral("(UTC+02:00) 开罗"), QStringLiteral("Africa/Cairo")},
        {QStringLiteral("(UTC+02:00) 温得和克"), QStringLiteral("Africa/Windhoek")},
        {QStringLiteral("(UTC+02:00) 雅典，布加勒斯特"), QStringLiteral("Europe/Athens")},
        {QStringLiteral("(UTC+02:00) 耶路撒冷"), QStringLiteral("Asia/Jerusalem")},
        {QStringLiteral("(UTC+02:00) 朱巴"), QStringLiteral("Africa/Juba")},
        {QStringLiteral("(UTC+03:00) 安曼"), QStringLiteral("Asia/Amman")},
        {QStringLiteral("(UTC+03:00) 巴格达"), QStringLiteral("Asia/Baghdad")},
        {QStringLiteral("(UTC+03:00) 大马士革"), QStringLiteral("Asia/Damascus")},
        {QStringLiteral("(UTC+03:00) 伏尔加格勒"), QStringLiteral("Europe/Volgograd")},
        {QStringLiteral("(UTC+03:00) 科威特，利雅得"), QStringLiteral("Asia/Riyadh")},
        {QStringLiteral("(UTC+03:00) 明斯克"), QStringLiteral("Europe/Minsk")},
        {QStringLiteral("(UTC+03:00) 莫斯科，圣彼得堡"), QStringLiteral("Europe/Moscow")},
        {QStringLiteral("(UTC+03:00) 内罗毕"), QStringLiteral("Africa/Nairobi")},
        {QStringLiteral("(UTC+03:00) 伊斯坦布尔"), QStringLiteral("Europe/Istanbul")},
        {QStringLiteral("(UTC+03:30) 德黑兰"), QStringLiteral("Asia/Tehran")},
        {QStringLiteral("(UTC+04:00) 阿布扎比，马斯喀特"), QStringLiteral("Asia/Dubai")},
        {QStringLiteral("(UTC+04:00) 阿斯特拉罕，乌里扬诺夫斯克"), QStringLiteral("Europe/Astrakhan")},
        {QStringLiteral("(UTC+04:00) 埃里温"), QStringLiteral("Asia/Yerevan")},
        {QStringLiteral("(UTC+04:00) 巴库"), QStringLiteral("Asia/Baku")},
        {QStringLiteral("(UTC+04:00) 第比利斯"), QStringLiteral("Asia/Tbilisi")},
        {QStringLiteral("(UTC+04:00) 路易港"), QStringLiteral("Indian/Mauritius")},
        {QStringLiteral("(UTC+04:00) 萨拉托夫"), QStringLiteral("Europe/Saratov")},
        {QStringLiteral("(UTC+04:00) 伊热夫斯克，萨马拉"), QStringLiteral("Europe/Samara")},
        {QStringLiteral("(UTC+04:30) 喀布尔"), QStringLiteral("Asia/Kabul")},
        {QStringLiteral("(UTC+05:00) 阿什哈巴德，塔什干"), QStringLiteral("Asia/Tashkent")},
        {QStringLiteral("(UTC+05:00) 阿斯塔纳"), QStringLiteral("Asia/Almaty")},
        {QStringLiteral("(UTC+05:00) 叶卡捷琳堡"), QStringLiteral("Asia/Yekaterinburg")},
        {QStringLiteral("(UTC+05:00) 伊斯兰堡，卡拉奇"), QStringLiteral("Asia/Karachi")},
        {QStringLiteral("(UTC+05:30) 钦奈，加尔各答，孟买，新德里"), QStringLiteral("Asia/Kolkata")},
        {QStringLiteral("(UTC+05:30) 斯里加亚渥登普拉"), QStringLiteral("Asia/Colombo")},
        {QStringLiteral("(UTC+05:45) 加德满都"), QStringLiteral("Asia/Kathmandu")},
        {QStringLiteral("(UTC+06:00) 比什凯克"), QStringLiteral("Asia/Bishkek")},
        {QStringLiteral("(UTC+06:00) 达卡"), QStringLiteral("Asia/Dhaka")},
        {QStringLiteral("(UTC+06:00) 鄂木斯克"), QStringLiteral("Asia/Omsk")},
        {QStringLiteral("(UTC+06:30) 仰光"), QStringLiteral("Asia/Yangon")},
        {QStringLiteral("(UTC+07:00) 巴尔瑙尔，戈尔诺-阿尔泰斯克"), QStringLiteral("Asia/Barnaul")},
        {QStringLiteral("(UTC+07:00) 科布多"), QStringLiteral("Asia/Hovd")},
        {QStringLiteral("(UTC+07:00) 克拉斯诺亚尔斯克"), QStringLiteral("Asia/Krasnoyarsk")},
        {QStringLiteral("(UTC+07:00) 曼谷，河内，雅加达"), QStringLiteral("Asia/Bangkok")},
        {QStringLiteral("(UTC+07:00) 托木斯克"), QStringLiteral("Asia/Tomsk")},
        {QStringLiteral("(UTC+07:00) 新西伯利亚"), QStringLiteral("Asia/Novosibirsk")},
        {QStringLiteral("(UTC+08:00) 北京，重庆，香港特别行政区，乌鲁木齐"), QStringLiteral("Asia/Shanghai")},
        {QStringLiteral("(UTC+08:00) 吉隆坡，新加坡"), QStringLiteral("Asia/Singapore")},
        {QStringLiteral("(UTC+08:00) 珀斯"), QStringLiteral("Australia/Perth")},
        {QStringLiteral("(UTC+08:00) 台北"), QStringLiteral("Asia/Taipei")},
        {QStringLiteral("(UTC+08:00) 乌兰巴托"), QStringLiteral("Asia/Ulaanbaatar")},
        {QStringLiteral("(UTC+08:00) 伊尔库茨克"), QStringLiteral("Asia/Irkutsk")},
        {QStringLiteral("(UTC+08:45) 尤克拉"), QStringLiteral("Australia/Eucla")},
        {QStringLiteral("(UTC+09:00) 赤塔市"), QStringLiteral("Asia/Chita")},
        {QStringLiteral("(UTC+09:00) 大阪，札幌，东京"), QStringLiteral("Asia/Tokyo")},
        {QStringLiteral("(UTC+09:00) 平壤"), QStringLiteral("Asia/Pyongyang")},
        {QStringLiteral("(UTC+09:00) 首尔"), QStringLiteral("Asia/Seoul")},
        {QStringLiteral("(UTC+09:00) 雅库茨克"), QStringLiteral("Asia/Yakutsk")},
        {QStringLiteral("(UTC+09:30) 阿德莱德"), QStringLiteral("Australia/Adelaide")},
        {QStringLiteral("(UTC+09:30) 达尔文"), QStringLiteral("Australia/Darwin")},
        {QStringLiteral("(UTC+10:00) 布里斯班"), QStringLiteral("Australia/Brisbane")},
        {QStringLiteral("(UTC+10:00) 符拉迪沃斯托克"), QStringLiteral("Asia/Vladivostok")},
        {QStringLiteral("(UTC+10:00) 关岛，莫尔兹比港"), QStringLiteral("Pacific/Port_Moresby")},
        {QStringLiteral("(UTC+10:00) 霍巴特"), QStringLiteral("Australia/Hobart")},
        {QStringLiteral("(UTC+10:00) 堪培拉，墨尔本，悉尼"), QStringLiteral("Australia/Sydney")},
        {QStringLiteral("(UTC+10:30) 豪勋爵岛"), QStringLiteral("Australia/Lord_Howe")},
        {QStringLiteral("(UTC+11:00) 布干维尔岛"), QStringLiteral("Pacific/Bougainville")},
        {QStringLiteral("(UTC+11:00) 马加丹"), QStringLiteral("Asia/Magadan")},
        {QStringLiteral("(UTC+11:00) 诺福克岛"), QStringLiteral("Pacific/Norfolk")},
        {QStringLiteral("(UTC+11:00) 乔库尔达赫"), QStringLiteral("Asia/Srednekolymsk")},
        {QStringLiteral("(UTC+11:00) 萨哈林"), QStringLiteral("Asia/Sakhalin")},
        {QStringLiteral("(UTC+11:00) 所罗门群岛，新喀里多尼亚"), QStringLiteral("Pacific/Guadalcanal")},
        {QStringLiteral("(UTC+12:00) 阿纳德尔，堪察加彼得罗巴甫洛夫斯克"), QStringLiteral("Asia/Kamchatka")},
        {QStringLiteral("(UTC+12:00) 奥克兰，惠灵顿"), QStringLiteral("Pacific/Auckland")},
        {QStringLiteral("(UTC+12:00) 斐济"), QStringLiteral("Pacific/Fiji")},
        {QStringLiteral("(UTC+12:00) 协调世界时+12"), QStringLiteral("Etc/GMT-12")},
        {QStringLiteral("(UTC+12:45) 查塔姆群岛"), QStringLiteral("Pacific/Chatham")},
        {QStringLiteral("(UTC+13:00) 努库阿洛法"), QStringLiteral("Pacific/Tongatapu")},
        {QStringLiteral("(UTC+13:00) 萨摩亚群岛"), QStringLiteral("Pacific/Apia")},
        {QStringLiteral("(UTC+13:00) 协调世界时+13"), QStringLiteral("Etc/GMT-13")},
        {QStringLiteral("(UTC+14:00) 圣诞岛"), QStringLiteral("Pacific/Kiritimati")},
    };
}

QTimeZone AppSettings::timeZoneObjectForDisplay(const QString &display)
{
    for (const TimeZoneEntry &entry : timeZoneTable()) {
        if (entry.display == display) {
            const QTimeZone tz(entry.iana.toUtf8());
            if (tz.isValid())
                return tz;
        }
    }
    // 表外：按 IANA id 直接解析（兼容旧存储的 "America/New_York" 等）
    const QTimeZone direct(display.toUtf8());
    return direct.isValid() ? direct : QTimeZone::systemTimeZone();
}

QString AppSettings::clockTimeZone()
{
    const QString value = read(kClockTimeZoneValue, QString()).toString();
    if (value.isEmpty())
        return QStringLiteral("(UTC+08:00) 北京，重庆，香港特别行政区，乌鲁木齐");
    return value;
}

void AppSettings::setClockTimeZone(const QString &display)
{
    // 显示名须在表内，或按 IANA id 可解析（兼容旧值）
    if (!timeZoneObjectForDisplay(display).isValid() || display.isEmpty())
        return;
    put(kClockTimeZoneValue, display);
}

// —— 主窗口文字 ——
int AppSettings::minFontSize(int line)
{
    return line == LineTime ? 12 : 8;
}

int AppSettings::maxFontSize(int line)
{
    return line == LineTime ? 120 : 72;
}

AppSettings::LineFont AppSettings::lineFont(int line)
{
    LineFont f;
    if (line < 0 || line >= LineCount)
        return f;
    f.family = read(lineFamilyKey(line)).toString().trimmed();
    const int size = read(lineSizeKey(line), 0).toInt();
    f.pointSize = (size >= minFontSize(line) && size <= maxFontSize(line)) ? size : 0;
    return f;
}

void AppSettings::setLineFont(int line, const LineFont &font)
{
    if (line < 0 || line >= LineCount)
        return;
    const QString family = font.family.trimmed();
    if (family.isEmpty())
        drop({lineFamilyKey(line)});
    else
        put(lineFamilyKey(line), family);
    if (font.pointSize >= minFontSize(line) && font.pointSize <= maxFontSize(line))
        put(lineSizeKey(line), font.pointSize);
    else
        drop({lineSizeKey(line)});
}

bool AppSettings::timeMonospace()
{
    return read(kMonospaceValue, true).toBool();
}

void AppSettings::setTimeMonospace(bool on)
{
    put(kMonospaceValue, on);
}

int AppSettings::clockOpacity()
{
    const int value = read(kClockOpacityValue, 100).toInt();
    return (value >= 20 && value <= 100) ? value : 100;
}

void AppSettings::setClockOpacity(int percent)
{
    put(kClockOpacityValue, std::clamp(percent, 20, 100));
}

QString AppSettings::language()
{
    const QString value = read(kLanguageValue).toString();
    if (value == QLatin1String("zh-Hans") || value == QLatin1String("zh-HK") || value == QLatin1String("zh-TW")
        || value == QLatin1String("en"))
        return value;
    const QStringList ui = QLocale::system().uiLanguages();
    const QString first = ui.isEmpty() ? QString() : ui.first().toLower();
    if (first.startsWith(QLatin1String("zh-hant-hk")) || first.startsWith(QLatin1String("zh-hk"))
        || first.startsWith(QLatin1String("zh-hant-mo")) || first.startsWith(QLatin1String("zh-mo")))
        return QStringLiteral("zh-HK");
    if (first.startsWith(QLatin1String("zh-hant")) || first.startsWith(QLatin1String("zh-tw")))
        return QStringLiteral("zh-TW");
    return QStringLiteral("zh-Hans");
}

void AppSettings::setLanguage(const QString &code)
{
    if (code != QLatin1String("zh-Hans") && code != QLatin1String("zh-HK") && code != QLatin1String("zh-TW")
        && code != QLatin1String("en"))
        return;
    put(kLanguageValue, code);
}

// —— 日志 ——
int AppSettings::logDirMode()
{
    const int value = read(kLogDirModeValue, int(LogDirSystem)).toInt();
    return (value >= LogDirSystem && value <= LogDirCustom) ? value : int(LogDirSystem);
}

void AppSettings::setLogDirMode(int mode)
{
    if (mode < LogDirSystem || mode > LogDirCustom)
        return;
    put(kLogDirModeValue, mode);
}

QString AppSettings::logCustomDir()
{
    return read(kLogCustomDirValue).toString();
}

void AppSettings::setLogCustomDir(const QString &dir)
{
    put(kLogCustomDirValue, dir);
}

int AppSettings::logLevel()
{
    const int value = read(kLogLevelValue, 3).toInt();
    return (value >= 0 && value <= 4) ? value : 3;
}

void AppSettings::setLogLevel(int level)
{
    if (level < 0 || level > 4)
        return;
    put(kLogLevelValue, level);
}

// —— 重置 ——
void AppSettings::resetSection(Section section)
{
    drop(sectionKeys(section));
}

void AppSettings::resetAll()
{
    QStringList keys;
    for (int s = 0; s < SectionCount; ++s) {
        if (s != SectionCountdowns)
            keys += sectionKeys(Section(s));
    }
    drop(keys);
}
