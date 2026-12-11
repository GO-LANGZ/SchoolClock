#ifndef WEATHER_H
#define WEATHER_H

#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// ═════════════════════════════════════════════════════════════════════════════
// 天气（主窗口日期行农历右边那一项）
//
//  · 中国（含港澳台）的地点：中国气象局（weather.cma.cn）——站点搜索 + 当天白天 / 夜间天气现象 +
//    实况气温；国外：Open-Meteo（免密钥）
//  · 地点：设置里选的城市；没选时按网络位置自动定位（ip-api.com）。网络位置与 Windows 的“国家或
//    地区”对不上时（用了代理 / VPN，出口在国外）不乱猜，提示手动选城市
//  · 每 30 分钟刷新一次；失败 5 分钟后重试；数据超过 3 小时没更新就不显示
// ═════════════════════════════════════════════════════════════════════════════
namespace Weather {

// 一个地点（搜索结果 / 设置里存的城市）
struct Place
{
    QString provider; // "cma" = 中国气象局站点（id = 站号）；"om" = Open-Meteo（经纬度）
    QString id;
    QString name;     // 显示名（简体）
    QString region;   // 省份 / 国家（显示用）
    double lat = 0.0;
    double lon = 0.0;
};

struct Report
{
    bool valid = false;
    QString provider;
    QString city;
    int code = -1;       // 天气现象代码（中国气象局 0~58 / Open-Meteo 的 WMO 代码）
    bool day = true;     // 白天（英文“Sunny”/“Clear”之分）
    QString textHans;    // 简体中文现象
    bool hasTemp = false;
    double temperature = 0.0;
    QString sourceTime;  // 数据源的更新时刻（“20:05”）
    QDateTime fetched;
};

class Service : public QObject
{
    Q_OBJECT

public:
    static Service *instance();

    // 时钟不显示天气时不联网；打开后立即拉取一次，之后每 30 分钟
    void setEnabled(bool on);
    bool enabled() const { return m_enabled; }
    // 立即重新定位（自动模式）并拉取（设置里换了城市 / 点了“刷新”）
    void refresh();
    bool busy() const { return m_busy; }

    Report report() const { return m_report; }
    // 主窗口里的天气（当前语言）：“多云 7℃” / “Cloudy 7°C”；没有可用数据时为空
    QString displayText() const;
    // 设置页的状态行（当前语言）：“杭州 · 多云 7℃ · 20:05 更新” / 正在获取 / 失败原因
    QString statusText() const;

    // 城市搜索：中国城市走中国气象局站点，国外走 Open-Meteo 地理编码（两边并行，合并后回调一次）。
    // networkError = 两边都没连上（不是“没有这个城市”）
    void search(const QString &query, QObject *context, std::function<void(const QVector<Place> &, bool networkError)> done);

    // 自检用：两种数据源的解析（无网络）
    static Report parseCma(const QByteArray &json, const QTime &localNow);
    static Report parseOpenMeteo(const QByteArray &json);
    static QString conditionText(const Report &r); // 当前语言的天气现象

signals:
    void updated(); // 天气数据或状态变了

private:
    explicit Service(QObject *parent = nullptr);
    void start();
    void locateThenFetch();
    void fetchPlace(const Place &place);
    void finish(bool ok, const QString &error, bool retrySoon = true);
    QNetworkReply *get(const QString &url);

    QNetworkAccessManager *m_nam = nullptr;
    QTimer m_timer; // 定时刷新 / 失败重试
    bool m_enabled = false;
    bool m_started = false;
    bool m_busy = false;
    int m_generation = 0; // 新一轮刷新开始后，上一轮迟到的回包一律作废
    Report m_report;
    QString m_error;      // 最近一次失败的原因（简体键，显示时翻译）
    QString m_errorArg;
    Place m_autoPlace;    // 自动定位得到的地点
};

} // namespace Weather

#endif // WEATHER_H
