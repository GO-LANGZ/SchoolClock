#ifndef SCHEDULESWAP_H
#define SCHEDULESWAP_H

// 调休：把今日课程临时换成某个星期的课表，跨天自动失效
namespace ScheduleSwap {

// -1 = 无调休；0~6 = 周一~周日
int activeDay();

// day < 0 清除调休
void setDay(int day);

} // namespace ScheduleSwap

#endif // SCHEDULESWAP_H
