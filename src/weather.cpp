#include "weather.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>

#include <memory>

#include "appsettings.h"
#include "logger.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {

constexpr int kRefreshMs = 30 * 60 * 1000; // 正常刷新间隔
constexpr int kRetryMs = 5 * 60 * 1000;    // 失败后重试
constexpr int kStaleSecs = 3 * 60 * 60;    // 超过这么久没更新就不显示

const QSet<QString> &greaterChina()
{
    static const QSet<QString> s{QStringLiteral("CN"), QStringLiteral("HK"), QStringLiteral("MO"), QStringLiteral("TW")};
    return s;
}

// Windows 设置里的“国家或地区”（ISO 两字母码 + 本地化名称）
void homeRegion(QString *iso2, QString *name)
{
#ifdef Q_OS_WIN
    const GEOID id = GetUserGeoID(GEOCLASS_NATION);
    if (id == GEOID_NOT_AVAILABLE)
        return;
    wchar_t buf[128] = {};
    if (iso2 && GetGeoInfoW(id, GEO_ISO2, buf, 128, 0) > 0)
        *iso2 = QString::fromWCharArray(buf).toUpper();
    if (name && GetGeoInfoW(id, GEO_FRIENDLYNAME, buf, 128, 0) > 0)
        *name = QString::fromWCharArray(buf);
#else
    Q_UNUSED(iso2)
    Q_UNUSED(name)
#endif
}

// 中国气象局天气现象代码 → 英文（中文直接用接口给的现象名）
QString cmaEnglish(int code, bool day)
{
    switch (code) {
    case 0: return day ? QStringLiteral("Sunny") : QStringLiteral("Clear");
    case 1: return QStringLiteral("Cloudy");
    case 2: return QStringLiteral("Overcast");
    case 3: return QStringLiteral("Showers");
    case 4: return QStringLiteral("Thundershowers");
    case 5: return QStringLiteral("Thundershowers with hail");
    case 6: return QStringLiteral("Sleet");
    case 7: return QStringLiteral("Light rain");
    case 8: return QStringLiteral("Moderate rain");
    case 9: return QStringLiteral("Heavy rain");
    case 10: return QStringLiteral("Rainstorm");
    case 11: return QStringLiteral("Heavy rainstorm");
    case 12: return QStringLiteral("Severe rainstorm");
    case 13: return QStringLiteral("Snow showers");
    case 14: return QStringLiteral("Light snow");
    case 15: return QStringLiteral("Moderate snow");
    case 16: return QStringLiteral("Heavy snow");
    case 17: return QStringLiteral("Snowstorm");
    case 18: return QStringLiteral("Fog");
    case 19: return QStringLiteral("Freezing rain");
    case 20: return QStringLiteral("Duststorm");
    case 21: return QStringLiteral("Light to moderate rain");
    case 22: return QStringLiteral("Moderate to heavy rain");
    case 23: return QStringLiteral("Heavy rain to rainstorm");
    case 24: return QStringLiteral("Rainstorm");
    case 25: return QStringLiteral("Heavy rainstorm");
    case 26: return QStringLiteral("Light to moderate snow");
    case 27: return QStringLiteral("Moderate to heavy snow");
    case 28: return QStringLiteral("Heavy snow");
    case 29: return QStringLiteral("Dust");
    case 30: return QStringLiteral("Blowing sand");
    case 31: return QStringLiteral("Severe duststorm");
    case 32: case 49: case 57: case 58: return QStringLiteral("Dense fog");
    case 53: case 54: case 55: case 56: return QStringLiteral("Haze");
    case 301: return QStringLiteral("Rain");
    case 302: return QStringLiteral("Snow");
    default: return QString();
    }
}

// 代码对不上时按现象名的关键字给个英文
QString keywordEnglish(const QString &hans, bool day)
{
    if (hans.contains(QStringLiteral("雷")))
        return QStringLiteral("Thunderstorms");
    if (hans.contains(QStringLiteral("雪")))
        return hans.contains(QStringLiteral("雨")) ? QStringLiteral("Sleet") : QStringLiteral("Snow");
    if (hans.contains(QStringLiteral("雨")))
        return QStringLiteral("Rain");
    if (hans.contains(QStringLiteral("霾")))
        return QStringLiteral("Haze");
    if (hans.contains(QStringLiteral("雾")))
        return QStringLiteral("Fog");
    if (hans.contains(QStringLiteral("沙")) || hans.contains(QStringLiteral("尘")))
        return QStringLiteral("Dust");
    if (hans.contains(QStringLiteral("阴")))
        return QStringLiteral("Overcast");
    if (hans.contains(QStringLiteral("云")))
        return QStringLiteral("Cloudy");
    if (hans.contains(QStringLiteral("晴")))
        return day ? QStringLiteral("Sunny") : QStringLiteral("Clear");
    return QString();
}

