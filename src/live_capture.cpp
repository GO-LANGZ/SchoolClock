#include "live_capture.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QWaitCondition>

#include <algorithm>
#include <atomic>
#include <cmath>

#include "glass_backdrop.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#endif

namespace {
#ifdef Q_OS_WIN
template <typename T>
void safeRelease(T *&p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}
#endif
constexpr double kVibrance = 1.55;           // 透出来的颜色更水润（Apple 玻璃的“提饱和”）
constexpr double kMaxFrostPixels = 2.4e6;    // 磨砂成品最大像素数（4K 200% 时降一点分辨率）
constexpr qint64 kMinIntervalMs = 30;        // 桌面复制：最多 ≈33fps
constexpr qint64 kGdiIntervalMs = 140;       // GDI 退路：≈7fps
} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// 工作线程（D3D 设备与上下文只在本线程使用）
// ═════════════════════════════════════════════════════════════════════════════
class LiveCaptureWorker : public QThread
{
public:
    explicit LiveCaptureWorker(LiveCapture *target)
        : m_target(target)
    {
    }
    ~LiveCaptureWorker() override
    {
        requestStop();
        wait();
    }

    void configure(bool active, const QRect &region, double sigma)
    {
        QMutexLocker lock(&m_mutex);
        m_active = active;
        if (active && region != m_region) {
            m_region = region;
            ++m_regionVersion;
        }
        if (sigma > 0)
            m_sigma = sigma;
        m_cond.wakeAll();
    }
    void requestStop()
    {
        QMutexLocker lock(&m_mutex);
        m_stop = true;
        m_cond.wakeAll();
    }
    LiveCapture::Frame latest() const
    {
        QMutexLocker lock(&m_mutex);
        return m_frame;
    }
    QString mode() const
    {
        QMutexLocker lock(&m_mutex);
        return m_mode;
    }

protected:
    void run() override;

private:
    void setMode(const QString &mode)
    {
        QMutexLocker lock(&m_mutex);
        m_mode = mode;
    }
    void publish(const QImage &small, const QRect &covered, const QRect &want, double sigma, bool force);
    void notify();
#ifdef Q_OS_WIN
    bool initFor(const QPoint &p);
    void releaseDevice();
    bool readback(const QRect &want, QImage &small, QRect &covered);

    IDXGIFactory1 *m_factory = nullptr;
    ID3D11Device *m_device = nullptr;
    ID3D11DeviceContext *m_ctx = nullptr;
    IDXGIOutputDuplication *m_dup = nullptr;
    ID3D11Texture2D *m_desk = nullptr;    // 最新桌面帧的 GPU 副本：窗口移动时直接重取区域，不必等新帧
    ID3D11Texture2D *m_work = nullptr;    // 身后区域，3 级 mip（1 → 1/2 → 1/4）
    ID3D11ShaderResourceView *m_workSrv = nullptr;
    ID3D11Texture2D *m_staging = nullptr; // 1/4 层读回
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    QSize m_workSize, m_stagingSize;
    QRect m_outputRect; // 当前输出在虚拟桌面中的物理坐标
    bool m_haveDesk = false;
    bool m_badFormat = false;
#endif
    LiveCapture *m_target;
    std::atomic<bool> m_notifyPending{false};
    mutable QMutex m_mutex;
    QWaitCondition m_cond;
    bool m_stop = false;
    bool m_active = false;
    QRect m_region;
    quint64 m_regionVersion = 0;
    double m_sigma = 24.0;
    LiveCapture::Frame m_frame;
    quint64 m_seq = 0;
    QString m_mode;
    QImage m_prevSmall; // 只在工作线程访问
};

void LiveCaptureWorker::notify()
{
    if (m_notifyPending.exchange(true))
        return; // 主线程还没取走上一帧：合并通知
    LiveCapture *t = m_target;
    QMetaObject::invokeMethod(
        t,
        [this, t] {
            m_notifyPending = false;
            emit t->frameReady();
        },
        Qt::QueuedConnection);
}

