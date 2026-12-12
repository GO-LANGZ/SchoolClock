#include "i18n.h"

#include <QHash>
#include <QLocale>
#include <QStringList>

#include <algorithm>

#include "appsettings.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

struct Entry
{
    const char *hans; // 简体中文（键）
    const char *hk;   // 繁體中文（中國香港特別行政區）
    const char *tw;   // 繁體中文（台灣）
    const char *en;   // English（“单数|复数”见 textN）
};

// 界面文字译文表。港、台各用当地习惯说法：如 课程表 → 時間表（港）/ 課表（台）、
// 实时 → 實時（港）/ 即時（台）、磨砂 → 磨砂（港）/ 毛玻璃（台）、星期一 → 星期一（港）/ 週一（台，短名）
const Entry kTable[] = {
    // —— 通用 ——
    {"设置", "設定", "設定", "Settings"},
    {"取消", "取消", "取消", "Cancel"},
    {"确定", "確定", "確定", "OK"},
    {"保存", "儲存", "儲存", "Save"},
    {"修改", "修改", "編輯", "Edit"},
    {"删除", "刪除", "刪除", "Delete"},
    {"打开", "開啟", "開啟", "Open"},
    {"关闭", "關閉", "關閉", "Close"},
    {"默认", "預設", "預設", "Default"},
    {"（默认）", "（預設）", "（預設）", " (default)"},
    {"修改成功", "修改成功", "變更成功", "Saved"},
    {"今天", "今天", "今天", "Today"},

    // —— 导航 ——
    {"启动", "啟動", "啟動", "Startup"},
    {"时间", "時間", "時間", "Time"},
    {"外观", "外觀", "外觀", "Appearance"},
    {"文字", "文字", "文字", "Text"},
    {"透明度", "透明度", "透明度", "Transparency"},
    {"课程表", "時間表", "課表", "Timetable"},
    {"倒计时", "倒數", "倒數計時", "Countdowns"},

    // —— 启动 ——
    {"管理时钟的启动行为", "管理時鐘的啟動方式", "管理時鐘的啟動方式", "How the clock starts"},
    {"开机自启动", "開機時自動啟動", "開機自動啟動", "Launch at startup"},
    {"登录 Windows 后自动启动时钟", "登入 Windows 後自動啟動時鐘", "登入 Windows 後自動啟動時鐘",
     "Start the clock when you sign in to Windows"},
    {"设置高优先级", "設定高優先級", "設定高優先順序", "Set high priority"},
    {"移除高优先级", "移除高優先級", "移除高優先順序", "Remove high priority"},
    {"由高优先级任务在登录时以管理员权限启动", "由高優先級工作在登入時以管理員權限啟動",
     "由高優先順序工作在登入時以系統管理員權限啟動", "Started with admin rights at sign-in by a high-priority task"},
    {"操作未完成：需要管理员权限", "操作未完成：需要管理員權限", "操作未完成：需要系統管理員權限",
     "Not done: administrator rights are required"},
    {"无法移除高优先级任务：需要管理员权限", "無法移除高優先級工作：需要管理員權限",
     "無法移除高優先順序工作：需要系統管理員權限", "Couldn't remove the high-priority task: administrator rights are required"},
    {"默认对齐方式", "預設位置", "預設位置", "Default position"},
    {"启动时钟时的对齐方式", "啟動時鐘時的位置", "啟動時鐘時的位置", "Where the clock appears at startup"},
    {"上次位置", "上次位置", "上次位置", "Last position"},
    {"左上", "左上", "左上", "Top left"},
    {"左中", "左中", "左中", "Middle left"},
    {"左下", "左下", "左下", "Bottom left"},
    {"中上", "中上", "中上", "Top center"},
    {"中心", "中心", "中心", "Center"},
    {"中下", "中下", "中下", "Bottom center"},
    {"右上", "右上", "右上", "Top right"},
    {"右中", "右中", "右中", "Middle right"},
    {"右下", "右下", "右下", "Bottom right"},
    {"立即更改", "立即更改", "立即變更", "Apply now"},

    // —— 时间 ——
    {"管理时间设置", "管理時間設定", "管理時間設定", "Time settings"},
    {"上下课时间补偿", "上下課時間補償", "上下課時間補償", "Bell offset"},
    {"正数提前，负数延后", "正數提前，負數延後", "正數提前，負數延後", "Positive = earlier, negative = later"},
    {"跟随系统时间", "跟隨系統時間", "跟隨系統時間", "Use system time"},
    {"与系统时间同步", "與系統時間同步", "與系統時間同步", "Follow the Windows clock"},
    {"时间服务器", "時間伺服器", "時間伺服器", "Time server"},
    {"设置时间同步网站", "設定時間同步網站", "設定時間同步網站", "Where to get the time from"},
    {"立即同步", "立即同步", "立即同步", "Sync now"},
    {"立即从网站上拉取当前时间", "立即從網站取得目前時間", "立即從網站取得目前時間", "Fetch the current time now"},
    {"同步失败：无法连接所选时间服务器", "同步失敗：無法連線到所選的時間伺服器", "同步失敗：無法連線到所選的時間伺服器",
     "Sync failed: can't reach the selected time server"},
    {"同步成功", "同步成功", "同步成功", "Time synced"},
    {"时区", "時區", "時區", "Time zone"},
    {"设置时钟时区", "設定時鐘時區", "設定時鐘時區", "Time zone for the clock"},
    {"阿里云", "阿里雲", "阿里雲", "Alibaba Cloud"},
    {"腾讯云", "騰訊雲", "騰訊雲", "Tencent Cloud"},
    {"百度", "百度", "百度", "Baidu"},
    {"微软", "微軟", "微軟", "Microsoft"},
    {"苹果", "蘋果", "蘋果", "Apple"},
    {"国家授时中心", "國家授時中心", "國家授時中心", "National Time Service Center"},

    // —— 外观 ——
    {"调整时钟的视觉表现", "調整時鐘的外觀", "調整時鐘的外觀", "How the clock looks"},
    {"显示方式", "顯示方式", "顯示方式", "Style"},
    {"液态玻璃", "液態玻璃", "液態玻璃", "Liquid Glass"},
    {"黑白", "黑白", "黑白", "Mono"},
    {"高对比度", "高對比度", "高對比", "High contrast"},
    {"高对比度模式", "高對比度配色", "高對比配色", "High-contrast colors"},
    {"修改高对比度模式配色", "更改高對比度模式的配色", "變更高對比模式的配色", "Colors used in high contrast"},
    {"彩色", "彩色", "彩色", "Color"},
    {"背景刷新率", "背景刷新率", "背景更新頻率", "Background refresh rate"},
    {"高对比度 / 液态玻璃的背景采样频率", "高對比度 / 液態玻璃的背景取樣頻率", "高對比 / 液態玻璃的背景取樣頻率",
     "How often High contrast / Liquid Glass sample the background"},
    {"高对比度刷新率", "高對比度刷新率", "高對比更新頻率", "High-contrast refresh rate"},
    {"时钟", "時鐘", "時鐘", "Clock"},

    // —— 文字 ——
    {"主窗口每一行的字体与字号", "主視窗每一行的字型與大小", "主視窗每一行的字型與大小", "Font and size of each line on the clock"},
    {"HH:mm:ss 大字", "HH:mm:ss 大字", "HH:mm:ss 大字", "The big HH:mm:ss"},
    {"课程状态", "課堂狀態", "課程狀態", "Class status"},
    {"正在上课 / 下节课倒计时", "正在上課 / 下一節倒數", "正在上課 / 下一節倒數", "In class / next class countdown"},
    {"日期、星期与农历", "日期、星期與農曆", "日期、星期與農曆", "Date, weekday and lunar date"},
    {"重要日期倒计时", "重要日子倒數", "重要日期倒數", "Countdowns to important dates"},
    {"%1字体", "%1字型", "%1字型", "%1 font"},
    {"%1字号", "%1字體大小", "%1字型大小", "%1 size"},
    {"主窗口", "主視窗", "主視窗", "Clock window"},
    {"等距数字", "等寬數字", "等寬數字", "Monospaced digits"},
    {"时间数字", "時間數字", "時間數字", "Time digits"},

    // —— 透明度 ——
    {"管理时钟的透明度选项", "管理時鐘的透明度選項", "管理時鐘的透明度選項", "Clock transparency"},
    {"时钟不透明度", "時鐘不透明度", "時鐘不透明度", "Clock opacity"},
    {"拖动滑块调整时钟的不透明度", "拖動滑桿調整時鐘的不透明度", "拖曳滑桿調整時鐘的不透明度", "Drag to set how see-through the clock is"},
    {"点击时变透明", "點擊時變透明", "點按時變透明", "Fade when clicked"},
    {"点击窗口时增加透明度", "點擊視窗時增加透明度", "點按視窗時增加透明度", "Make the clock see-through when clicked"},
    {"透明时长", "透明時長", "透明時間長度", "Fade duration"},
    {"点击后透明持续时间", "點擊後保持透明的時間", "點按後保持透明的時間", "How long it stays see-through"},

    // —— 课程表 ——
    {"调整课程安排", "調整課堂安排", "調整課程安排", "Classes and timetable"},
    {"调休", "調課", "調課", "Swap day"},
    {"临时调整今日课程", "今天暫時改用另一天的時間表", "今天暫時改用另一天的課表", "Use another weekday's timetable today"},
    {"无（%1）", "無（%1）", "無（%1）", "None (%1)"},
    {"修改每节课的时间和科目", "修改每節課的時間和科目", "修改每節課的時間和科目", "Change each class's time and subject"},
    {"编辑课程表", "編輯時間表", "編輯課表", "Edit timetable"},
    {"今日课表 · 按%1", "今日時間表 · 按%1", "今日課表 · 按%1", "Today · as %1"},
    {"今日课表 · %1", "今日時間表 · %1", "今日課表 · %1", "Today · %1"},
    {"未能成功载入课程表（schedule.csv）", "未能載入時間表（schedule.csv）", "無法載入課表（schedule.csv）",
     "Couldn't load the timetable (schedule.csv)"},
    {"今天没有课，好好休息", "今天沒有課，好好休息", "今天沒有課，好好休息", "No classes today — enjoy the rest"},
    {"课程表已保存", "時間表已儲存", "課表已儲存", "Timetable saved"},

    // —— 倒计时 ——
    {"重要日期提醒", "重要日子提醒", "重要日期提醒", "Reminders for important dates"},
    {"添加倒计时", "新增倒數", "新增倒數計時", "Add countdown"},
    {"已添加", "已新增", "已新增", "Added"},
    {"还没有倒计时，点击“添加倒计时”创建一个", "還沒有倒數，點擊「新增倒數」建立一個", "還沒有倒數計時，點按「新增倒數計時」建立一個",
     "No countdowns yet — click \"Add countdown\" to create one"},
    {"已有倒计时：%1", "已有倒數：%1", "已有倒數計時：%1", "Countdowns: %1"},
    {"修改倒计时", "修改倒數", "編輯倒數計時", "Edit countdown"},
    {"已删除", "已刪除", "已刪除", "Deleted"},
    {"还有 %1 天", "還有 %1 天", "還有 %1 天", "in %1 day|in %1 days"},
    {"就是今天", "就是今天", "就是今天", "Today"},
    {"已过 %1 天", "已過 %1 天", "已過 %1 天", "%1 day ago|%1 days ago"},
    {"事件名称", "事件名稱", "事件名稱", "Event"},
    {"例如：期末考试", "例如：期末考試", "例如：期末考", "e.g. Final exams"},
    {"日期", "日期", "日期", "Date"},

    // —— 通用页 ——
    {"语言", "語言", "語言", "Language"},
    {"界面与时钟显示的语言", "介面與時鐘顯示的語言", "介面與時鐘顯示的語言", "Language for Settings and the clock"},
    {"语言已切换", "語言已切換", "語言已切換", "Language changed"},
    {"无法写入 %1：%2", "無法寫入 %1：%2", "無法寫入 %1：%2", "Can't write %1: %2"},
    {"保存失败：%1", "儲存失敗：%1", "儲存失敗：%1", "Couldn't save: %1"},
    {"重置", "重設", "重設", "Reset"},
    {"程序文件夹", "程式資料夾", "程式資料夾", "App folder"},
    {"关于", "關於", "關於", "About"},

    // —— 课程表编辑器 ——
    {"按星期分别设置每天各节课的上课、下课时间和课程；周六、周日留空即为休息。"
     "“时间套用到其他天”“复制本日到…”可以快速填写，保存后时钟立即生效。",
     "按星期分別設定每天各節課的上課、下課時間和科目；星期六、星期日留空即為休息。"
     "「時間套用到其他日子」「複製這天到…」可以快速填寫，儲存後時鐘立即生效。",
     "按星期分別設定每天各節課的上課、下課時間和課程；週六、週日留空即為休息。"
     "「時間套用到其他天」「複製本日到…」可以快速填寫，儲存後時鐘立即生效。",
     "Set each day's class times and subjects separately; leave Saturday and Sunday empty for days off. "
     "\"Use times on other days\" and \"Copy this day to…\" speed things up. The clock updates as soon as you save."},
    {"文件：", "檔案：", "檔案：", "File: "},
    {"节次", "節數", "節次", "#"},
    {"上课", "上課", "上課", "Start"},
    {"下课", "下課", "下課", "End"},
    {"时长", "時長", "時長", "Length"},
    {"课程", "科目", "課程", "Subject"},
    {"课程名", "科目名稱", "課程名稱", "Subject"},
    {"添加一节", "新增一節", "新增一節", "Add period"},
    {"时间套用到其他天", "時間套用到其他日子", "時間套用到其他天", "Use times on other days"},
    {"按节次把这一天的上课 / 下课时间套用到其他有课的日子，课程不变",
     "按節數把這一天的上課 / 下課時間套用到其他有課的日子，科目不變",
     "按節次把這一天的上課 / 下課時間套用到其他有課的日子，課程不變",
     "Copies this day's start and end times to the other school days, period by period; subjects stay the same"},
    {"复制本日到…", "複製這天到…", "複製本日到…", "Copy this day to…"},
    {"复制本日到", "複製這天到", "複製本日到", "Copy this day to"},
    {"其他工作日（周一至周五）", "其他上課日（星期一至五）", "其他工作日（週一至週五）", "Other weekdays (Mon–Fri)"},
    {"删除这一节", "刪除這一節", "刪除這一節", "Delete this period"},
    {"%1 分钟", "%1 分鐘", "%1 分鐘", "%1 min"},
    {"%1没有课（休息日）。要补课就点“添加一节”", "%1沒有課（休息日）。要補課就點「新增一節」",
     "%1沒有課（休息日）。要補課就點按「新增一節」", "No classes on %1 (day off). Click \"Add period\" for make-up classes."},
    {"%1还没有课程，点“添加一节”开始", "%1還沒有課，點「新增一節」開始", "%1還沒有課程，點按「新增一節」開始",
     "No classes on %1 yet — click \"Add period\" to start"},
    {"%1还没有课程", "%1還沒有課", "%1還沒有課程", "No classes on %1 yet"},
    {"其他天还没有课程", "其他日子還沒有課", "其他天還沒有課程", "The other days have no classes yet"},
    {"已按节次把时间套用到其他 %1 天（课程不变）", "已按節數把時間套用到其他 %1 天（科目不變）",
     "已按節次把時間套用到其他 %1 天（課程不變）",
     "Times copied to %1 other day (subjects unchanged)|Times copied to %1 other days (subjects unchanged)"},
    {"已复制到其他工作日", "已複製到其他上課日", "已複製到其他工作日", "Copied to the other weekdays"},
    {"已复制到%1", "已複製到%1", "已複製到%1", "Copied to %1"},
    {"%1第 %2 节的上课时间不正确（例如 8:00）", "%1第 %2 節的上課時間不正確（例如 8:00）",
     "%1第 %2 節的上課時間不正確（例如 8:00）", "%1, period %2: the start time isn't valid (e.g. 8:00)"},
    {"%1第 %2 节的下课时间不正确（例如 8:45）", "%1第 %2 節的下課時間不正確（例如 8:45）",
     "%1第 %2 節的下課時間不正確（例如 8:45）", "%1, period %2: the end time isn't valid (e.g. 8:45)"},
    {"%1第 %2 节的下课时间要晚于上课时间", "%1第 %2 節的下課時間要晚於上課時間", "%1第 %2 節的下課時間要晚於上課時間",
     "%1, period %2: it must end after it starts"},
    {"%1第 %2 节和第 %3 节的时间重叠了", "%1第 %2 節和第 %3 節的時間重疊了", "%1第 %2 節和第 %3 節的時間重疊了",
     "%1: periods %2 and %3 overlap"},
    {"至少需要一节课", "至少需要一節課", "至少需要一節課", "Add at least one class"},

    // —— 时钟窗口 / 右键菜单 ——
    {"快速对齐", "快速對齊", "快速對齊", "Quick align"},
    {"重置位置", "重設位置", "重設位置", "Reset position"},
    {"退出程序", "結束程式", "結束程式", "Quit"},
    {"距离 %1 还剩 %2 天", "距離 %1 還有 %2 天", "距離 %1 還有 %2 天", "%2 day until %1|%2 days until %1"},
    {"%1时", "%1小時", "%1小時", "%1h "},
    {"%1分%2秒", "%1分%2秒", "%1分%2秒", "%1m %2s"},
    {"未能成功载入课程表", "未能載入時間表", "無法載入課表", "Couldn't load the timetable"},
    {"周末愉快", "週末愉快", "週末愉快", "Have a nice weekend"},
    {"正在上课：%1 还剩%2下课", "正在上課：%1 還有%2下課", "正在上課：%1 還有%2下課", "In class: %1 · %2 left"},
    {"下节课：%1 还剩%2上课", "下一節：%1 還有%2上課", "下一節：%1 還有%2上課", "Next: %1 in %2"},
    {"明日第一节课：%1", "明日第一節：%1", "明天第一節：%1", "Tomorrow's first class: %1"},
    {"已放学", "已放學", "已放學", "School's out"},
    {"时钟已在运行。", "時鐘已在執行。", "時鐘已在執行。", "The clock is already running."},

    // —— 外观：显示方式 / 主窗口显示内容 / 天气 ——
    {"时间数字的显示方式", "時間數字的顯示方式", "時間數字的顯示方式", "How the time digits are drawn"},
    {"时间的显示方式", "時間的顯示方式", "時間的顯示方式", "Time style"},
    {"详细信息", "詳細資料", "詳細資訊", "Details"},
    {"课程状态、日期与倒计时的显示方式", "課堂狀態、日期與倒數的顯示方式", "課程狀態、日期與倒數計時的顯示方式",
     "How class status, date and countdowns are drawn"},
    {"详细信息的显示方式", "詳細資料的顯示方式", "詳細資訊的顯示方式", "Details style"},
    {"主窗口显示内容", "主視窗顯示內容", "主視窗顯示內容", "Shown on the clock"},
    {"月、日与星期", "月、日與星期", "月、日與星期", "Month, day and weekday"},
    {"农历", "農曆", "農曆", "Lunar date"},
    {"农历日期与节气", "農曆日期與節氣", "農曆日期與節氣", "Lunar date and solar terms"},
    {"天气", "天氣", "天氣", "Weather"},
    {"农历右边显示当地天气", "在農曆右邊顯示當地天氣", "在農曆右邊顯示當地天氣", "Local weather, shown after the lunar date"},
    {"城市", "城市", "城市", "City"},
    {"城市：%1", "城市：%1", "城市：%1", "City: %1"},
    {"刷新", "重新整理", "重新整理", "Refresh"},
    {"选择城市…", "選擇城市…", "選擇城市…", "Choose city…"},
    {"自动定位", "自動定位", "自動定位", "Automatic"},
    {"中国气象局", "中國氣象局", "中國氣象局", "CMA"},
    {"中国气象局（CMA）", "中國氣象局", "中國氣象局", "China Meteorological Administration"},
    {"主窗口不显示天气", "主視窗不顯示天氣", "主視窗不顯示天氣", "Weather is hidden on the clock"},
    {"正在获取天气…", "正在取得天氣…", "正在取得天氣…", "Getting the weather…"},
    {"暂无天气数据", "暫無天氣資料", "暫無天氣資料", "No weather data yet"},
    {"%1 更新", "%1 更新", "%1 更新", "updated %1"},
    {"自动定位失败：%1", "自動定位失敗：%1", "自動定位失敗：%1", "Couldn't find your location: %1"},
    {"网络位置在%1，与系统设置的国家或地区不符（可能在用代理或 VPN），请手动选择城市",
     "網絡位置在%1，與系統設定的國家或地區不符（可能正在使用代理或 VPN），請手動選擇城市",
     "網路位置在%1，與系統設定的國家或地區不符（可能正在使用 Proxy 或 VPN），請手動選擇城市",
     "Your network appears to be in %1, which doesn't match the country or region set in Windows (a proxy or VPN?). "
     "Choose a city instead."},
    {"找不到“%1”附近的气象站，请手动选择城市", "找不到「%1」附近的氣象站，請手動選擇城市", "找不到「%1」附近的氣象站，請手動選擇城市",
     "No weather station found near \"%1\". Choose a city instead."},
    {"获取天气失败：%1", "取得天氣失敗：%1", "取得天氣失敗：%1", "Couldn't get the weather: %1"},
    {"天气数据无法识别", "無法識別天氣資料", "無法辨識天氣資料", "Couldn't read the weather data"},

    // —— 精简模式 ——
    {"精简模式", "精簡模式", "精簡模式", "Lite Mode"},
    {"更轻量的时钟（Rust 版开发中，目前只预览切换动画）", "更輕量的時鐘（Rust 版開發中，目前只預覽切換動畫）",
     "更輕量的時鐘（Rust 版開發中，目前只預覽切換動畫）",
     "A lighter clock (the Rust version is in development; for now this previews the switch animation)"},
    {"切换", "切換", "切換", "Switch"},

    // —— 选择城市 ——
    {"选择城市", "選擇城市", "選擇城市", "Choose city"},
    {"输入城市名，如 杭州 / hangzhou / London", "輸入城市名稱，例如 杭州 / hangzhou / London",
     "輸入城市名稱，例如 杭州 / hangzhou / London", "Type a city, e.g. Hangzhou / 杭州 / London"},
    {"中国的城市使用中国气象局的数据，其他地区使用 Open-Meteo", "中國的城市使用中國氣象局的資料，其他地區使用 Open-Meteo",
     "中國的城市使用中國氣象局的資料，其他地區使用 Open-Meteo",
     "Places in China use China Meteorological Administration data; elsewhere uses Open-Meteo"},
    {"改用自动定位", "改用自動定位", "改用自動定位", "Use automatic location"},
    {"正在搜索…", "正在搜尋…", "正在搜尋…", "Searching…"},
    {"没有找到“%1”，换个写法试试", "找不到「%1」，換個寫法再試", "找不到「%1」，換個寫法再試試",
     "Nothing found for \"%1\" — try another spelling"},
    {"找到 %1 个地点", "找到 %1 個地點", "找到 %1 個地點", "Found %1 place|Found %1 places"},
    {"搜索失败：连不上天气服务，请检查网络后再试", "搜尋失敗：連不上天氣服務，請檢查網絡後再試", "搜尋失敗：連不上天氣服務，請檢查網路後再試",
     "Search failed: can't reach the weather service. Check your connection and try again."},

    // —— 液态玻璃 ——
    {"时间数字的玻璃质感（时间的显示方式为“液态玻璃”时生效）", "時間數字的玻璃質感（時間的顯示方式為「液態玻璃」時生效）",
     "時間數字的玻璃質感（時間的顯示方式為「液態玻璃」時生效）",
     "The glass look of the time digits (applies when the time style is Liquid Glass)"},
    {"折射", "折射", "折射", "Refraction"},
    {"透过数字看到的背景弯折得多厉害", "透過數字看到的背景彎折程度", "透過數字看到的背景彎折程度",
     "How strongly the background bends through the digits"},
    {"厚度", "厚度", "厚度", "Thickness"},
    {"玻璃边缘圆弧斜面的宽度", "玻璃邊緣圓弧斜面的闊度", "玻璃邊緣圓弧斜面的寬度", "Width of the rounded bevel at the glass edge"},
    {"磨砂", "磨砂", "毛玻璃", "Frost"},
    {"0% 为清透玻璃，越高越像磨砂玻璃", "0% 為清透玻璃，越高越像磨砂玻璃", "0% 為清透玻璃，越高越像毛玻璃",
     "0% is clear glass; higher looks more frosted"},
    {"色散", "色散", "色散", "Dispersion"},
    {"边缘的彩虹色边", "邊緣的彩虹色邊", "邊緣的彩虹色邊", "Rainbow fringes at the edges"},
    {"高光", "高光", "高光", "Highlights"},
    {"边缘的亮弧与反光", "邊緣的亮弧與反光", "邊緣的亮弧與反光", "Bright arcs and reflections on the edges"},
    {"投影", "陰影", "陰影", "Shadow"},
    {"数字下方的柔和阴影", "數字下方的柔和陰影", "數字下方的柔和陰影", "Soft shadow under the digits"},
    {"参数（100% 为默认）", "參數（100% 為預設）", "參數（100% 為預設）", "Parameters (100% = default)"},
    {"每个数字等宽排布，跳秒时只有变化的数字渐变，整行不晃动；冒号两侧不留空",
     "每個數字等寬排列，跳秒時只有變化的數字漸變，整行不會晃動；冒號兩側不留空位",
     "每個數字等寬排列，跳秒時只有變化的數字漸變，整行不會晃動；冒號兩側不留空白",
     "Every digit gets the same width; only changing digits animate, so the row never shifts. No gaps around the colons"},

    // —— 日志 ——
    {"日志", "日誌", "記錄檔", "Logs"},
    {"记录程序的运行情况，出了问题便于排查", "記錄程式的運作情況，出現問題時方便排查", "記錄程式的執行情況，發生問題時方便排查",
     "Records what the app does, to help track down problems"},
    {"位置", "位置", "位置", "Location"},
    {"保存位置", "儲存位置", "儲存位置", "Location"},
    {"选择…", "選擇…", "選擇…", "Choose…"},
    {"系统", "系統", "系統", "System"},
    {"自定义文件夹", "自訂資料夾", "自訂資料夾", "Custom folder"},
    {"打开日志文件夹", "開啟日誌資料夾", "開啟記錄檔資料夾", "Open log folder"},
    {"每天一个文件（SchoolClock_日期.log），保留最近 %1 天", "每日一個檔案（SchoolClock_日期.log），保留最近 %1 天",
     "每天一個檔案（SchoolClock_日期.log），保留最近 %1 天", "One file per day (SchoolClock_date.log); the last %1 days are kept"},
    {"级别", "級別", "層級", "Level"},
    {"日志级别", "日誌級別", "記錄層級", "Log level"},
    {"级别越高记录越详细；排查问题时可临时改为“调试”", "級別越高記錄越詳細；排查問題時可暫時改為「偵錯」",
     "層級越高記錄越詳細；排查問題時可暫時改為「偵錯」",
     "Higher levels record more detail; switch to Debug temporarily when troubleshooting"},
    {"不记录", "不記錄", "不記錄", "Off"},
    {"错误", "錯誤", "錯誤", "Errors"},
    {"警告", "警告", "警告", "Warnings"},
    {"信息（推荐）", "資訊（建議）", "資訊（建議）", "Info (recommended)"},
    {"调试", "偵錯", "偵錯", "Debug"},
    {"所选文件夹无法写入，已改用：%1", "無法寫入所選資料夾，已改用：%1", "無法寫入所選資料夾，已改用：%1",
     "Can't write to the chosen folder; using %1"},
    {"选择日志文件夹", "選擇日誌資料夾", "選擇記錄檔資料夾", "Choose a log folder"},
    {"所选文件夹无法写入，已改用系统目录", "無法寫入所選資料夾，已改用系統目錄", "無法寫入所選資料夾，已改用系統目錄",
     "Can't write to that folder; using the system folder"},

    // —— 重置 ——
    {"把某一页的设置恢复为默认值，其他页不受影响", "把某一頁的設定還原為預設值，其他頁不受影響", "把某一頁的設定還原為預設值，其他頁不受影響",
     "Restore one page's settings to their defaults; other pages stay as they are"},
    {"按页重置", "按頁重設", "按頁重設", "By page"},
    {"重置“%1”设置", "重設「%1」設定", "重設「%1」設定", "Reset %1 settings"},
    {"默认对齐方式恢复为“右上”；开机自启动不变", "預設位置還原為「右上」；開機時自動啟動不變", "預設位置還原為「右上」；開機自動啟動不變",
     "Default position goes back to Top right; launch at startup is unchanged"},
    {"时间补偿、跟随系统时间、时间服务器与时区", "時間補償、跟隨系統時間、時間伺服器與時區", "時間補償、跟隨系統時間、時間伺服器與時區",
     "Bell offset, system time, time server and time zone"},
    {"显示方式、高对比度配色、刷新率与主窗口显示内容；语言与天气城市不变",
     "顯示方式、高對比度配色、刷新率與主視窗顯示內容；語言與天氣城市不變",
     "顯示方式、高對比配色、更新頻率與主視窗顯示內容；語言與天氣城市不變",
     "Styles, high-contrast colors, refresh rate and what the clock shows; language and weather city are kept"},
    {"折射、厚度、磨砂、色散、高光与投影", "折射、厚度、磨砂、色散、高光與陰影", "折射、厚度、毛玻璃、色散、高光與陰影",
     "Refraction, thickness, frost, dispersion, highlights and shadow"},
    {"各行字体、字号与等距数字", "各行字型、大小與等寬數字", "各行字型、大小與等寬數字", "Fonts, sizes and monospaced digits"},
    {"时钟不透明度、点击时变透明与透明时长", "時鐘不透明度、點擊時變透明與透明時長", "時鐘不透明度、點按時變透明與透明時間長度",
     "Clock opacity, fade when clicked and fade duration"},
    {"取消今天的调休；课程表文件不变", "取消今天的調課；時間表檔案不變", "取消今天的調課；課表檔案不變",
     "Cancels today's swap day; the timetable file is unchanged"},
    {"日志保存位置与级别", "日誌儲存位置與級別", "記錄檔儲存位置與層級", "Log location and level"},
    {"更多", "更多", "更多", "More"},
    {"清空倒计时", "清除所有倒數", "清除所有倒數計時", "Clear countdowns"},
    {"删除全部倒计时", "刪除全部倒數", "刪除全部倒數計時", "Delete all countdowns"},
    {"清空", "清除", "清除", "Clear"},
    {"重置全部设置", "重設全部設定", "重設全部設定", "Reset all settings"},
    {"以上各页全部恢复默认；倒计时、课程表、语言、天气城市和开机自启动不变",
     "以上各頁全部還原預設；倒數、時間表、語言、天氣城市和開機時自動啟動不變",
     "以上各頁全部還原預設；倒數計時、課表、語言、天氣城市和開機自動啟動不變",
     "Every page above goes back to its defaults; countdowns, timetable, language, weather city and launch at startup are kept"},
    {"全部重置", "全部重設", "全部重設", "Reset all"},
    {"还没有倒计时", "還沒有倒數", "還沒有倒數計時", "No countdowns yet"},
    {"确定要删除全部 %1 个倒计时吗？此操作无法撤销。", "確定要刪除全部 %1 個倒數嗎？此操作無法復原。",
     "確定要刪除全部 %1 個倒數計時嗎？此動作無法復原。",
     "Delete the %1 countdown? This can't be undone.|Delete all %1 countdowns? This can't be undone."},
    {"确定要把“%1”页的设置恢复为默认值吗？", "確定要把「%1」頁的設定還原為預設值嗎？", "確定要把「%1」頁的設定還原為預設值嗎？",
     "Restore the %1 settings to their defaults?"},
    {"已清空倒计时", "已清除所有倒數", "已清除所有倒數計時", "Countdowns cleared"},
    {"已重置“%1”设置", "已重設「%1」設定", "已重設「%1」設定", "%1 settings reset"},
    {"确定要把全部设置恢复为默认值吗？\n倒计时、课程表、语言、天气城市和开机自启动不会改变。",
     "確定要把全部設定還原為預設值嗎？\n倒數、時間表、語言、天氣城市和開機時自動啟動不會改變。",
     "確定要把全部設定還原為預設值嗎？\n倒數計時、課表、語言、天氣城市和開機自動啟動不會變更。",
     "Restore all settings to their defaults?\nCountdowns, the timetable, language, weather city and launch at startup won't change."},
    {"已重置全部设置", "已重設全部設定", "已重設全部設定", "All settings reset"},

    // —— 关于 ——
    // —— 关于：检查更新 ——
    {"检查更新", "檢查更新", "檢查更新", "Check for updates"},
    {"更新", "更新", "更新", "Updates"},
    {"当前版本 %1，从 GitHub 检查有没有新版本", "目前版本 %1，從 GitHub 檢查有沒有新版本", "目前版本 %1，從 GitHub 檢查是否有新版本", "Version %1 — check GitHub for a newer release"},
    {"正在连接 GitHub…", "正在連接 GitHub…", "正在連線至 GitHub…", "Contacting GitHub…"},
    {"已是最新版本（%1）", "已是最新版本（%1）", "已是最新版本（%1）", "Up to date (%1)"},
    {"已是最新版本", "已是最新版本", "已是最新版本", "You're up to date"},
    {"发现新版本", "發現新版本", "發現新版本", "Update available"},
    {"发现新版本 %1（当前 %2）", "發現新版本 %1（目前 %2）", "發現新版本 %1（目前 %2）", "Version %1 is available (you have %2)"},
    {"发现新版本 %1（当前 %2）。是否下载并更新？下载完成后会自动替换程序文件并重新启动；课程表、日志等你自己的文件保持不变。", "發現新版本 %1（目前 %2）。要下載並更新嗎？下載完成後會自動替換程式檔案並重新啟動；時間表、日誌等你自己的檔案保持不變。", "發現新版本 %1（目前 %2）。要下載並更新嗎？下載完成後會自動取代程式檔案並重新啟動；課表、記錄檔等你自己的檔案保持不變。", "Version %1 is available (you have %2). Download and update now? When the download finishes the program files are replaced and the clock restarts; your timetable, logs and other files are left untouched."},
    {"更新内容：", "更新內容：", "更新內容：", "What's new:"},
    {"下载并更新", "下載並更新", "下載並更新", "Download and update"},
    {"下载更新", "下載更新", "下載更新", "Download update"},
    {"正在下载 %1 · %2%（%3 / %4 MB）", "正在下載 %1 · %2%（%3 / %4 MB）", "正在下載 %1 · %2%（%3 / %4 MB）", "Downloading %1 · %2% (%3 / %4 MB)"},
    {"正在下载 %1…", "正在下載 %1…", "正在下載 %1…", "Downloading %1…"},
    {"正在安装 %1…（课程表等你的文件不会被替换）", "正在安裝 %1…（時間表等你的檔案不會被替換）", "正在安裝 %1…（課表等你的檔案不會被取代）", "Installing %1… (your timetable and other files are kept)"},
    {"已更新到 %1，正在重新启动…", "已更新至 %1，正在重新啟動…", "已更新至 %1，正在重新啟動…", "Updated to %1, restarting…"},
    {"更新完成，正在重新启动", "更新完成，正在重新啟動", "更新完成，正在重新啟動", "Update installed, restarting"},
    {"更新失败", "更新失敗", "更新失敗", "Update failed"},
    {"完成", "完成", "完成", "Done"},
    {"重试", "重試", "重試", "Retry"},
    {"仓库里还没有发布任何版本", "儲存庫內還沒有發佈任何版本", "儲存庫中尚未發布任何版本", "No release has been published yet"},
    {"GitHub 暂时拒绝了请求（访问太频繁），请稍后再试", "GitHub 暫時拒絕了請求（存取太頻繁），請稍後再試", "GitHub 暫時拒絕了請求（存取太頻繁），請稍後再試", "GitHub refused the request for now (rate limit). Please try again later"},
    {"连不上 GitHub：%1", "連接不到 GitHub：%1", "無法連線至 GitHub：%1", "Can't reach GitHub: %1"},
    {"GitHub 返回的版本信息无法识别", "無法識別 GitHub 傳回的版本資訊", "無法辨識 GitHub 傳回的版本資訊", "GitHub returned version information that couldn't be read"},
    {"新版本 %1 的安装包还没有上传完成，请稍后再试", "新版本 %1 的安裝套件還未上載完成，請稍後再試", "新版本 %1 的安裝套件尚未上傳完成，請稍後再試", "The package for version %1 isn't uploaded yet. Please try again later"},
    {"无法写入临时文件：%1", "無法寫入暫存檔案：%1", "無法寫入暫存檔案：%1", "Can't write the temporary file: %1"},
    {"下载失败：%1", "下載失敗：%1", "下載失敗：%1", "Download failed: %1"},
    {"下载的文件不完整，请重试", "下載的檔案不完整，請重試", "下載的檔案不完整，請重試", "The download is incomplete. Please retry"},
    {"下载的文件校验不通过，请重试", "下載的檔案校驗不通過，請重試", "下載的檔案驗證失敗，請重試", "The download failed its checksum. Please retry"},
    {"安装包无法打开（可能已损坏）", "無法開啟安裝套件（可能已損壞）", "無法開啟安裝套件（可能已損毀）", "The package can't be opened (it may be damaged)"},
    {"安装包里没有 SchoolClock.exe", "安裝套件內沒有 SchoolClock.exe", "安裝套件中沒有 SchoolClock.exe", "SchoolClock.exe is missing from the package"},
    {"安装包里的 %1 读取失败（可能已损坏）", "讀取安裝套件內的 %1 失敗（可能已損壞）", "讀取安裝套件中的 %1 失敗（可能已損毀）", "Couldn't read %1 from the package (it may be damaged)"},
    {"程序文件夹没有写入权限：%1", "程式資料夾沒有寫入權限：%1", "程式資料夾沒有寫入權限：%1", "No permission to write to the app folder: %1"},
    {"无法替换 %1（文件被占用？）", "無法替換 %1（檔案被佔用？）", "無法取代 %1（檔案正在使用中？）", "Can't replace %1 (is the file in use?)"},
    {"写入 %1 失败", "寫入 %1 失敗", "寫入 %1 失敗", "Couldn't write %1"},
    {"新版本已装好，但没能自动重新启动，请手动重新打开时钟", "新版本已安裝，但未能自動重新啟動，請手動重新開啟時鐘", "新版本已安裝，但無法自動重新啟動，請手動重新開啟時鐘", "The update is installed but the clock couldn't restart itself. Please open it again"},
    {"版本信息与致谢", "版本資訊與鳴謝", "版本資訊與致謝", "Version and credits"},
    {"液态玻璃风格的课堂桌面时钟", "液態玻璃風格的課室桌面時鐘", "液態玻璃風格的教室桌面時鐘", "A liquid-glass desktop clock for classrooms"},
    {"版本 %1 · %2 构建", "版本 %1 · %2 建置", "版本 %1 · %2 建置", "Version %1 · built %2"},
    {"为教室设计的桌面时钟：大字时间、课程状态与倒计时、日期、农历和天气一目了然。"
     "液态玻璃、高对比度等显示方式会随身后的桌面自动调整，任何背景上都清楚易读；"
     "置顶、不挡点击，拖动时钟旁的按钮即可移动。",
     "為課室設計的桌面時鐘：大字時間、課堂狀態與倒數、日期、農曆和天氣一目了然。"
     "液態玻璃、高對比度等顯示方式會隨後方的桌面自動調整，任何背景上都清楚易讀；"
     "置頂、不擋點擊，拖動時鐘旁的按鈕即可移動。",
     "為教室設計的桌面時鐘：大字時間、課程狀態與倒數計時、日期、農曆和天氣一目了然。"
     "液態玻璃、高對比等顯示方式會隨後方的桌面自動調整，任何背景上都清楚易讀；"
     "置頂、不擋點按，拖曳時鐘旁的按鈕即可移動。",
     "A desktop clock made for classrooms: big time digits, class status and countdowns, the date, lunar date and "
     "weather at a glance. Liquid Glass and high-contrast styles adapt to whatever is behind them, so it stays readable "
     "on any background. It stays on top without blocking clicks; drag the button beside it to move it."},
    {"程序", "程式", "程式", "App"},
    {"致谢", "鳴謝", "致謝", "Credits"},
    {"界面框架（LGPL v3）", "介面框架（LGPL v3）", "介面框架（LGPL v3）", "UI framework (LGPL v3)"},
    {"农历、节气与节日（MIT 许可）", "農曆、節氣與節日（MIT 授權）", "農曆、節氣與節日（MIT 授權）",
     "Lunar calendar, solar terms and festivals (MIT license)"},
    {"中国城市的天气数据（weather.cma.cn）", "中國城市的天氣資料（weather.cma.cn）", "中國城市的天氣資料（weather.cma.cn）",
     "Weather for places in China (weather.cma.cn)"},
    {"其他地区的天气数据与城市搜索（open-meteo.com）", "其他地區的天氣資料與城市搜尋（open-meteo.com）",
     "其他地區的天氣資料與城市搜尋（open-meteo.com）", "Weather and city search elsewhere (open-meteo.com)"},
    {"天气“自动定位”使用的网络位置", "天氣「自動定位」使用的網絡位置", "天氣「自動定位」使用的網路位置",
     "Network location used by automatic weather location"},
};