// Open-Meteo 的 WMO 天气代码 → 简体中文 / 英文
QString wmoHans(int code)
{
    switch (code) {
    case 0: return QStringLiteral("晴");
    case 1: return QStringLiteral("少云");
    case 2: return QStringLiteral("多云");
    case 3: return QStringLiteral("阴");
    case 45: case 48: return QStringLiteral("雾");
    case 51: case 53: case 55: return QStringLiteral("毛毛雨");
    case 56: case 57: return QStringLiteral("冻毛毛雨");
    case 61: return QStringLiteral("小雨");
    case 63: return QStringLiteral("中雨");
    case 65: return QStringLiteral("大雨");
    case 66: case 67: return QStringLiteral("冻雨");
    case 71: return QStringLiteral("小雪");
    case 73: return QStringLiteral("中雪");
    case 75: return QStringLiteral("大雪");
    case 77: return QStringLiteral("米雪");
    case 80: case 81: return QStringLiteral("阵雨");
    case 82: return QStringLiteral("强阵雨");
    case 85: return QStringLiteral("阵雪");
    case 86: return QStringLiteral("强阵雪");
    case 95: return QStringLiteral("雷阵雨");
    case 96: case 99: return QStringLiteral("雷阵雨伴有冰雹");
    default: return QString();
    }
}

QString wmoEnglish(int code, bool day)
{
    switch (code) {
    case 0: return day ? QStringLiteral("Sunny") : QStringLiteral("Clear");
    case 1: return QStringLiteral("Mostly clear");
    case 2: return QStringLiteral("Partly cloudy");
    case 3: return QStringLiteral("Overcast");
    case 45: case 48: return QStringLiteral("Fog");
    case 51: case 53: case 55: return QStringLiteral("Drizzle");
    case 56: case 57: return QStringLiteral("Freezing drizzle");
    case 61: return QStringLiteral("Light rain");
    case 63: return QStringLiteral("Rain");
    case 65: return QStringLiteral("Heavy rain");
    case 66: case 67: return QStringLiteral("Freezing rain");
    case 71: return QStringLiteral("Light snow");
    case 73: return QStringLiteral("Snow");
    case 75: return QStringLiteral("Heavy snow");
    case 77: return QStringLiteral("Snow grains");
    case 80: case 81: return QStringLiteral("Showers");
    case 82: return QStringLiteral("Heavy showers");
    case 85: return QStringLiteral("Snow showers");
    case 86: return QStringLiteral("Heavy snow showers");
    case 95: return QStringLiteral("Thunderstorms");
    case 96: case 99: return QStringLiteral("Thunderstorms with hail");
    default: return QString();
    }
}

// 城市名去掉行政区划后缀再去中国气象局搜站（“杭州市” → “杭州”）
QString stripAdminSuffix(QString name)
{
    name = name.trimmed();
    for (const QString &suffix : {QStringLiteral("特别行政区"), QStringLiteral("自治州"), QStringLiteral("地区"),
                                  QStringLiteral("市"), QStringLiteral("区"), QStringLiteral("县"), QStringLiteral("盟")}) {
        if (name.size() > suffix.size() + 1 && name.endsWith(suffix)) {
            name.chop(suffix.size());
            break;
        }
    }
    return name;
}

QVector<Weather::Place> parseCmaSearch(const QByteArray &json)
{
    QVector<Weather::Place> out;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    if (root.value(QStringLiteral("code")).toInt(-1) != 0)
        return out;
    const QJsonArray arr = root.value(QStringLiteral("data")).toArray();
    for (const QJsonValue &v : arr) {
        const QStringList f = v.toString().split(QLatin1Char('|'));
        if (f.size() < 4 || f[0].isEmpty() || f[1].isEmpty() || f[3] != QStringLiteral("中国"))
            continue; // 中国气象局只用于中国（含港澳台）的地点，国外的交给 Open-Meteo
        Weather::Place p;
        p.provider = QStringLiteral("cma");
        p.id = f[0];
        p.name = f[1];
        p.region = f[3];
        out.append(p);
        if (out.size() >= 8)
            break;
    }
    return out;
}