void LiveCaptureWorker::publish(const QImage &small, const QRect &covered, const QRect &want, double sigma,
                                bool force)
{
    // 身后没变（包括“只是我们自己的窗口重绘了”——它对捕获不可见）：什么都不做
    if (!force && small == m_prevSmall)
        return;
    m_prevSmall = small;
    LiveCapture::Frame f = LiveCapture::makeFrame(small, covered, want, sigma);
    if (f.isNull())
        return;
    {
        QMutexLocker lock(&m_mutex);
        f.seq = ++m_seq;
        m_frame = f;
    }
    notify();
}

void LiveCaptureWorker::run()
{
#ifdef Q_OS_WIN
    const bool haveFactory
        = SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&m_factory)));
    bool gdiMode = !haveFactory;
    int ddaFailures = 0;
    QElapsedTimer sinceProcess, sinceDdaTry;
    sinceProcess.start();
    sinceDdaTry.start();
    bool pending = false;
    quint64 processedVersion = ~quint64(0);
    for (;;) {
        QRect want;
        double sigma = 24.0;
        quint64 version = 0;
        {
            QMutexLocker lock(&m_mutex);
            if (!m_active && !m_stop) {
                // 没人订阅：释放桌面复制（不占系统资源），等下一次订阅
                lock.unlock();
                releaseDevice();
                m_prevSmall = QImage();
                lock.relock();
                while (!m_stop && !m_active)
                    m_cond.wait(&m_mutex);
                processedVersion = ~quint64(0);
                pending = false;
            }
            if (m_stop)
                break;
            want = m_region;
            sigma = m_sigma;
            version = m_regionVersion;
        }
        if (want.width() < 16 || want.height() < 16) {
            QThread::msleep(30);
            continue;
        }

        if (!gdiMode) {
            if (!m_dup || !m_outputRect.contains(want.center())) {
                if (!initFor(want.center())) {
                    if (++ddaFailures >= 3) {
                        gdiMode = true;
                        sinceDdaTry.restart();
                        setMode(QStringLiteral("gdi"));
                    } else {
                        QThread::msleep(120);
                    }
                    continue;
                }
                ddaFailures = 0;
                setMode(QStringLiteral("dda"));
                processedVersion = ~quint64(0);
            }
            DXGI_OUTDUPL_FRAME_INFO info{};
            IDXGIResource *res = nullptr;
            const HRESULT hr = m_dup->AcquireNextFrame(16, &info, &res);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
                // 屏幕没变
            } else if (FAILED(hr)) {
                // ACCESS_LOST（切换桌面 / UAC / 分辨率变化 / 全屏独占）等：整套重建
                releaseDevice();
                QThread::msleep(80);
                continue;
            } else {
                if (info.LastPresentTime.QuadPart != 0 && res) { // 0 = 只有鼠标动了
                    ID3D11Texture2D *tex = nullptr;
                    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&tex)))) {
                        D3D11_TEXTURE2D_DESC d{};
                        tex->GetDesc(&d);
                        D3D11_TEXTURE2D_DESC cur{};
                        if (m_desk)
                            m_desk->GetDesc(&cur);
                        if (!m_desk || cur.Width != d.Width || cur.Height != d.Height || cur.Format != d.Format) {
                            safeRelease(m_desk);
                            m_workSize = QSize();
                            m_stagingSize = QSize();
                            safeRelease(m_workSrv);
                            safeRelease(m_work);
                            safeRelease(m_staging);
                            m_format = d.Format;
                            m_badFormat = d.Format != DXGI_FORMAT_B8G8R8A8_UNORM
                                          && d.Format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                            D3D11_TEXTURE2D_DESC nd{};
                            nd.Width = d.Width;
                            nd.Height = d.Height;
                            nd.MipLevels = 1;
                            nd.ArraySize = 1;
                            nd.Format = d.Format;
                            nd.SampleDesc.Count = 1;
                            nd.Usage = D3D11_USAGE_DEFAULT;
                            if (m_badFormat || FAILED(m_device->CreateTexture2D(&nd, nullptr, &m_desk)))
                                m_desk = nullptr;
                        }
                        if (m_desk) {
                            m_ctx->CopyResource(m_desk, tex);
                            m_haveDesk = true;
                            pending = true;
                        }
                        tex->Release();
                    }
                }
                safeRelease(res);
                m_dup->ReleaseFrame();
            }
            if (m_badFormat) {
                // HDR 等非 8 位桌面格式：交给 GDI（系统会做色调映射）
                releaseDevice();
                gdiMode = true;
                sinceDdaTry.restart();
                setMode(QStringLiteral("gdi"));
                continue;
            }
            const bool regionChanged = version != processedVersion;
            if (regionChanged)
                pending = true;
            if (pending && m_haveDesk && sinceProcess.elapsed() >= kMinIntervalMs) {
                sinceProcess.restart(); // 从开始处理算起：处理耗时不叠加进帧间隔
                QImage small;
                QRect covered;
                if (readback(want, small, covered))
                    publish(small, covered, want, sigma, regionChanged);
                processedVersion = version;
                pending = false;
            }
        } else {
            if (haveFactory && sinceDdaTry.elapsed() > 5000) {
                gdiMode = false; // 隔一阵再试试桌面复制（远程会话结束、显卡驱动恢复等）
                ddaFailures = 0;
                continue;
            }
            const bool regionChanged = version != processedVersion;
            if (regionChanged || sinceProcess.elapsed() >= kGdiIntervalMs) {
                sinceProcess.restart();
                QImage small;
                QRect covered;
                if (LiveCapture::captureGdiSmall(want, small, covered))
                    publish(small, covered, want, sigma, regionChanged);
                processedVersion = version;
            }
            QMutexLocker lock(&m_mutex);
            if (!m_stop && m_active && m_regionVersion == version)
                m_cond.wait(&m_mutex, 15);
        }
    }
    releaseDevice();
    safeRelease(m_factory);