// 节气 / 节日（tyme 的简体名）：繁体名 + 英文名
struct LunarEntry
{
    const char *hans;
    const char *hant;
    const char *en;
};
const LunarEntry kLunar[] = {
    {"冬至", "冬至", "Winter Solstice"},      {"小寒", "小寒", "Minor Cold"},          {"大寒", "大寒", "Major Cold"},
    {"立春", "立春", "Start of Spring"},      {"雨水", "雨水", "Rain Water"},          {"惊蛰", "驚蟄", "Awakening of Insects"},
    {"春分", "春分", "Spring Equinox"},       {"清明", "清明", "Pure Brightness"},     {"谷雨", "穀雨", "Grain Rain"},
    {"立夏", "立夏", "Start of Summer"},      {"小满", "小滿", "Grain Buds"},          {"芒种", "芒種", "Grain in Ear"},
    {"夏至", "夏至", "Summer Solstice"},      {"小暑", "小暑", "Minor Heat"},          {"大暑", "大暑", "Major Heat"},
    {"立秋", "立秋", "Start of Autumn"},      {"处暑", "處暑", "End of Heat"},         {"白露", "白露", "White Dew"},
    {"秋分", "秋分", "Autumn Equinox"},       {"寒露", "寒露", "Cold Dew"},            {"霜降", "霜降", "Frost's Descent"},
    {"立冬", "立冬", "Start of Winter"},      {"小雪", "小雪", "Minor Snow"},          {"大雪", "大雪", "Major Snow"},
    {"元旦", "元旦", "New Year's Day"},       {"妇女节", "婦女節", "Women's Day"},      {"植树节", "植樹節", "Arbor Day"},
    {"劳动节", "勞動節", "Labour Day"},       {"青年节", "青年節", "Youth Day"},        {"儿童节", "兒童節", "Children's Day"},
    {"建党节", "建黨節", "CPC Founding Day"}, {"建军节", "建軍節", "Army Day"},         {"教师节", "教師節", "Teachers' Day"},
    {"国庆节", "國慶節", "National Day"},     {"春节", "春節", "Spring Festival"},      {"元宵节", "元宵節", "Lantern Festival"},
    {"龙头节", "龍頭節", "Dragon Head Day"},  {"上巳节", "上巳節", "Shangsi Festival"}, {"清明节", "清明節", "Qingming Festival"},
    {"端午节", "端午節", "Dragon Boat Festival"}, {"七夕节", "七夕節", "Qixi Festival"}, {"中元节", "中元節", "Ghost Festival"},
    {"中秋节", "中秋節", "Mid-Autumn Festival"}, {"重阳节", "重陽節", "Double Ninth Festival"},
    {"冬至节", "冬至節", "Winter Solstice"},  {"腊八节", "臘八節", "Laba Festival"},    {"除夕", "除夕", "New Year's Eve"},
};