QVector<Weather::Place> parseOmSearch(const QByteArray &json)
{
    QVector<Weather::Place> out;
    const QJsonArray arr = QJsonDocument::fromJson(json).object().value(QStringLiteral("results")).toArray();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        if (greaterChina().contains(o.value(QStringLiteral("country_code")).toString().toUpper()))
            continue; // 中国的地点走中国气象局
        Weather::Place p;
        p.provider = QStringLiteral("om");
        p.name = o.value(QStringLiteral("name")).toString();
        const QString admin = o.value(QStringLiteral("admin1")).toString();
        const QString country = o.value(QStringLiteral("country")).toString();
        p.region = admin.isEmpty() || admin == p.name ? country : admin + QStringLiteral("，") + country;
        p.lat = o.value(QStringLiteral("latitude")).toDouble();
        p.lon = o.value(QStringLiteral("longitude")).toDouble();
        if (!p.name.isEmpty())
            out.append(p);
        if (out.size() >= 8)
            break;
    }
    return out;
}

} // namespace

namespace Weather {

Service *Service::instance()
{
    static Service *s = new Service(QCoreApplication::instance());
    return s;
}

Service::Service(QObject *parent)
    : QObject(parent)
{
    m_nam = new QNetworkAccessManager(this);
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] { refresh(); });
}

QNetworkReply *Service::get(const QString &url)
{
    QNetworkRequest req{QUrl(url)};
    req.setTransferTimeout(10000);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) SchoolClock/%1")
                      .arg(QCoreApplication::applicationVersion()));
    Log::debug("weather", QStringLiteral("GET %1").arg(url));
    QNetworkReply *reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    return reply;
}

void Service::setEnabled(bool on)
{
    if (m_enabled == on)
        return;
    m_enabled = on;
    if (!on) {
        ++m_generation; // 进行中的请求作废
        m_timer.stop();
        m_busy = false;
        m_started = false;
        emit updated();
        return;
    }
    if (!m_started) {
        m_started = true;
        // 启动时稍等再联网：先让时钟画出来
        QTimer::singleShot(m_report.valid ? 0 : 1500, this, [this] {
            if (m_enabled)
                refresh();
        });
    }
}

void Service::refresh()
{
    if (!m_enabled)
        return;
    ++m_generation;
    m_busy = true;
    m_timer.stop();
    emit updated();
    const AppSettings::WeatherCity city = AppSettings::weatherCity();
    if (city.isAuto()) {
        locateThenFetch();
        return;
    }
    Place p;
    p.provider = city.provider;
    p.id = city.id;
    p.name = city.name;
    p.region = city.region;
    p.lat = city.lat;
    p.lon = city.lon;
    fetchPlace(p);
}

void Service::finish(bool ok, const QString &error, bool retrySoon)
{
    m_busy = false;
    if (ok) {
        m_error.clear();
        m_errorArg.clear();
        m_timer.start(kRefreshMs);
    } else {
        m_error = error;
        // 网络一时不通：5 分钟后重试；定位对不上 / 找不到站这类不会自己变好的：按正常周期再看
        m_timer.start(retrySoon ? kRetryMs : kRefreshMs);
        Log::warning("weather", error.contains(QStringLiteral("%1")) ? QString(error).arg(m_errorArg) : error);
    }
    emit updated();
}