#endif
}

#ifdef Q_OS_WIN
bool LiveCaptureWorker::initFor(const QPoint &p)
{
    releaseDevice();
    if (!m_factory)
        return false;
    IDXGIAdapter1 *adapter = nullptr;
    for (UINT a = 0; m_factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput *output = nullptr;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            output->GetDesc(&desc);
            const RECT &r = desc.DesktopCoordinates;
            const bool hit = desc.AttachedToDesktop && p.x() >= r.left && p.x() < r.right && p.y() >= r.top
                             && p.y() < r.bottom;
            const bool upright = desc.Rotation == DXGI_MODE_ROTATION_IDENTITY
                                 || desc.Rotation == DXGI_MODE_ROTATION_UNSPECIFIED;
            if (hit && upright) {
                // 设备必须建在驱动该输出的那块显卡上（双显卡笔记本），否则复制会失败
                D3D_FEATURE_LEVEL fl{};
                HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                               D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                               &m_device, &fl, &m_ctx);
                IDXGIOutput1 *output1 = nullptr;
                if (SUCCEEDED(hr))
                    hr = output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void **>(&output1));
                if (SUCCEEDED(hr))
                    hr = output1->DuplicateOutput(m_device, &m_dup);
                safeRelease(output1);
                output->Release();
                adapter->Release();
                if (FAILED(hr)) {
                    releaseDevice();
                    return false;
                }
                m_outputRect = QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
                return true;
            }
            output->Release();
        }
        adapter->Release();
    }
    return false;
}

void LiveCaptureWorker::releaseDevice()
{
    safeRelease(m_dup);
    safeRelease(m_staging);
    safeRelease(m_workSrv);
    safeRelease(m_work);
    safeRelease(m_desk);
    if (m_ctx)
        m_ctx->ClearState();
    safeRelease(m_ctx);
    safeRelease(m_device);
    m_workSize = QSize();
    m_stagingSize = QSize();
    m_outputRect = QRect();
    m_haveDesk = false;
    m_badFormat = false;
}

