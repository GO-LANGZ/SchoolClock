#ifndef LIVE_CAPTURE_H
#define LIVE_CAPTURE_H

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QRect>

class LiveCaptureWorker;

// ═════════════════════════════════════════════════════════════════════════════
// 实时“身后画面”：让玻璃像真的玻璃一样，后面放视频它就实时映出视频。
//
// 走 DXGI 桌面复制（Desktop Duplication，OBS 同款、GPU 侧），全部在工作线程：
//   系统只在屏幕内容变化时出帧 → 只把玻璃窗身后那一块拷到一张带 mip 的纹理 →
//   GPU 生成 mip（逐级 2×2 盒式降采样）→ 只读回 1/4 分辨率那一层 →
//   与上一帧逐字节比较（没变就什么都不做）→ 模糊 + 提饱和度 → 放大回物理分辨率 →
//   通知主线程。主线程只做“贴图 + 着色”，不抓屏、不缩放。
// 桌面复制不可用（远程桌面、部分虚拟机 / 老显卡）时自动退回 GDI 定时抓取（≈7fps），
// 同样在工作线程。
//
// 前提：玻璃窗自身必须设为“对捕获不可见”（WDA_EXCLUDEFROMCAPTURE），否则会把自己抓进去。
// 同一时刻只服务一个订阅者（最底层的那个玻璃窗；弹层 / 子玻璃窗通过它取身后）。
// ═════════════════════════════════════════════════════════════════════════════
class LiveCapture : public QObject
{
    Q_OBJECT

public:
    struct Frame
    {
        QImage frost;            // 磨砂成品（RGB32），覆盖 regionPhys；frost 像素 / 物理像素 = scale
        QImage small;            // 同一画面的小图（同样已磨砂），亮度统计 / 叠层合成用
        QRect regionPhys;        // 物理像素（虚拟桌面坐标，GetWindowRect 口径）
        double scale = 1.0;
        double smallScale = 0.25; // small 像素 / 物理像素
        quint64 seq = 0;
        bool isNull() const { return frost.isNull(); }
    };

    static LiveCapture *instance();

    // owner 开始订阅（替换掉之前的订阅者）；regionPhys = 身后需要的区域（物理像素），
    // frostSigmaPhys = 磨砂 σ（物理像素）。非 Windows 平台返回 false
    bool start(QObject *owner, const QRect &regionPhys, double frostSigmaPhys);
    void setRegion(QObject *owner, const QRect &regionPhys);
    void stop(QObject *owner);
    QObject *owner() const { return m_owner; }
    Frame latest() const;
    // 当前取帧方式（诊断用）："dda" / "gdi" / ""
    QString mode() const;

    // 单次 GDI 抓取（调用方负责先把自己的窗口设为对捕获不可见）
    static bool captureGdiSmall(const QRect &regionPhys, QImage &small, QRect &coveredPhys);
    // 小图（覆盖 coveredPhys 的那部分）→ 完整帧：越界边缘延展 → 模糊 → 提饱和度 → 放大
    static Frame makeFrame(const QImage &small, const QRect &coveredPhys, const QRect &wantPhys,
                           double frostSigmaPhys);

signals:
    void frameReady();

private:
    friend class LiveCaptureWorker;
    explicit LiveCapture(QObject *parent = nullptr);
    ~LiveCapture() override;
    void ensureWorker();

    LiveCaptureWorker *m_worker = nullptr;
    QPointer<QObject> m_owner;
};

#endif // LIVE_CAPTURE_H
