#include "scheduleswap.h"

#include <QDate>
#include <QSettings>

#include "appsettings.h"
#include "logger.h"

namespace {
const QString kDateValue = QStringLiteral("ScheduleSwapDate");
const QString kDayValue = QStringLiteral("ScheduleSwapDay");
} // namespace

int ScheduleSwap::activeDay()
{
    const QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    // 日期对不上（隔天/改动过系统时间）即视为无调休
    if (settings.value(kDateValue).toString()
        != QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd")))
        return -1;

    const int day = settings.value(kDayValue, -1).toInt();
    return (day >= 0 && day <= 6) ? day : -1;
}

void ScheduleSwap::setDay(int day)
{
    QSettings settings(AppSettings::settingsKey(), QSettings::NativeFormat);
    if (day < 0) {
        settings.remove(kDateValue);
        settings.remove(kDayValue);
        Log::info("settings", QStringLiteral("ScheduleSwap = none"));
        return;
    }
    settings.setValue(kDateValue, QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd")));
    settings.setValue(kDayValue, day);
    Log::info("settings", QStringLiteral("ScheduleSwap = %1").arg(day));
}
