#ifndef TIMESYNC_H
#define TIMESYNC_H

#include <QDateTime>
#include <QString>
#include <functional>

class QObject;

// 网络时间同步：向供应商网站发 HEAD 请求，读取响应 Date 头（HTTP 规范强制
// 携带）得到 UTC 时间——比 NTP(UDP 123) 对校园网防火墙更友好
namespace TimeSync {

// 向 vendor 对应的网站发起一次时间拉取；结果经 done 回调（ok=false 表示
// 请求失败或响应缺少 Date 头）。回调在 context 所在线程触发
void fetchUtc(const QString &vendor, QObject *context,
              std::function<void(bool ok, const QDateTime &utc)> done);

} // namespace TimeSync

#endif // TIMESYNC_H
