#ifndef CLOCK_GLYPHS_H
#define CLOCK_GLYPHS_H

#include <QFont>
#include <QLabel>
#include <QString>
#include <QTimer>

#include <utility>
#include <vector>

#include "appsettings.h"
#include "liquid_lens.h"

// ═════════════════════════════════════════════════════════════════════════════
// 时钟时间行的排布与跳秒动画（与 SchoolClock 解耦，便于离屏自检）
//
//  · 等距：每个数字占同样宽的格子（格子宽 = 0~9 中最宽的字宽）——任何字体都能等距排布，
//    数字变化时整行宽度不变、不晃动（Segoe UI Black 的数字本身并不等宽）。冒号不占数字格：
//    只占自身字宽，并收紧到与数字之间同样的留白——两侧不再空出半个数字宽
//  · 跳秒只动变了的字：11:40:00 → 11:40:01 只有最后一个 0→1 在渐变 / 液态形变，
//    其余字逐像素保持原样
// ═════════════════════════════════════════════════════════════════════════════
namespace ClockGlyphs {

using Cells = std::vector<std::pair<int, int>>; // 每个字符的横向范围 [x0, x1)（像素）

// 等距数字格宽：0~9 中最宽的字宽
qreal monoCellWidth(const QFont &font);
// 等距排布里某个字符的格宽：数字 = monoCellWidth；冒号等其他字符 = 自身字宽，
// 但不超过“字面宽 + 两侧各一份数字的平均留白”（雅黑这类冒号自带宽留白的字体也收紧）
qreal monoCharWidth(const QFont &font, QChar c);
// 等距排布：每个字符格子的左缘（相对行首）与宽度
void monoLayout(const QFont &font, const QString &text, std::vector<qreal> *lefts, std::vector<qreal> *widths);

// 一行文字的排布宽度（等距 = 各字符格宽之和；否则 = 自然字宽）
qreal layoutWidth(const QFont &font, const QString &text, bool monospace);

// 每个字符在宽 w 的区域里的矩形横向范围（按对齐方式定起点；不缩字）
Cells layoutCells(const QFont &font, const QString &text, qreal w, Qt::Alignment align, bool monospace,
                  qreal *x0Out = nullptr);

// 按 label 同样的对齐方式把文字画进 w×h，返回覆盖率场（0~1，行优先）。
// pixelFont 放不下时逐像素缩小（与反色 / 玻璃合成同一规则）；cells 返回每个字符的横向范围
std::vector<float> coverField(const QString &text, QFont pixelFont, int w, int h, Qt::Alignment align,
                              bool monospace, Cells *cells = nullptr);

// 跳秒的液态形变（玻璃主题）：只在“变了的字”所在的列里做
struct Morph
{
    std::vector<float> prev;     // 上一秒的覆盖率场
    std::vector<float> blurPrev; // 只含变化字的模糊场（黏稠插值用）
    std::vector<float> blurCur;
    std::vector<float> weight;   // 每列的形变权重：变化字 = 1，向两侧羽化到 0；不变的字 = 0
    int w = 0;
    int h = 0;
    bool active() const { return !prev.empty(); }
};

// 开始一次形变。字数相同且不变的字位置也没变（等距排布时恒成立）→ 只形变变化的字；
// 否则（非等距字体换字让整行挪了位置）整行一起形变。返回 false = 没有字变化
bool beginMorph(Morph &m, const std::vector<float> &prev, const std::vector<float> &cur, int w, int h,
                const QString &oldText, const QString &newText, const Cells &oldCells, const Cells &newCells,
                double blurSigmaPx);

// t∈[0,1)：field 先置为 cur 的拷贝，再叠加形变（权重为 0 的列保持 cur 原值，一个像素都不动）
void applyMorph(const Morph &m, const std::vector<float> &cur, std::vector<float> &field, double t);

// 液态玻璃时间数字的光学参数：按“液态玻璃”页的设置缩放（全部 100% = 缺省观感）。
// px = 字号（逻辑像素）；lightBg = 身后偏亮。磨砂在“清透”与“磨砂”两种观感之间连续过渡，
// 超过 100% 雾更浓。时钟与设置页的预览共用，两边永远一致
LiquidLens::FieldStyle glassTimeStyle(const AppSettings::GlassParams &params, double px, bool lightBg);
// 透过数字看到的身后先模糊的半径（物理像素；0 = 不模糊）
int glassFrostRadius(const AppSettings::GlassParams &params, double dpr);

} // namespace ClockGlyphs

// 时间行 label：文字模式（黑白主题）下按等距格子自绘，并让变了的字单独渐变（约 0.24 秒），
// 不变的字纹丝不动。显示 pixmap（高对比度 / 液态玻璃主题）时与普通 QLabel 完全一样
class ClockTimeLabel : public QLabel
{
public:
    explicit ClockTimeLabel(QWidget *parent = nullptr);
    void setMonospace(bool on);
    bool monospace() const { return m_mono; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    bool m_mono = true;
    QString m_shown; // 上次画出的文字
    QString m_from;  // 正在淡出的旧文字（空 = 无渐变）
    qint64 m_fadeStart = 0;
    QTimer m_fadeTimer;
};

#endif // CLOCK_GLYPHS_H
