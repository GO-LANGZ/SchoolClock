#ifndef GLASS_MENU_H
#define GLASS_MENU_H

#include <QStringList>
#include <QWidget>

#include <functional>

#include "glass_backdrop.h"
#include "glass_widgets.h"
#include "spring.h"

// ═════════════════════════════════════════════════════════════════════════════
// 拖动按钮的右键菜单：液态玻璃弹出菜单（取代系统 QMenu）
//
//  · 一整块磨砂玻璃（身后桌面模糊 + 提饱和，按身后明暗选浅 / 深色），边缘双弧高光 + 柔和投影
//  · 顶部“快速对齐”是一块小屏幕：九个位置一目了然，时钟此刻在哪一格就点亮哪一格，点哪格去哪格
//  · 条目带图标；悬停时一块强调色胶囊滑过去（弹簧跟随，滑得快时略微拉长）；退出是红色
//  · 弹出时从光标那一角果冻般弹开，关闭时轻轻收起后才执行所选的操作；方向键 / 回车 / Esc 可用
// ═════════════════════════════════════════════════════════════════════════════
class GlassMenu : public QWidget
{
    Q_OBJECT

public:
    explicit GlassMenu(QWidget *owner);

    void clear();
    // 九宫格：keys / labels 按行排列（左上、中上、右上、左中……），current = 时钟此刻所在的那一格（可空）
    void setAlignGrid(const QString &title, const QStringList &keys, const QStringList &labels, const QString &current,
                      std::function<void(const QString &)> onPick);
    void addItem(const QString &text, GlassGlyph glyph, bool enabled, bool danger, std::function<void()> action);
    void addSeparator();
    // 在 globalPos（光标）处弹出；不阻塞。选中的操作在菜单收起后执行
    void popup(const QPoint &globalPos);
    bool isOpen() const { return isVisible() && !m_closing; }

    // 自检用
    QRectF panelRect() const;
    QRectF itemRect(int item) const; // 第 item 个条目（不计分隔线）
    QRectF cellRect(int cell) const;
    bool isDark() const { return m_theme.dark; }

signals:
    void closed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    struct Entry
    {
        bool separator = false;
        QString text;
        GlassGlyph glyph;
        bool enabled = true;
        bool danger = false;
        std::function<void()> action;
        QRectF rect; // 窗口坐标
    };

    void layoutEntries();
    int entryAt(const QPointF &pos) const;
    int cellAt(const QPointF &pos) const;
    void setHot(int entry, bool animate = true);
    void setHotCell(int cell);
    void moveHot(int step);
    void dismiss(std::function<void()> then);
    bool tick(double dt);
    void renderGlass();
    QSize panelSize() const;

    QVector<Entry> m_entries;
    QString m_gridTitle;
    QStringList m_keys, m_labels;
    QString m_current;
    std::function<void(const QString &)> m_onPick;
    QRectF m_gridArea;   // 九宫格小屏幕（窗口坐标）
    QRectF m_headerRect; // “快速对齐”标题行

    int m_hot = -1;     // 高亮的条目（m_entries 下标）
    int m_hotCell = -1; // 悬停的九宫格
    int m_pressed = -1;
    Spring m_hotY{760.0, 0.62, 0.0, 0.05};
    Spring m_hotH{620.0, 0.55, 34.0, 0.05};
    Tween m_hotAlpha;
    Spring m_cellPulse{520.0, 0.35, 0.0, 0.002}; // 悬停的格子鼓一下

    Spring m_scale{430.0, 0.40, 1.0, 0.0005};
    Spring m_wobble{560.0, 0.22, 0.0, 0.0005};
    Tween m_opacity;
    QPointF m_anchor; // 弹开 / 收起的锚点（光标那一角，窗口坐标）
    bool m_closing = false;
    std::function<void()> m_after;

    GlassBackdrop m_backdrop;
    GlassTheme m_theme;
    QImage m_glass;  // 面板玻璃（含边缘光，按当前尺寸 / DPR 缓存）
    QImage m_shadow;
    qreal m_shadowPad = 0.0;
    SpringDriver *m_driver = nullptr;
};

#endif // GLASS_MENU_H
