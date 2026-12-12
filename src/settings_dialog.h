#ifndef SETTINGS_DIALOG_H
#define SETTINGS_DIALOG_H

#include <QDate>
#include <QDateTime>
#include <QTimer>
#include <QVector>

#include <functional>

#include "appsettings.h"
#include "glass_widgets.h"

class QGridLayout;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QVBoxLayout;
class AboutIconEgg;
class Updater;

// 设置界面：液态玻璃无边框窗——左侧导航（果冻胶囊）+ 右侧设置页
// 页序：启动 / 时间 / 外观 / 液态玻璃 / 文字 / 透明度 / 课程表 / 倒计时 / 日志 / 重置 / 关于
class SettingsDialog : public GlassDialog
{
    Q_OBJECT

public:
    // dragWindow：拖动图标窗口。模态期间它被系统禁用，点击只会响提示音，
    // 这里通过轮询鼠标状态检测这类点击：闪烁任务栏 + 设置窗口果冻摇头
    explicit SettingsDialog(QWidget *dragWindow = nullptr, QWidget *parent = nullptr);
    ~SettingsDialog() override;

    // “立即更改”按钮按下时调用（SchoolClock 注入 applyAlignment，立即重摆运行中的时钟）
    void setAlignmentApplier(std::function<void(const QString &)> applier);
    // 时钟当前是否已处于给定对齐位置（SchoolClock 注入；“立即更改”的可用性依据）
    void setAlignmentChecker(std::function<bool(const QString &)> checker);
    // 倒计时列表被增删后调用（SchoolClock 注入；立即重读并刷新时钟显示）
    void setCountdownsChanged(std::function<void()> callback);
    // 时间配置变化后调用（SchoolClock 注入；开关/服务器/时区变化即时生效）
    void setTimeConfigChanged(std::function<void()> callback);
    // 网络时间拉取成功后调用（SchoolClock 注入；写入校准偏移并刷新显示）
    void setTimeSyncCommit(std::function<void(const QDateTime &)> callback);
    // 外观类设置变化后调用：显示方式、日期行内容、字体字号、等距数字、液态玻璃参数、不透明度
    // （SchoolClock 注入；立即重排、重新合成时钟）
    void setAppearanceChanged(std::function<void()> callback);
    // 课程表被编辑器保存后调用（SchoolClock 注入；重读课程表）
    void setScheduleChanged(std::function<void()> callback);
    // 拖动“时钟不透明度”滑块时实时调用（百分比；SchoolClock 注入，立即预览，不写存储）
    void setOpacityPreview(std::function<void(int)> callback);
    // 切换语言后调用（SchoolClock 注入；时钟文字换成新语言）
    void setLanguageChanged(std::function<void()> callback);
    // 拖动“液态玻璃”页的滑块时实时调用（SchoolClock 注入，立即预览，不写存储）
    void setGlassPreview(std::function<void(const AppSettings::GlassParams &)> callback);

    // 页序（导航顺序）
    enum Page {
        PageStartup = 0, PageTime, PageAppearance, PageGlass, PageText, PageTransparency, PageTimetable,
        PageCountdowns, PageLogs, PageReset, PageAbout, PageCount
    };
    // 自检用：直接切到某一页（不播入场动画）
    void showPageForTesting(int page);
    // 用户点了“切换到精简模式”：设置窗口已收起（不播粒子消散），由时钟接着播切换动画
    bool liteModeRequested() const { return m_liteRequested; }

    // 关闭：整窗化作粒子随风消散（鸿蒙式）
    void done(int r) override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void buildContent(int row); // 标题栏 + 导航 + 各页（建在 m_content 里）
    void retranslate();         // 切换语言：整块内容按新语言重建
    QWidget *buildStartPage();
    QWidget *buildTimePage();
    QWidget *buildAppearancePage();
    QWidget *buildGlassPage();
    QWidget *buildTextPage();
    QWidget *buildTransparencyPage();
    QWidget *buildSchedulePage();
    QWidget *buildCountdownPage();
    QWidget *buildLogsPage();
    QWidget *buildResetPage();
    QWidget *buildAboutPage();
    void switchPage(int row);
    void editSchedule();
    void chooseWeatherCity();
    // 重置：确认后把某一页（AppSettings::Section）恢复默认，刷新该页控件并立即作用到时钟
    void resetSection(int section);
    void resetAllSettings();
    void applyReset(int section); // 不确认、不提示：刷新控件 + 通知时钟（resetSection / resetAllSettings 共用）
    void addReloader(int section, std::function<void()> reload);
    void notifyAppearance();
    int effectiveFontSize(int line) const;
    void commitFontSizeEdit(int line);