// 自动定位：网络位置（ip-api.com）。与 Windows 的“国家或地区”对不上就不猜（多半是代理 / VPN 的出口）
void Service::locateThenFetch()
{
    const int gen = m_generation;
    QNetworkReply *r = get(QStringLiteral("http://ip-api.com/json/?lang=zh-CN&fields=status,message,country,countryCode,"
                                          "regionName,city,lat,lon"));
    connect(r, &QNetworkReply::finished, this, [this, r, gen] {
        if (gen != m_generation)
            return;
        if (r->error() != QNetworkReply::NoError) {
            m_errorArg = r->errorString();
            finish(false, QStringLiteral("自动定位失败：%1"));
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(r->readAll()).object();
        if (o.value(QStringLiteral("status")).toString() != QLatin1String("success")) {
            m_errorArg = o.value(QStringLiteral("message")).toString();
            finish(false, QStringLiteral("自动定位失败：%1"));
            return;
        }
        const QString cc = o.value(QStringLiteral("countryCode")).toString().toUpper();
        const QString country = o.value(QStringLiteral("country")).toString();
        const QString cityName = o.value(QStringLiteral("city")).toString();
        const QString region = o.value(QStringLiteral("regionName")).toString();
        QString home, homeName;
        homeRegion(&home, &homeName);
        Log::info("weather", QStringLiteral("network location: %1 %2 %3 (%4); Windows region %5")
                                 .arg(country, region, cityName, cc, home));
        if (!home.isEmpty() && cc != home && !(greaterChina().contains(cc) && greaterChina().contains(home))) {
            m_autoPlace = Place();
            m_errorArg = QStringLiteral("%1 %2").arg(country, cityName).trimmed();
            m_report = Report(); // 不显示别处的天气
            finish(false, QStringLiteral("网络位置在%1，与系统设置的国家或地区不符（可能在用代理或 VPN），请手动选择城市"), false);
            return;
        }
        Place p;
        p.name = cityName.isEmpty() ? region : cityName;
        p.region = country;
        p.lat = o.value(QStringLiteral("lat")).toDouble();
        p.lon = o.value(QStringLiteral("lon")).toDouble();
        if (!greaterChina().contains(cc)) {
            p.provider = QStringLiteral("om");
            m_autoPlace = p;
            fetchPlace(p);
            return;
        }
        // 中国（含港澳台）：找最近的中国气象局站点。港澳直接用天文台 / 气象局的站
        p.provider = QStringLiteral("cma");
        if (cc == QLatin1String("HK")) {
            p.id = QStringLiteral("45005");
            p.name = QStringLiteral("香港");
        } else if (cc == QLatin1String("MO")) {
            p.id = QStringLiteral("45011B");
            p.name = QStringLiteral("澳门");
        }
        if (!p.id.isEmpty()) {
            m_autoPlace = p;
            fetchPlace(p);
            return;
        }
        const QStringList queries{stripAdminSuffix(cityName), stripAdminSuffix(region)};
        // 先按城市名、再按省份名搜站。闭包只弱引用自己（强引用由进行中的请求持有，不成环）
        auto tryNext = std::make_shared<std::function<void(int)>>();
        const std::weak_ptr<std::function<void(int)>> weakNext = tryNext;
        *tryNext = [this, gen, p, queries, weakNext](int i) {
            if (gen != m_generation)
                return;
            if (i >= queries.size() || queries[i].isEmpty()) {
                m_errorArg = p.name;
                finish(false, QStringLiteral("找不到“%1”附近的气象站，请手动选择城市"), false);
                return;
            }
            QUrl url(QStringLiteral("https://weather.cma.cn/api/autocomplete"));
            QUrlQuery q;
            q.addQueryItem(QStringLiteral("q"), queries[i]);
            url.setQuery(q);
            QNetworkReply *sr = get(url.toString(QUrl::FullyEncoded));
            connect(sr, &QNetworkReply::finished, this, [this, sr, gen, p, queries, i, self = weakNext.lock()] {
                if (gen != m_generation)
                    return;
                const QVector<Place> found = parseCmaSearch(sr->readAll());
                // 名字完全对上的站优先，否则取第一个
                Place hit;
                for (const Place &f : found) {
                    if (f.name == queries[i]) {
                        hit = f;
                        break;
                    }
                }
                if (hit.id.isEmpty() && !found.isEmpty())
                    hit = found.first();
                if (hit.id.isEmpty()) {
                    if (self)
                        (*self)(i + 1);
                    return;
                }
                hit.region = p.region;
                m_autoPlace = hit;
                fetchPlace(hit);
            });
        };
        (*tryNext)(0);
    });
}

void Service::fetchPlace(const Place &place)
{
    const int gen = m_generation;
    QString url;
    if (place.provider == QLatin1String("cma")) {
        url = QStringLiteral("https://weather.cma.cn/api/weather/view?stationid=%1").arg(place.id);
    } else {
        url = QStringLiteral("https://api.open-meteo.com/v1/forecast?latitude=%1&longitude=%2"
                             "&current=temperature_2m,weather_code,is_day&timezone=auto")
                  .arg(place.lat, 0, 'f', 4)
                  .arg(place.lon, 0, 'f', 4);
    }
    QNetworkReply *r = get(url);
    connect(r, &QNetworkReply::finished, this, [this, r, gen, place] {
        if (gen != m_generation)
            return;
        if (r->error() != QNetworkReply::NoError) {
            m_errorArg = r->errorString();
            finish(false, QStringLiteral("获取天气失败：%1"));
            return;
        }
        const QByteArray body = r->readAll();
        Report rep = place.provider == QLatin1String("cma") ? parseCma(body, QTime::currentTime()) : parseOpenMeteo(body);
        if (!rep.valid) {
            m_errorArg.clear();
            finish(false, QStringLiteral("天气数据无法识别"));
            return;
        }
        if (!place.name.isEmpty())
            rep.city = place.name;
        rep.fetched = QDateTime::currentDateTime();
        m_report = rep;
        Log::info("weather", QStringLiteral("%1: %2 %3 (%4 %5)")
                                 .arg(rep.city, rep.textHans,
                                      rep.hasTemp ? QString::number(rep.temperature, 'f', 1) : QStringLiteral("-"),
                                      rep.provider, place.provider == QLatin1String("cma") ? place.id : QString()));
        finish(true, QString());
    });
}

Report Service::parseCma(const QByteArray &json, const QTime &localNow)
{
    Report r;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    if (root.value(QStringLiteral("code")).toInt(-1) != 0)
        return r;
    const QJsonObject data = root.value(QStringLiteral("data")).toObject();
    r.provider = QStringLiteral("cma");
    r.city = data.value(QStringLiteral("location")).toObject().value(QStringLiteral("name")).toString();
    const double t = data.value(QStringLiteral("now")).toObject().value(QStringLiteral("temperature")).toDouble(9999.0);
    r.hasTemp = t > -90.0 && t < 70.0; // 缺测时接口给 9999
    r.temperature = t;
    // 现象：当天白天（6:00~18:00）用白天的，其余用夜间的；缺了就用另一半
    r.day = localNow.hour() >= 6 && localNow.hour() < 18;
    const QJsonArray daily = data.value(QStringLiteral("daily")).toArray();
    if (!daily.isEmpty()) {
        const QJsonObject d0 = daily.first().toObject();
        const auto usable = [](const QString &s) { return !s.isEmpty() && s != QLatin1String("9999") && s != QStringLiteral("无"); };
        QString text = d0.value(r.day ? QStringLiteral("dayText") : QStringLiteral("nightText")).toString();
        int code = d0.value(r.day ? QStringLiteral("dayCode") : QStringLiteral("nightCode")).toInt(-1);
        if (!usable(text)) {
            text = d0.value(r.day ? QStringLiteral("nightText") : QStringLiteral("dayText")).toString();
            code = d0.value(r.day ? QStringLiteral("nightCode") : QStringLiteral("dayCode")).toInt(-1);
        }
        if (usable(text)) {
            r.textHans = text;
            r.code = code;
        }
    }
    const QString last = data.value(QStringLiteral("lastUpdate")).toString(); // "2026/12/11 20:05"
    r.sourceTime = last.section(QLatin1Char(' '), 1, 1);
    r.valid = !r.textHans.isEmpty() || r.hasTemp;
    return r;
}

Report Service::parseOpenMeteo(const QByteArray &json)
{
    Report r;
    const QJsonObject cur = QJsonDocument::fromJson(json).object().value(QStringLiteral("current")).toObject();
    if (cur.isEmpty() || !cur.contains(QStringLiteral("weather_code")))
        return r;
    r.provider = QStringLiteral("om");
    r.code = cur.value(QStringLiteral("weather_code")).toInt(-1);
    r.day = cur.value(QStringLiteral("is_day")).toInt(1) != 0;
    r.textHans = wmoHans(r.code);
    if (cur.contains(QStringLiteral("temperature_2m"))) {
        r.temperature = cur.value(QStringLiteral("temperature_2m")).toDouble();
        r.hasTemp = true;
    }
    r.sourceTime = cur.value(QStringLiteral("time")).toString().section(QLatin1Char('T'), 1, 1);
    r.valid = !r.textHans.isEmpty() || r.hasTemp;
    return r;
}

QString Service::conditionText(const Report &r)
{
    if (r.textHans.isEmpty())
        return QString();
    switch (I18n::current()) {
    case I18n::Lang::En: {
        QString en = r.provider == QLatin1String("cma") ? cmaEnglish(r.code, r.day) : wmoEnglish(r.code, r.day);
        if (en.isEmpty())
            en = keywordEnglish(r.textHans, r.day);
        return en;
    }
    case I18n::Lang::ZhHK:
    case I18n::Lang::ZhTW: {
        // 系统的简繁转换逐字进行，“云”本身也是繁体字（“人云亦云”），不会转成“雲”——天气里的“云”一律是云彩
        QString t = I18n::toTraditional(r.textHans);
        t.replace(QStringLiteral("云"), QStringLiteral("雲"));
        return t;
    }
    default:
        return r.textHans;
    }
}

QString Service::displayText() const
{
    if (!m_enabled || !m_report.valid || !m_report.fetched.isValid()
        || m_report.fetched.secsTo(QDateTime::currentDateTime()) > kStaleSecs)
        return QString();
    QStringList parts;
    const QString cond = conditionText(m_report);
    if (!cond.isEmpty())
        parts << cond;
    if (m_report.hasTemp)
        parts << (I18n::isEnglish() ? QStringLiteral("%1°C") : QStringLiteral("%1℃")).arg(qRound(m_report.temperature));
    return parts.join(QLatin1Char(' '));
}

QString Service::statusText() const
{
    if (!AppSettings::showWeather())
        return TR("主窗口不显示天气");
    const QString shown = displayText();
    if (!m_error.isEmpty()) {
        QString err = I18n::text(m_error);
        if (err.contains(QStringLiteral("%1")))
            err = err.arg(m_errorArg);
        return shown.isEmpty() ? err : QStringLiteral("%1 · %2").arg(shown, err);
    }
    if (m_busy && shown.isEmpty())
        return TR("正在获取天气…");
    if (shown.isEmpty())
        return TR("暂无天气数据");
    QString city = m_report.city;
    if (I18n::isTraditional())
        city = I18n::toTraditional(city);
    QString s = QStringLiteral("%1 · %2").arg(city, shown);
    if (!m_report.sourceTime.isEmpty())
        s += QStringLiteral(" · ") + TR("%1 更新").arg(m_report.sourceTime);
    s += QStringLiteral(" · ") + (m_report.provider == QLatin1String("cma") ? TR("中国气象局") : QStringLiteral("Open-Meteo"));
    return s;
}

void Service::search(const QString &query, QObject *context, std::function<void(const QVector<Place> &, bool)> done)
{
    const QString q = query.trimmed();
    if (q.isEmpty()) {
        done({}, false);
        return;
    }
    struct Pending
    {
        QVector<Place> cma, om;
        int left = 2;
        int failed = 0;
    };
    auto st = std::make_shared<Pending>();
    QPointer<QObject> ctx(context);
    auto deliver = [st, ctx, done] {
        if (--st->left > 0 || !ctx)
            return;
        done(st->cma + st->om, st->failed == 2);
    };
    QUrl cmaUrl(QStringLiteral("https://weather.cma.cn/api/autocomplete"));
    QUrlQuery cq;
    cq.addQueryItem(QStringLiteral("q"), q);
    cmaUrl.setQuery(cq);
    QNetworkReply *a = get(cmaUrl.toString(QUrl::FullyEncoded));
    connect(a, &QNetworkReply::finished, context, [a, st, deliver] {
        if (a->error() == QNetworkReply::NoError) {
            st->cma = parseCmaSearch(a->readAll());
        } else {
            ++st->failed;
            Log::warning("weather", QStringLiteral("city search (CMA) failed: %1").arg(a->errorString()));
        }
        deliver();
    });
    QUrl omUrl(QStringLiteral("https://geocoding-api.open-meteo.com/v1/search"));
    QUrlQuery oq;
    oq.addQueryItem(QStringLiteral("name"), q);
    oq.addQueryItem(QStringLiteral("count"), QStringLiteral("8"));
    oq.addQueryItem(QStringLiteral("language"), I18n::isEnglish() ? QStringLiteral("en") : QStringLiteral("zh"));
    oq.addQueryItem(QStringLiteral("format"), QStringLiteral("json"));
    omUrl.setQuery(oq);
    QNetworkReply *b = get(omUrl.toString(QUrl::FullyEncoded));
    connect(b, &QNetworkReply::finished, context, [b, st, deliver] {
        if (b->error() == QNetworkReply::NoError) {
            st->om = parseOmSearch(b->readAll());
        } else {
            ++st->failed;
            Log::warning("weather", QStringLiteral("city search (Open-Meteo) failed: %1").arg(b->errorString()));
        }
        deliver();
    });
}

} // namespace Weather