// 时区英文显示名（Windows 同款写法），按 IANA id 对应 AppSettings::timeZoneTable()
const char *const kTimeZonesEn[][2] = {
    {"Etc/GMT+12", "(UTC-12:00) International Date Line West"},
    {"Etc/GMT+11", "(UTC-11:00) Coordinated Universal Time-11"},
    {"America/Adak", "(UTC-10:00) Aleutian Islands"},
    {"Pacific/Honolulu", "(UTC-10:00) Hawaii"},
    {"Pacific/Marquesas", "(UTC-09:30) Marquesas Islands"},
    {"America/Anchorage", "(UTC-09:00) Alaska"},
    {"Etc/GMT+9", "(UTC-09:00) Coordinated Universal Time-09"},
    {"America/Vancouver", "(UTC-07:00) Pacific Time (British Columbia)"},
    {"America/Los_Angeles", "(UTC-08:00) Pacific Time (US & Canada)"},
    {"America/Tijuana", "(UTC-08:00) Baja California"},
    {"Etc/GMT+8", "(UTC-08:00) Coordinated Universal Time-08"},
    {"America/Edmonton", "(UTC-06:00) Mountain Time (Alberta)"},
    {"America/Mazatlan", "(UTC-07:00) La Paz, Mazatlan"},
    {"America/Denver", "(UTC-07:00) Mountain Time (US & Canada)"},
    {"America/Phoenix", "(UTC-07:00) Arizona"},
    {"America/Whitehorse", "(UTC-07:00) Yukon"},
    {"America/Winnipeg", "(UTC-05:00) Manitoba"},
    {"Pacific/Easter", "(UTC-06:00) Easter Island"},
    {"America/Mexico_City", "(UTC-06:00) Guadalajara, Mexico City, Monterrey"},
    {"America/Regina", "(UTC-06:00) Saskatchewan"},
    {"America/Chicago", "(UTC-06:00) Central Time (US & Canada)"},
    {"America/Guatemala", "(UTC-06:00) Central America"},
    {"America/Bogota", "(UTC-05:00) Bogota, Lima, Quito, Rio Branco"},
    {"America/New_York", "(UTC-05:00) Eastern Time (US & Canada)"},
    {"America/Havana", "(UTC-05:00) Havana"},
    {"America/Port-au-Prince", "(UTC-05:00) Haiti"},
    {"America/Cancun", "(UTC-05:00) Chetumal"},
    {"America/Grand_Turk", "(UTC-05:00) Turks and Caicos"},
    {"America/Indiana/Indianapolis", "(UTC-05:00) Indiana (East)"},
    {"America/Halifax", "(UTC-04:00) Atlantic Time (Canada)"},
    {"America/Caracas", "(UTC-04:00) Caracas"},
    {"America/Cuiaba", "(UTC-04:00) Cuiaba"},
    {"America/La_Paz", "(UTC-04:00) Georgetown, La Paz, Manaus, San Juan"},
    {"America/Santiago", "(UTC-04:00) Santiago"},
    {"America/St_Johns", "(UTC-03:30) Newfoundland"},
    {"America/Araguaina", "(UTC-03:00) Araguaina"},
    {"America/Sao_Paulo", "(UTC-03:00) Brasilia"},
    {"America/Argentina/Buenos_Aires", "(UTC-03:00) City of Buenos Aires"},
    {"America/Cayenne", "(UTC-03:00) Cayenne, Fortaleza"},
    {"America/Montevideo", "(UTC-03:00) Montevideo"},
    {"America/Punta_Arenas", "(UTC-03:00) Punta Arenas"},
    {"America/El_Salvador", "(UTC-03:00) Salvador"},
    {"America/Miquelon", "(UTC-03:00) Saint Pierre and Miquelon"},
    {"America/Asuncion", "(UTC-03:00) Asuncion"},
    {"America/Godthab", "(UTC-02:00) Greenland"},
    {"Etc/GMT+2", "(UTC-02:00) Coordinated Universal Time-02"},
    {"Atlantic/Cape_Verde", "(UTC-01:00) Cabo Verde Is."},
    {"Atlantic/Azores", "(UTC-01:00) Azores"},
    {"Etc/UTC", "(UTC) Coordinated Universal Time"},
    {"Europe/London", "(UTC+00:00) Dublin, Edinburgh, Lisbon, London"},
    {"Africa/Casablanca", "(UTC+00:00) Casablanca"},
    {"Atlantic/Reykjavik", "(UTC+00:00) Monrovia, Reykjavik"},
    {"Africa/Sao_Tome", "(UTC+00:00) Sao Tome"},
    {"Europe/Berlin", "(UTC+01:00) Amsterdam, Berlin, Bern, Rome, Stockholm, Vienna"},
    {"Europe/Prague", "(UTC+01:00) Belgrade, Bratislava, Budapest, Ljubljana, Prague"},
    {"Europe/Paris", "(UTC+01:00) Brussels, Copenhagen, Madrid, Paris"},
    {"Europe/Warsaw", "(UTC+01:00) Sarajevo, Skopje, Warsaw, Zagreb"},
    {"Africa/Lagos", "(UTC+01:00) West Central Africa"},
    {"Asia/Beirut", "(UTC+02:00) Beirut"},
    {"Africa/Tripoli", "(UTC+02:00) Tripoli"},
    {"Africa/Johannesburg", "(UTC+02:00) Harare, Pretoria"},
    {"Europe/Kiev", "(UTC+02:00) Helsinki, Kyiv, Riga, Sofia, Tallinn, Vilnius"},
    {"Europe/Chisinau", "(UTC+02:00) Chisinau"},
    {"Europe/Kaliningrad", "(UTC+02:00) Kaliningrad"},
    {"Asia/Hebron", "(UTC+02:00) Gaza, Hebron"},
    {"Africa/Khartoum", "(UTC+02:00) Khartoum"},
    {"Africa/Cairo", "(UTC+02:00) Cairo"},
    {"Africa/Windhoek", "(UTC+02:00) Windhoek"},
    {"Europe/Athens", "(UTC+02:00) Athens, Bucharest"},
    {"Asia/Jerusalem", "(UTC+02:00) Jerusalem"},
    {"Africa/Juba", "(UTC+02:00) Juba"},
    {"Asia/Amman", "(UTC+03:00) Amman"},
    {"Asia/Baghdad", "(UTC+03:00) Baghdad"},
    {"Asia/Damascus", "(UTC+03:00) Damascus"},
    {"Europe/Volgograd", "(UTC+03:00) Volgograd"},
    {"Asia/Riyadh", "(UTC+03:00) Kuwait, Riyadh"},
    {"Europe/Minsk", "(UTC+03:00) Minsk"},
    {"Europe/Moscow", "(UTC+03:00) Moscow, St. Petersburg"},
    {"Africa/Nairobi", "(UTC+03:00) Nairobi"},
    {"Europe/Istanbul", "(UTC+03:00) Istanbul"},
    {"Asia/Tehran", "(UTC+03:30) Tehran"},
    {"Asia/Dubai", "(UTC+04:00) Abu Dhabi, Muscat"},
    {"Europe/Astrakhan", "(UTC+04:00) Astrakhan, Ulyanovsk"},
    {"Asia/Yerevan", "(UTC+04:00) Yerevan"},
    {"Asia/Baku", "(UTC+04:00) Baku"},
    {"Asia/Tbilisi", "(UTC+04:00) Tbilisi"},
    {"Indian/Mauritius", "(UTC+04:00) Port Louis"},
    {"Europe/Saratov", "(UTC+04:00) Saratov"},
    {"Europe/Samara", "(UTC+04:00) Izhevsk, Samara"},
    {"Asia/Kabul", "(UTC+04:30) Kabul"},
    {"Asia/Tashkent", "(UTC+05:00) Ashgabat, Tashkent"},
    {"Asia/Almaty", "(UTC+05:00) Astana"},
    {"Asia/Yekaterinburg", "(UTC+05:00) Ekaterinburg"},
    {"Asia/Karachi", "(UTC+05:00) Islamabad, Karachi"},
    {"Asia/Kolkata", "(UTC+05:30) Chennai, Kolkata, Mumbai, New Delhi"},
    {"Asia/Colombo", "(UTC+05:30) Sri Jayawardenepura"},
    {"Asia/Kathmandu", "(UTC+05:45) Kathmandu"},
    {"Asia/Bishkek", "(UTC+06:00) Bishkek"},
    {"Asia/Dhaka", "(UTC+06:00) Dhaka"},
    {"Asia/Omsk", "(UTC+06:00) Omsk"},
    {"Asia/Yangon", "(UTC+06:30) Yangon (Rangoon)"},
    {"Asia/Barnaul", "(UTC+07:00) Barnaul, Gorno-Altaysk"},
    {"Asia/Hovd", "(UTC+07:00) Hovd"},
    {"Asia/Krasnoyarsk", "(UTC+07:00) Krasnoyarsk"},
    {"Asia/Bangkok", "(UTC+07:00) Bangkok, Hanoi, Jakarta"},
    {"Asia/Tomsk", "(UTC+07:00) Tomsk"},
    {"Asia/Novosibirsk", "(UTC+07:00) Novosibirsk"},
    {"Asia/Shanghai", "(UTC+08:00) Beijing, Chongqing, Hong Kong SAR, Urumqi"},
    {"Asia/Singapore", "(UTC+08:00) Kuala Lumpur, Singapore"},
    {"Australia/Perth", "(UTC+08:00) Perth"},
    {"Asia/Taipei", "(UTC+08:00) Taipei"},
    {"Asia/Ulaanbaatar", "(UTC+08:00) Ulaanbaatar"},
    {"Asia/Irkutsk", "(UTC+08:00) Irkutsk"},
    {"Australia/Eucla", "(UTC+08:45) Eucla"},
    {"Asia/Chita", "(UTC+09:00) Chita"},
    {"Asia/Tokyo", "(UTC+09:00) Osaka, Sapporo, Tokyo"},
    {"Asia/Pyongyang", "(UTC+09:00) Pyongyang"},
    {"Asia/Seoul", "(UTC+09:00) Seoul"},
    {"Asia/Yakutsk", "(UTC+09:00) Yakutsk"},
    {"Australia/Adelaide", "(UTC+09:30) Adelaide"},
    {"Australia/Darwin", "(UTC+09:30) Darwin"},
    {"Australia/Brisbane", "(UTC+10:00) Brisbane"},
    {"Asia/Vladivostok", "(UTC+10:00) Vladivostok"},
    {"Pacific/Port_Moresby", "(UTC+10:00) Guam, Port Moresby"},
    {"Australia/Hobart", "(UTC+10:00) Hobart"},
    {"Australia/Sydney", "(UTC+10:00) Canberra, Melbourne, Sydney"},
    {"Australia/Lord_Howe", "(UTC+10:30) Lord Howe Island"},
    {"Pacific/Bougainville", "(UTC+11:00) Bougainville Island"},
    {"Asia/Magadan", "(UTC+11:00) Magadan"},
    {"Pacific/Norfolk", "(UTC+11:00) Norfolk Island"},
    {"Asia/Srednekolymsk", "(UTC+11:00) Chokurdakh"},
    {"Asia/Sakhalin", "(UTC+11:00) Sakhalin"},
    {"Pacific/Guadalcanal", "(UTC+11:00) Solomon Is., New Caledonia"},
    {"Asia/Kamchatka", "(UTC+12:00) Anadyr, Petropavlovsk-Kamchatsky"},
    {"Pacific/Auckland", "(UTC+12:00) Auckland, Wellington"},
    {"Pacific/Fiji", "(UTC+12:00) Fiji"},
    {"Etc/GMT-12", "(UTC+12:00) Coordinated Universal Time+12"},
    {"Pacific/Chatham", "(UTC+12:45) Chatham Islands"},
    {"Pacific/Tongatapu", "(UTC+13:00) Nuku'alofa"},
    {"Pacific/Apia", "(UTC+13:00) Samoa"},
    {"Etc/GMT-13", "(UTC+13:00) Coordinated Universal Time+13"},
    {"Pacific/Kiritimati", "(UTC+14:00) Kiritimati Island"},
};

