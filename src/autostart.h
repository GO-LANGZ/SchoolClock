#ifndef AUTOSTART_H
#define AUTOSTART_H

// 开机自启动开关：读写当前用户注册表 Run 项，由右键菜单和设置界面共用
bool isAutoStartEnabled();
void setAutoStartEnabled(bool enabled);

#endif // AUTOSTART_H