bool LiveCaptureWorker::readback(const QRect &want, QImage &small, QRect &covered)
{
    const QRect clipped = want.intersected(m_outputRect);
    if (clipped.width() < 16 || clipped.height() < 16)
        return false;
    const QRect local = clipped.translated(-m_outputRect.topLeft());

    if (m_workSize != clipped.size()) {
        safeRelease(m_workSrv);
        safeRelease(m_work);
        m_workSize = QSize();
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(clipped.width());
        d.Height = UINT(clipped.height());
        d.MipLevels = 3;
        d.ArraySize = 1;
        d.Format = m_format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(m_device->CreateTexture2D(&d, nullptr, &m_work))) {
            m_work = nullptr;
            return false;
        }
        if (FAILED(m_device->CreateShaderResourceView(m_work, nullptr, &m_workSrv))) {
            safeRelease(m_work);
            return false;
        }
        m_workSize = clipped.size();
    }
    const int sw = std::max(1, clipped.width() >> 2), sh = std::max(1, clipped.height() >> 2);
    if (m_stagingSize != QSize(sw, sh)) {
        safeRelease(m_staging);
        m_stagingSize = QSize();
        D3D11_TEXTURE2D_DESC d{};
        d.Width = UINT(sw);
        d.Height = UINT(sh);
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = m_format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(m_device->CreateTexture2D(&d, nullptr, &m_staging))) {
            m_staging = nullptr;
            return false;
        }
        m_stagingSize = QSize(sw, sh);
    }

    D3D11_BOX box{UINT(local.left()), UINT(local.top()), 0, UINT(local.right() + 1), UINT(local.bottom() + 1), 1};
    m_ctx->CopySubresourceRegion(m_work, 0, 0, 0, 0, m_desk, 0, &box);
    m_ctx->GenerateMips(m_workSrv); // GPU 逐级 2×2 盒式降采样
    m_ctx->CopySubresourceRegion(m_staging, 0, 0, 0, 0, m_work, 2, nullptr);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(m_staging, 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
    small = QImage(sw, sh, QImage::Format_RGB32);
    for (int y = 0; y < sh; ++y) {
        const quint32 *src = reinterpret_cast<const quint32 *>(static_cast<const uchar *>(mapped.pData)
                                                               + size_t(y) * mapped.RowPitch);
        quint32 *dst = reinterpret_cast<quint32 *>(small.scanLine(y));
        for (int x = 0; x < sw; ++x)
            dst[x] = src[x] | 0xFF000000u; // 桌面帧 alpha 未定义
    }
    m_ctx->Unmap(m_staging, 0);
    // mip 2 每像素覆盖 4×4 物理像素；不足 4 的尾巴被丢弃
    covered = QRect(clipped.topLeft(), QSize(sw * 4, sh * 4));
    return true;
}
#endif

// ═════════════════════════════════════════════════════════════════════════════
// LiveCapture
// ═════════════════════════════════════════════════════════════════════════════
LiveCapture::LiveCapture(QObject *parent)
    : QObject(parent)
{
}

LiveCapture::~LiveCapture()
{
    delete m_worker; // 析构里停线程并等待
}

LiveCapture *LiveCapture::instance()
{
    static LiveCapture *s = new LiveCapture(QCoreApplication::instance());
    return s;
}

void LiveCapture::ensureWorker()
{
    if (m_worker)
        return;
    m_worker = new LiveCaptureWorker(this);
    m_worker->start(QThread::NormalPriority);
}

bool LiveCapture::start(QObject *owner, const QRect &regionPhys, double frostSigmaPhys)
{
#ifdef Q_OS_WIN
    m_owner = owner;
    ensureWorker();
    m_worker->configure(true, regionPhys, frostSigmaPhys);
    return true;
#else
    Q_UNUSED(owner)
    Q_UNUSED(regionPhys)
    Q_UNUSED(frostSigmaPhys)
    return false;
#endif
}

void LiveCapture::setRegion(QObject *owner, const QRect &regionPhys)
{
    if (m_worker && owner && owner == m_owner)
        m_worker->configure(true, regionPhys, -1.0);
}

void LiveCapture::stop(QObject *owner)
{
    if (!owner || owner != m_owner)
        return;
    m_owner = nullptr;
    if (m_worker)
        m_worker->configure(false, QRect(), -1.0);
}

LiveCapture::Frame LiveCapture::latest() const
{
    return m_worker ? m_worker->latest() : Frame();
}

QString LiveCapture::mode() const
{
    return m_worker ? m_worker->mode() : QString();
}