const QHash<QString, int> &index()
{
    static const QHash<QString, int> idx = [] {
        QHash<QString, int> h;
        for (int i = 0; i < int(sizeof(kTable) / sizeof(kTable[0])); ++i)
            h.insert(QString::fromUtf8(kTable[i].hans), i);
        return h;
    }();
    return idx;
}

I18n::Lang &currentRef()
{
    static I18n::Lang lang = I18n::fromCode(AppSettings::language());
    return lang;
}

QString pick(const Entry &e, I18n::Lang lang)
{
    switch (lang) {
    case I18n::Lang::ZhHK:
        return QString::fromUtf8(e.hk);
    case I18n::Lang::ZhTW:
        return QString::fromUtf8(e.tw);
    case I18n::Lang::En:
        return QString::fromUtf8(e.en);
    default:
        return QString::fromUtf8(e.hans);
    }
}

} // namespace

namespace I18n {

Lang current()
{
    return currentRef();
}

void setCurrent(Lang lang)
{
    currentRef() = lang;
}

Lang fromCode(const QString &code)
{
    if (code == QLatin1String("zh-HK"))
        return Lang::ZhHK;
    if (code == QLatin1String("zh-TW"))
        return Lang::ZhTW;
    if (code == QLatin1String("en"))
        return Lang::En;
    return Lang::ZhHans;
}

QString code(Lang lang)
{
    switch (lang) {
    case Lang::ZhHK:
        return QStringLiteral("zh-HK");
    case Lang::ZhTW:
        return QStringLiteral("zh-TW");
    case Lang::En:
        return QStringLiteral("en");
    default:
        return QStringLiteral("zh-Hans");
    }
}

QString nativeName(Lang lang)
{
    switch (lang) {
    case Lang::ZhHK:
        return QStringLiteral("繁體中文（中國香港特別行政區）");
    case Lang::ZhTW:
        return QStringLiteral("繁體中文（台灣）");
    case Lang::En:
        return QStringLiteral("English");
    default:
        return QStringLiteral("简体中文");
    }
}

bool isEnglish()
{
    return current() == Lang::En;
}

bool isTraditional()
{
    return current() == Lang::ZhHK || current() == Lang::ZhTW;
}

bool hasEntry(const QString &zhHans)
{
    return index().contains(zhHans);
}

QString text(const QString &zhHans)
{
    const Lang lang = current();
    if (lang == Lang::ZhHans)
        return zhHans;
    const auto it = index().constFind(zhHans);
    if (it == index().constEnd())
        return lang == Lang::En ? zhHans : toTraditional(zhHans);
    QString t = pick(kTable[it.value()], lang);
    const int bar = t.indexOf(u'|');
    return bar >= 0 ? t.mid(bar + 1) : t; // 没指定个数时取复数形式
}

QString textN(const QString &zhHans, int n)
{
    const Lang lang = current();
    if (lang == Lang::ZhHans)
        return zhHans;
    const auto it = index().constFind(zhHans);
    if (it == index().constEnd())
        return lang == Lang::En ? zhHans : toTraditional(zhHans);
    const QString t = pick(kTable[it.value()], lang);
    const int bar = t.indexOf(u'|');
    if (bar < 0)
        return t;
    return n == 1 ? t.left(bar) : t.mid(bar + 1);
}

QString toTraditional(const QString &s)
{
#ifdef Q_OS_WIN
    if (s.isEmpty())
        return s;
    const auto src = reinterpret_cast<LPCWSTR>(s.utf16());
    const int n = LCMapStringEx(L"zh-CN", LCMAP_TRADITIONAL_CHINESE, src, int(s.size()), nullptr, 0, nullptr, nullptr, 0);
    if (n > 0) {
        QString out(n, Qt::Uninitialized);
        if (LCMapStringEx(L"zh-CN", LCMAP_TRADITIONAL_CHINESE, src, int(s.size()), reinterpret_cast<LPWSTR>(out.data()), n,
                          nullptr, nullptr, 0)
            > 0)
            return out;
    }
#endif
    return s;
}

QString weekdayLong(int d)
{
    d = ((d % 7) + 7) % 7;
    if (isEnglish())
        return QLocale(QLocale::English).dayName(d + 1, QLocale::LongFormat);
    static const char *const names[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"};
    return QString::fromUtf8(names[d]); // 繁简同字
}

QString weekdayShort(int d)
{
    d = ((d % 7) + 7) % 7;
    if (isEnglish())
        return QLocale(QLocale::English).dayName(d + 1, QLocale::ShortFormat);
    static const char *const hans[] = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"};
    static const char *const hant[] = {"週一", "週二", "週三", "週四", "週五", "週六", "週日"};
    return QString::fromUtf8(isTraditional() ? hant[d] : hans[d]);
}

QString monthLong(int m)
{
    if (isEnglish())
        return QLocale(QLocale::English).monthName(m, QLocale::LongFormat);
    static const char *const names[] = {"一月", "二月", "三月", "四月", "五月", "六月",
                                        "七月", "八月", "九月", "十月", "十一月", "十二月"};
    return QString::fromUtf8(names[std::clamp(m, 1, 12) - 1]);
}

QString monthShort(int m)
{
    if (isEnglish())
        return QLocale(QLocale::English).monthName(m, QLocale::ShortFormat);
    return QStringLiteral("%1月").arg(m);
}

QString lunarName(const QString &zhHans)
{
    const Lang lang = current();
    if (lang == Lang::ZhHans || zhHans.isEmpty())
        return zhHans;
    for (const LunarEntry &e : kLunar) {
        if (zhHans == QString::fromUtf8(e.hans))
            return QString::fromUtf8(lang == Lang::En ? e.en : e.hant);
    }
    if (lang == Lang::En)
        return QString(); // 农历月 / 日没有通行的英文叫法：由调用方改用数字
    // 农历月日名只有这两个字繁简不同
    QString s = zhHans;
    s.replace(QStringLiteral("腊"), QStringLiteral("臘"));
    s.replace(QStringLiteral("闰"), QStringLiteral("閏"));
    return s;
}

QString timeZoneName(const QString &zhHansDisplay, const QString &iana)
{
    const Lang lang = current();
    if (lang == Lang::ZhHans)
        return zhHansDisplay;
    if (lang == Lang::En) {
        for (const auto &e : kTimeZonesEn) {
            if (iana == QLatin1String(e[0]))
                return QString::fromUtf8(e[1]);
        }
        return zhHansDisplay;
    }
    return toTraditional(zhHansDisplay);
}

} // namespace I18n
