#include "timesync.h"

#include <QDateTime>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QTimeZone>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace TimeSync {

namespace {
// 供应商显示名 → 实际请求的主页（响应必带 Date 头）
QString hostOf(const QString &vendor)
{
    if (vendor == QStringLiteral("腾讯云"))
        return QStringLiteral("https://cloud.tencent.com");
    if (vendor == QStringLiteral("百度"))
        return QStringLiteral("https://www.baidu.com");
    if (vendor == QStringLiteral("微软"))
        return QStringLiteral("https://www.microsoft.com");
    if (vendor == QStringLiteral("苹果"))
        return QStringLiteral("https://www.apple.com");
    if (vendor == QStringLiteral("国家授时中心"))
        return QStringLiteral("https://www.ntsc.ac.cn");
    return QStringLiteral("https://www.aliyun.com"); // 阿里云/缺省
}
} // namespace

void fetchUtc(const QString &vendor, QObject *context,
              std::function<void(bool ok, const QDateTime &utc)> done)
{
    auto *nam = new QNetworkAccessManager(context);
    QNetworkRequest request(QUrl(hostOf(vendor)));
    request.setTransferTimeout(8000);
    // Date 头按秒粒度——请求后用本地耗时补偿这一秒的舍入偏差
    const qint64 sentMs = QDateTime::currentMSecsSinceEpoch();
    QNetworkReply *reply = nam->head(request);
    QObject::connect(reply, &QNetworkReply::finished, context,
                     [reply, nam, done, sentMs]() {
                         nam->deleteLater();
                         reply->deleteLater();
                         const QByteArray date = reply->rawHeader("Date");
                         // HTTP 规范保证任何响应（含 302/403/404）都携带 Date 头——
                         // 不以网络层状态码论成败，只要能解析出 UTC 即成功
                         if (date.isEmpty()) {
                             done(false, QDateTime());
                             return;
                         }
                         // RFC 1123："Mon, 18 Nov 2026 03:04:05 GMT"——日期、时刻分开解析，
                         // 直接按 UTC 组装。旧实现先按“本地时区”解析整串再 setTimeSpec(UTC)：
                         // 落在本地夏令时跳过的那一小时里的时刻会先被挪一小时，且该接口
                         // 自 Qt 6.9 起已弃用
                         const QStringList parts =
                             QString::fromLatin1(date).simplified().split(QLatin1Char(' '));
                         QDateTime utc;
                         if (parts.size() >= 5) {
                             const QDate day = QLocale::c().toDate(
                                 parts[1] + QLatin1Char(' ') + parts[2] + QLatin1Char(' ') + parts[3],
                                 QStringLiteral("d MMM yyyy"));
                             const QTime clock = QTime::fromString(parts[4], QStringLiteral("HH:mm:ss"));
                             utc = QDateTime(day, clock, QTimeZone::UTC);
                         }
                         if (!utc.isValid()) {
                             done(false, QDateTime());
                             return;
                         }
                         // 补偿请求耗时的一半（近似网络单程），减去 Date 秒粒度舍入
                         const qint64 roundTrip = QDateTime::currentMSecsSinceEpoch() - sentMs;
                         utc = utc.addMSecs(qMin<qint64>(roundTrip / 2, 500));
                         done(true, utc);
                     });
}

} // namespace TimeSync
