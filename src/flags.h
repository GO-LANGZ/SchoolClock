#ifndef FLAGS_H
#define FLAGS_H

#include <QIcon>
#include <QSize>

namespace I18n {
enum class Lang;
}

// ─────────────────────────────────────────────────────────────────────────────
// 语言下拉里每种语言前的旗帜：简体中文 = 中华人民共和国国旗、繁體中文（中國香港特別行政區）
// = 香港特别行政区区旗、繁體中文（台灣）= 台湾使用的旗帜、English = 英国国旗。
//
// 旗面是内嵌的 SVG（assets/flags，几何取自维基共享资源的公有领域文件 / 官方构图），
// 按实际物理像素矢量渲染（任意缩放都清晰），裁成圆角小旗并加一圈细描边——白色较多的
// 旗面放在浅色玻璃上也看得出边界。Windows 的表情字体没有国旗，所以不用 emoji
// ─────────────────────────────────────────────────────────────────────────────
namespace Flags {

QSize badgeSize(); // 3:2 圆角小旗的逻辑尺寸（21×14）
QIcon forLanguage(I18n::Lang lang);

} // namespace Flags

#endif // FLAGS_H