LiveCapture::Frame LiveCapture::makeFrame(const QImage &small, const QRect &coveredPhys, const QRect &wantPhys,
                                          double frostSigmaPhys)
{
    Frame f;
    if (small.isNull() || coveredPhys.width() < 4 || coveredPhys.height() < 4 || wantPhys.width() < 4
        || wantPhys.height() < 4)
        return f;
    const double ks = double(small.width()) / coveredPhys.width();
    const QSize wantSmall(std::max(4, int(std::lround(wantPhys.width() * ks))),
                          std::max(4, int(std::lround(wantPhys.height() * ks))));
    const int ox = int(std::lround((coveredPhys.x() - wantPhys.x()) * ks));
    const int oy = int(std::lround((coveredPhys.y() - wantPhys.y()) * ks));
    // 越界部分（窗口贴着屏幕边 / 跨屏）按最近边缘像素延展：永远不会出现黑边或对侧内容
    const QImage src = small.format() == QImage::Format_RGB32 ? small : small.convertToFormat(QImage::Format_RGB32);
    QImage padded(wantSmall, QImage::Format_RGB32);
    const int W = src.width(), H = src.height();
    for (int y = 0; y < wantSmall.height(); ++y) {
        const QRgb *s = reinterpret_cast<const QRgb *>(src.constScanLine(std::clamp(y - oy, 0, H - 1)));
        QRgb *d = reinterpret_cast<QRgb *>(padded.scanLine(y));
        for (int x = 0; x < wantSmall.width(); ++x)
            d[x] = s[std::clamp(x - ox, 0, W - 1)] | 0xFF000000u;
    }
    // 三次盒式模糊 ≈ 高斯：σ² = (w² − 1)/4（w = 2r+1）
    const double sigmaSmall = frostSigmaPhys * ks;
    const int r = std::max(1, int(std::lround((std::sqrt(4.0 * sigmaSmall * sigmaSmall + 1.0) - 1.0) / 2.0)));
    GlassBackdrop::boxBlur(padded, r, 3);
    GlassBackdrop::vibrance(padded, kVibrance);

    const double area = double(wantPhys.width()) * wantPhys.height();
    const double s = std::min(1.0, std::sqrt(kMaxFrostPixels / area));
    const QSize fs(std::max(1, int(std::lround(wantPhys.width() * s))),
                   std::max(1, int(std::lround(wantPhys.height() * s))));
    f.frost = padded.scaled(fs, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (f.frost.format() != QImage::Format_RGB32)
        f.frost = f.frost.convertToFormat(QImage::Format_RGB32);
    f.small = padded;
    f.regionPhys = wantPhys;
    f.scale = double(fs.width()) / wantPhys.width();
    f.smallScale = double(wantSmall.width()) / wantPhys.width();
    return f;
}

bool LiveCapture::captureGdiSmall(const QRect &regionPhys, QImage &small, QRect &coveredPhys)
{
#ifdef Q_OS_WIN
    const QRect virt(GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                     GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
    const QRect clipped = regionPhys.intersected(virt);
    if (clipped.width() < 16 || clipped.height() < 16)
        return false;
    HDC screen = GetDC(nullptr);
    if (!screen)
        return false;
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = clipped.width();
    bmi.bmiHeader.biHeight = -clipped.height(); // 自上而下
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bmp = mem ? CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    QImage full;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        if (BitBlt(mem, 0, 0, clipped.width(), clipped.height(), screen, clipped.x(), clipped.y(),
                   SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            full = QImage(static_cast<const uchar *>(bits), clipped.width(), clipped.height(), clipped.width() * 4,
                          QImage::Format_RGB32)
                       .copy();
        }
        SelectObject(mem, old);
    }
    if (bmp)
        DeleteObject(bmp);
    if (mem)
        DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (full.isNull())
        return false;
    for (int y = 0; y < full.height(); ++y) { // BI_RGB 的第 4 字节是 0：补成不透明
        QRgb *line = reinterpret_cast<QRgb *>(full.scanLine(y));
        for (int x = 0; x < full.width(); ++x)
            line[x] |= 0xFF000000u;
    }
    const int sw = std::max(1, clipped.width() / 4), sh = std::max(1, clipped.height() / 4);
    small = full.scaled(sw, sh, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (small.format() != QImage::Format_RGB32)
        small = small.convertToFormat(QImage::Format_RGB32);
    coveredPhys = QRect(clipped.topLeft(), QSize(sw * 4, sh * 4));
    return true;
#else
    Q_UNUSED(regionPhys)
    Q_UNUSED(small)
    Q_UNUSED(coveredPhys)
    return false;
#endif
}