    void refreshPriorityState();
    // 重建倒计时列表；popName/popDate 指定的那一行果冻弹入（新增/修改后）
    void refreshCountdownList(const QString &popName = QString(), const QDate &popDate = QDate());
    // 删除：该行化作粒子随风消散（与退出同款），扫完后下方各行上移补位；
    // origin 是被点的“删除”按钮（消散前沿从它一侧扫向行首）
    void dissolveCountdownRow(QWidget *row, QWidget *origin);
    // 收起被删除的一行：dissolved 时内容已化作粒子，只把空出的位置平滑收起；
    // 否则（消散不可用时的退路）先鼓一下再塌缩
    void collapseCountdownRow(QWidget *row, bool dissolved = false);
    void refreshSchedulePreview(int swapDay);
    // 添加/修改共用的玻璃输入对话框；确定且名称非空返回 true
    bool editCountdownDialog(const QString &title, QString &name, QDate &date);
    void watchBlockedClick();
    void refreshUpdateRow(); // “检查更新”一行跟随更新器状态
    void promptUpdate();     // 发现新版本：询问是否下载
    void showToast(const QString &text = QString(), bool error = false); // 空 = “修改成功”（当前语言）
    // 数值编辑框提交（回车 / 失焦 / 点击框外任意位置）
    void commitRateEdit();
    void commitDurationEdit();
    void commitOffsetEdit();

    QWidget *m_content = nullptr; // 全部内容（切换语言时整块重建）
    GlassCloseButton *m_closeButton = nullptr;
    bool m_dissolving = false;
    bool m_liteRequested = false;
    bool m_plainClose = false; // 关闭时不化作粒子（马上要炸开时钟，两团粒子不同时出现）
    GlassNav *m_nav = nullptr;
    QStackedWidget *m_pages = nullptr;
    QWidget *m_titleBar = nullptr;
    QWidget *m_dragWindow = nullptr;
    GlassButton *m_priorityButton = nullptr;
    LiquidSwitch *m_autoStartBox = nullptr;
    QLabel *m_autoStartDesc = nullptr;
    QLineEdit *m_rateEdit = nullptr;
    QLineEdit *m_durationEdit = nullptr;
    QLineEdit *m_offsetEdit = nullptr;
    LiquidSwitch *m_followBox = nullptr;
    GlassCombo *m_serverCombo = nullptr;
    GlassButton *m_syncButton = nullptr;
    GlassCombo *m_tzCombo = nullptr;
    QLabel *m_countdownCountLabel = nullptr;
    GlassGroup *m_countdownGroup = nullptr;
    QLabel *m_countdownEmpty = nullptr;
    QLabel *m_scheduleCaption = nullptr;
    QGridLayout *m_scheduleGrid = nullptr;
    QLineEdit *m_fontSizeEdits[4] = {}; // “文字”页各行字号（AppSettings::Line 序）
    // “重置”后把那一页的控件刷新成存储里的值（每页构建时按 AppSettings::Section 登记）
    QVector<std::function<void()>> m_reloaders[AppSettings::SectionCount];

    std::function<void(const QString &)> m_alignmentApplier;
    std::function<bool(const QString &)> m_alignmentChecker;
    std::function<void()> m_refreshAlignState; // 显示时再刷新一次（此时 checker 已注入）
    std::function<void()> m_countdownsChanged;
    std::function<void()> m_timeConfigChanged;
    std::function<void(const QDateTime &)> m_timeSyncCommit;
    std::function<void()> m_appearanceChanged;
    std::function<void()> m_scheduleChanged;
    std::function<void(int)> m_opacityPreview;
    std::function<void()> m_languageChanged;
    std::function<void(const AppSettings::GlassParams &)> m_glassPreview;

    AboutIconEgg *m_iconEgg = nullptr; // “关于”页图标彩蛋（跨页面重建保留）
    Updater *m_updater = nullptr;
    QPointer<QLabel> m_updateDesc;
    QPointer<GlassButton> m_updateButton;
    int m_lastUpdateState = -1;
    bool m_updatePromptOpen = false;

    QTimer m_clickWatch;
    bool m_mouseWasDown = false;
};

#endif // SETTINGS_DIALOG_H
