#include "clickfade_hook.h"

#include <QMetaObject>
#include <QPointer>

#include <atomic>
#include <future>
#include <thread>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

std::atomic<long> g_left{0}, g_top{0}, g_right{0}, g_bottom{0};
std::thread g_thread;
#ifdef Q_OS_WIN
std::atomic<DWORD> g_threadId{0};
#endif
// receiver/onClick 只在 start/stop（GUI 线程，钩子线程未运行时）写入，
// 钩子线程运行期间只读——无需加锁
QObject *g_receiver = nullptr;
std::function<void()> g_onClick;

#ifdef Q_OS_WIN
LRESULT CALLBACK hookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode >= 0 && wParam == WM_LBUTTONDOWN && g_receiver) {
        const auto *info = reinterpret_cast<const MSLLHOOKSTRUCT *>(lParam);
        const long x = info->pt.x, y = info->pt.y;
        if (x >= g_left.load(std::memory_order_relaxed) && x < g_right.load(std::memory_order_relaxed)
            && y >= g_top.load(std::memory_order_relaxed) && y < g_bottom.load(std::memory_order_relaxed)) {
            // 不吞点击：事件照常下发；透明处理排队回 GUI 线程
            QMetaObject::invokeMethod(g_receiver, g_onClick, Qt::QueuedConnection);
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}
#endif

// 兜底：任何退出路径下（哪怕没走到 aboutToQuit）静态析构时都先停线程——
// 可 join 的 std::thread 被析构会直接 std::terminate。声明在 g_thread 之后，
// 析构顺序相反，保证先于 g_thread 执行
struct StopOnExit
{
    ~StopOnExit() { ClickFadeHook::stop(); }
} g_stopOnExit;

} // namespace

void ClickFadeHook::start(QObject *receiver, std::function<void()> onClick)
{
#ifdef Q_OS_WIN
    if (g_thread.joinable())
        return;
    g_receiver = receiver;
    g_onClick = std::move(onClick);
    std::promise<void> ready;
    std::future<void> readyFuture = ready.get_future();
    g_thread = std::thread([&ready] {
        MSG msg;
        // 先建消息队列，再报告就绪——否则 stop() 的 PostThreadMessage 可能落空
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        g_threadId = GetCurrentThreadId();
        const HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, hookProc, GetModuleHandleW(nullptr), 0);
        ready.set_value();
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (hook)
            UnhookWindowsHookEx(hook);
    });
    readyFuture.wait();
#else
    Q_UNUSED(receiver)
    Q_UNUSED(onClick)
#endif
}

void ClickFadeHook::stop()
{
#ifdef Q_OS_WIN
    if (!g_thread.joinable())
        return;
    PostThreadMessageW(g_threadId.load(), WM_QUIT, 0, 0);
    g_thread.join();
    g_receiver = nullptr;
    g_onClick = nullptr;
#endif
}

void ClickFadeHook::setRect(int left, int top, int right, int bottom)
{
    g_left.store(left, std::memory_order_relaxed);
    g_top.store(top, std::memory_order_relaxed);
    g_right.store(right, std::memory_order_relaxed);
    g_bottom.store(bottom, std::memory_order_relaxed);
}
