#ifndef GLASS_BACKDROP_H
#define GLASS_BACKDROP_H

#include <QColor>
#include <QImage>
#include <QList>
#include <QRect>

#include "live_capture.h"

class QWidget;

// 玻璃的“身后世界”：一帧磨砂好的画面，覆盖虚拟桌面上一块物理像素区域。
// 来源二选一：
//   · setFrame()  —— LiveCapture 的实时帧（屏幕一变就更新），或父玻璃窗合成给弹层的帧
//   · capture()   —— 单次 GDI 抓取（抓取期间把 exclude 里的窗口临时设为对捕获不可见）
// 一律用物理像素的虚拟桌面坐标（GetWindowRect 口径），不经 Qt 的逻辑/物理换算
class GlassBackdrop
{
public:
    bool capture(const QRect &regionPhys, const QList<QWidget *> &exclude, double frostSigmaPhys);
    void setFrame(const LiveCapture::Frame &frame);
    void clear() { m_frame = LiveCapture::Frame(); }

    bool isValid() const { return !m_frame.isNull(); }
    const LiveCapture::Frame &frame() const { return m_frame; }
    const QImage &frost() const { return m_frame.frost; }
    const QImage &small() const { return m_frame.small; }
    QRect regionPhys() const { return m_frame.regionPhys; }
    double scale() const { return m_frame.scale; }
    QColor meanColor() const { return m_mean; }

    // 物理区域下方的亮度均值 / 标准差（0~255）
    void lumaStats(const QRect &regionPhys, double &mean, double &stddev) const;

    // 顶层窗口在虚拟桌面中的物理矩形（GetWindowRect；离屏平台退回逻辑坐标 × DPR）
    static QRect windowRectPhys(const QWidget *window);
    // 把顶层窗口设为对捕获不可见 / 恢复（屏幕上照常显示）。成功返回 true
    static bool setExcludedFromCapture(QWidget *window, bool exclude);

#ifdef GLASS_TEST_HOOKS
    // 仅预览/自检工程编译：用给定图片冒充“屏幕”（regionPhys = 图片覆盖的物理区域）
    static void setTestBackdrop(const QImage &screenImage, const QRect &regionPhys);
    static bool hasTestBackdrop();
#endif

    // 公共图像工具：三次盒式模糊 ≈ 高斯（逐通道，预乘/非预乘均可）
    static void boxBlur(QImage &img, int radius, int passes = 3);
    // 饱和度提升（k>1 更鲜艳），玻璃“透出来的颜色更水润”
    static void vibrance(QImage &img, double k);

private:
    LiveCapture::Frame m_frame;
    QColor m_mean = QColor(128, 128, 128);
};

#endif // GLASS_BACKDROP_H
