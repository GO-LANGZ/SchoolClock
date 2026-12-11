#ifndef I18N_H
#define I18N_H

#include <QString>

// ═════════════════════════════════════════════════════════════════════════════
// 多语言：简体中文 / 繁體中文（中國香港特別行政區）/ 繁體中文（台灣）/ English
//
// 界面文字一律以简体中文原文为键（TR("…")），译文在 i18n.cpp 的表里——港、台用各自的
// 习惯用语（時間表 / 課表、實時 / 即時……），不是逐字转换。表外的动态文字（农历、节气、
// 时区名）另有专门的函数。语言随时可切换：设置窗口当场重建、时钟立即刷新
// ═════════════════════════════════════════════════════════════════════════════
namespace I18n {

enum class Lang { ZhHans = 0, ZhHK = 1, ZhTW = 2, En = 3 };

Lang current();
void setCurrent(Lang lang); // 只改运行时状态；持久化见 AppSettings::setLanguage
Lang fromCode(const QString &code); // "zh-Hans" / "zh-HK" / "zh-TW" / "en"
QString code(Lang lang);
QString nativeName(Lang lang); // 语言下拉里的名字（用该语言自己写）
bool isEnglish();
bool isTraditional();

// 以简体中文原文为键取当前语言的译文（表外：繁体走系统简繁转换，英文原样返回）
QString text(const QString &zhHans);
// 带单复数：英文译文写成“单数|复数”，按 n 选；返回的仍是带 %1 的模板
QString textN(const QString &zhHans, int n);
// 简体 → 繁体（系统 LCMapStringEx 逐字转换；用于时区名等表外文字）
QString toTraditional(const QString &s);

// 星期（0=周一）：长 = 星期一 / Monday；短 = 周一 / 週一 / Mon
QString weekdayLong(int d);
QString weekdayShort(int d);
// 月份（1~12）：长 = 十二月 / December；短 = 12月 / Dec
QString monthLong(int m);
QString monthShort(int m);

// tyme 给的农历 / 节气 / 节日名（简体）→ 当前语言。英文：节气、节日有英文名，农历日期返回空
QString lunarName(const QString &zhHans);

// 时区下拉的显示名（存储仍用简体显示名作键）
QString timeZoneName(const QString &zhHansDisplay, const QString &iana);

// 自检用：表里有没有这一条
bool hasEntry(const QString &zhHans);

} // namespace I18n

// 界面文字：TR("简体原文")
#define TR(s) I18n::text(QStringLiteral(s))

#endif // I18N_H
