#ifndef CLICKFADE_HOOK_H
#define CLICKFADE_HOOK_H

#include <QObject>

#include <functional>

// “点击时变透明”的全局低级鼠标钩子，跑在独立线程上。
//
// 为什么不放在 GUI 线程：WH_MOUSE_LL 回调在安装线程上同步执行，**全系统**每一次
// 鼠标移动都要等这个线程处理完钩子才能继续。GUI 线程一旦忙（高对比度每拍抓屏+
// 反色约 16ms、设置界面玻璃合成、计划任务 UAC 等待可达数十秒），整台电脑的鼠标
// 都会跟着卡顿；超过 LowLevelHooksTimeout 后 Windows 还会**静默摘掉钩子**，
// 点击变透明从此失效。独立线程只做“命中判定→投递”，永不阻塞。
class ClickFadeHook
{
public:
    // 启动钩子线程；命中矩形内的左键按下会以排队方式在 receiver 所在线程调用 onClick
    static void start(QObject *receiver, std::function<void()> onClick);
    static void stop();
    // 物理像素屏幕坐标（GetWindowRect 口径）
    static void setRect(int left, int top, int right, int bottom);
};

#endif // CLICKFADE_HOOK_H
