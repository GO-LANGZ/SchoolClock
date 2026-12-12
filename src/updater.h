#ifndef UPDATER_H
#define UPDATER_H

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QPointer>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

// ─────────────────────────────────────────────────────────────────────────────
// 检查更新（“关于”页）
//
// 1. 检查：GitHub API 取仓库最新的正式 Release（GO-LANGZ/SchoolClock），tag（v2.2.0）与本程序版本比较。
//    API 限流（未登录每个 IP 每小时 60 次）或连不上时改走网页：github.com/…/releases/latest 跳转到最新版本页，
//    安装包按固定的地址规则下载，更新说明取那个版本的 CHANGELOG.md
// 2. 下载：Release 里的 SchoolClock-vX.Y.Z-win64.zip（CI 打的包：exe + Qt 运行库），边下边算 SHA-256，
//    与 GitHub 给出的摘要、大小核对
// 3. 安装：解出包里的文件，只替换“包里有、而且内容不同”的文件——课程表（包里本来就没有）、日志、
//    备份和其他自己放的文件一律不动；本身也带保护：*.csv / *.bak / *.log / Logs 目录即使出现在包里也跳过。
//    正在运行的 exe / DLL 不能覆盖但能改名：旧文件改名为 *.old-update，新文件写到原位；
//    中途任何一步失败就把已换的全部换回去。旧文件在下次启动时删除
// 4. 重启：带 --after-update 启动新版本（它会等本进程退出、放开单实例锁），本进程退出
// ─────────────────────────────────────────────────────────────────────────────
class Updater : public QObject
{
    Q_OBJECT

public:
    enum State { Idle, Checking, UpToDate, Available, Downloading, Installing, Restarting, Failed };

    explicit Updater(QObject *parent = nullptr);
    ~Updater() override;

    State state() const { return m_state; }
    QString currentVersion() const;         // 本程序版本（不带 v）
    QString latestVersion() const { return m_latest; } // 不带 v
    QString releaseNotes() const { return m_notes; }    // 已整理成纯文本
    QString errorText() const { return m_error; }
    qint64 received() const { return m_received; }
    qint64 total() const { return m_total; }

    void check();
    void download(); // Available 时：下载 → 校验 → 安装 → 重启
    void cancel();   // 取消下载

    // a 比 b 新（"2.2.0" / "v2.1.5" 均可）
    static bool isNewer(const QString &a, const QString &b);
    // CHANGELOG.md 里 “## <tag>” 那一节的正文
    static QString changelogSection(const QString &markdown, const QString &tag);
    // Release 说明（Markdown）→ 纯文本（列表项一项一行）
    static QString plainNotes(const QString &markdown);
    // 启动时调用：删除上次更新留下的 *.old-update 文件
    static void cleanupAfterUpdate();
    // 自检用：把 zip 里的程序文件装进 appDir（不联网、不重启）；返回空串 = 成功，否则为错误说明
    static QString installZip(const QString &zipPath, const QString &appDir, const QString &exeName,
                              int *replaced = nullptr, int *skipped = nullptr);

signals:
    void changed();
    void updateAvailable(); // 检查到新版本（设置页据此弹出“是否下载”）

private:
    void setState(State s);
    void fail(const QString &message);
    void onCheckFinished();
    void onDownloadFinished();
    void checkWeb(); // API 用不了（限流 / 连不上）时：走网页 releases/latest 的跳转找最新版本
    void onWebFinished();
    QString webBase() const;
    QString rawBase() const;
    void install();
    QString apiUrl() const;

    QNetworkAccessManager *m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    State m_state = Idle;
    QString m_latest, m_notes, m_error;
    QString m_assetUrl, m_assetName, m_digest;
    QString m_apiError;
    bool m_rateLimited = false;
    qint64 m_assetSize = 0;
    qint64 m_received = 0, m_total = 0;
    QFile m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
};

#endif // UPDATER_H
