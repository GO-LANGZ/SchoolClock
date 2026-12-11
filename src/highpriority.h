#ifndef HIGHPRIORITY_H
#define HIGHPRIORITY_H

// 高优先级启动：通过计划任务让时钟在登录时以管理员权限启动（不再弹 UAC）。
// isHighPriorityEnabled() 只读查询，不需要管理员权限；
// enable/disable 会通过 UAC 提权调用 schtasks，返回 false 表示取消或失败。
bool isHighPriorityEnabled();
bool enableHighPriority();
// restoreAutoStart 为 true 时按开启高优先级前记录的状态恢复普通 Run 键自启动
bool disableHighPriority(bool restoreAutoStart);

#endif // HIGHPRIORITY_H
