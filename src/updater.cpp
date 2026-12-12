#include "updater.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QVersionNumber>

#include <QtCore/private/qzipreader_p.h>

#include "logger.h"

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

#ifndef SCHOOLCLOCK_VERSION
#define SCHOOLCLOCK_VERSION "dev"
#endif

namespace {

const char kRepo[] = "GO-LANGZ/SchoolClock";
const char kOldSuffix[] = ".old-update";

QVersionNumber parseVersion(QString v)
{
    v = v.trimmed();
    if (v.startsWith(u'v') || v.startsWith(u'V'))
        v.remove(0, 1);
    return QVersionNumber::fromString(v);
}

} // namespace

// Release 说明（Markdown）整理成几行纯文本：去掉标题井号、加粗星号、链接，列表项换成 “•”；
// 列表项折行写的续行（缩进开头）接回上一项
QString Updater::plainNotes(const QString &markdown)
{
    QStringList out;
    bool inItem = false;
    const QStringList lines = markdown.split(QRegularExpression(QStringLiteral("\r?\n")));
    for (const QString &raw : lines) {
        QString line = raw.trimmed();
        if (line.isEmpty()) {
            inItem = false;
            continue;
        }
        if (line.startsWith(QStringLiteral("<!--")) || line.startsWith(QStringLiteral("**Full Changelog")))
            continue;
        const bool continuation = inItem && (raw.startsWith(u' ') || raw.startsWith(u'\t'));
        line.remove(QRegularExpression(QStringLiteral("^#+\\s*")));
        line.replace(QRegularExpression(QStringLiteral("\\[([^\\]]*)\\]\\([^)]*\\)")), QStringLiteral("\\1"));
        line.remove(QStringLiteral("**"));
        line.remove(u'`');
        if (continuation && !out.isEmpty()) {
            QString &prev = out.last();
            // 中文直接接上；英文之间补一个空格
            if (!prev.isEmpty() && !line.isEmpty() && prev.back().unicode() < 0x2E80 && line.front().unicode() < 0x2E80)
                prev += u' ';
            prev += line;
            continue;
        }
        inItem = line.startsWith(QStringLiteral("- ")) || line.startsWith(QStringLiteral("* "));
        if (inItem)
            line = QStringLiteral("• ") + line.mid(2).trimmed();
        out << line;
    }
    return out.join(u'\n');
}

namespace {

// 这些文件属于用户（课程表、日志、备份）：即使出现在更新包里也绝不覆盖
bool isProtected(const QString &rel)
{
    const QString lower = rel.toLower();
    const QString name = QFileInfo(lower).fileName();
    return lower.endsWith(QStringLiteral(".csv")) || lower.endsWith(QStringLiteral(".bak"))
           || lower.endsWith(QStringLiteral(".log")) || lower.startsWith(QStringLiteral("logs/"))
           || lower.endsWith(QStringLiteral(".xlsx")) || name.contains(QStringLiteral("schedule"))
           || name.contains(QStringLiteral("课程表")) || lower.contains(QLatin1String(kOldSuffix));
}

// zip 里每个文件都带 CRC-32：解出来的数据逐个核对（走网页下载时没有 SHA-256 可比，这是唯一的完整性校验）
quint32 crc32(const QByteArray &data)
{
    static quint32 table[256];
    static bool ready = false;
    if (!ready) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    quint32 c = 0xFFFFFFFFu;
    for (const char ch : data)
        c = table[(c ^ quint8(ch)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

bool sameContent(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() != data.size())
        return false;
    return f.readAll() == data;
}

QString updateDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("SchoolClock-update"));
}

} // namespace

Updater::Updater(QObject *parent)
    : QObject(parent)
{
    m_nam = new QNetworkAccessManager(this);
}

Updater::~Updater()
{
    if (m_reply) {
        m_reply->abort();
        m_reply->deleteLater();
    }
    if (m_file.isOpen()) {
        m_file.close();
        m_file.remove();
    }
}

QString Updater::currentVersion() const
{
#ifdef SCHOOLCLOCK_UPDATE_TEST
    const QByteArray fake = qgetenv("SCHOOLCLOCK_FAKE_VERSION");
    if (!fake.isEmpty())
        return QString::fromUtf8(fake);
#endif
    return QStringLiteral(SCHOOLCLOCK_VERSION);
}

QString Updater::apiUrl() const
{
#ifdef SCHOOLCLOCK_UPDATE_TEST
    const QByteArray url = qgetenv("SCHOOLCLOCK_UPDATE_API");
    if (!url.isEmpty())
        return QString::fromUtf8(url);
#endif
    return QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(QLatin1String(kRepo));
}

QString Updater::webBase() const
{
#ifdef SCHOOLCLOCK_UPDATE_TEST
    const QByteArray url = qgetenv("SCHOOLCLOCK_UPDATE_WEB");
    if (!url.isEmpty())
        return QString::fromUtf8(url);
#endif
    return QStringLiteral("https://github.com/%1").arg(QLatin1String(kRepo));
}

QString Updater::rawBase() const
{
#ifdef SCHOOLCLOCK_UPDATE_TEST
    const QByteArray url = qgetenv("SCHOOLCLOCK_UPDATE_RAW");
    if (!url.isEmpty())
        return QString::fromUtf8(url);
#endif
    return QStringLiteral("https://raw.githubusercontent.com/%1").arg(QLatin1String(kRepo));
}

QString Updater::changelogSection(const QString &markdown, const QString &tag)
{
    QStringList out;
    bool in = false;
    for (const QString &line : markdown.split(QRegularExpression(QStringLiteral("\r?\n")))) {
        if (line.startsWith(QStringLiteral("## "))) {
            if (in)
                break;
            in = line.mid(3).startsWith(tag);
            continue;
        }
        if (in)
            out << line;
    }
    return out.join(u'\n').trimmed();
}

bool Updater::isNewer(const QString &a, const QString &b)
{
    const QVersionNumber va = parseVersion(a), vb = parseVersion(b);
    if (va.isNull())
        return false;
    if (vb.isNull())
        return true;
    return QVersionNumber::compare(va, vb) > 0;
}

void Updater::setState(State s)
{
    m_state = s;
    emit changed();
}

void Updater::fail(const QString &message)
{
    m_error = message;
    Log::warning("update", message);
    setState(Failed);
}

void Updater::check()
{
    if (m_state == Checking || m_state == Downloading || m_state == Installing || m_state == Restarting)
        return;
    m_error.clear();
    m_apiError.clear();
    m_rateLimited = false;
    QNetworkRequest req{QUrl(apiUrl())};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SchoolClock/%1").arg(currentVersion()));
    req.setRawHeader("Accept", "application/vnd.github+json");
    req.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    req.setTransferTimeout(20000);
    m_reply = m_nam->get(req);
    connect(m_reply, &QNetworkReply::finished, this, &Updater::onCheckFinished);
    Log::info("update", QStringLiteral("checking %1").arg(req.url().toString()));
    setState(Checking);
}

void Updater::onCheckFinished()
{
    QNetworkReply *reply = m_reply;
    if (!reply)
        return;
    reply->deleteLater();
    m_reply = nullptr;
    const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    if (reply->error() != QNetworkReply::NoError) {
        if (http == 404) {
            fail(TR("仓库里还没有发布任何版本"));
            return;
        }
        // API 不可用：未登录的 API 每个 IP 每小时只给 60 次（学校里很多电脑共用一个出口 IP，很容易用完），
        // 或者只是 API 域名连不上——改走网页：releases/latest 会跳转到最新版本的页面
        m_rateLimited = http == 403 || http == 429;
        m_apiError = reply->errorString();
        Log::info("update", QStringLiteral("GitHub API unavailable (HTTP %1: %2); falling back to the release page")
                                .arg(http)
                                .arg(m_apiError));
        checkWeb();
        return;
    }
    const QJsonObject o = QJsonDocument::fromJson(body).object();
    const QString tag = o.value(QStringLiteral("tag_name")).toString();
    if (tag.isEmpty() || parseVersion(tag).isNull()) {
        fail(TR("GitHub 返回的版本信息无法识别"));
        return;
    }
    m_latest = parseVersion(tag).toString();
    m_notes = plainNotes(o.value(QStringLiteral("body")).toString());
    m_assetUrl.clear();
    m_assetName.clear();
    m_digest.clear();
    m_assetSize = 0;
    static const QRegularExpression assetRe(QStringLiteral("^SchoolClock-.*win64\\.zip$"),
                                            QRegularExpression::CaseInsensitiveOption);
    for (const QJsonValue &v : o.value(QStringLiteral("assets")).toArray()) {
        const QJsonObject a = v.toObject();
        const QString name = a.value(QStringLiteral("name")).toString();
        if (!assetRe.match(name).hasMatch())
            continue;
        m_assetName = name;
        m_assetUrl = a.value(QStringLiteral("browser_download_url")).toString();
        m_assetSize = qint64(a.value(QStringLiteral("size")).toDouble());
        const QString digest = a.value(QStringLiteral("digest")).toString();
        if (digest.startsWith(QStringLiteral("sha256:")))
            m_digest = digest.mid(7).toLower();
        break;
    }
    Log::info("update", QStringLiteral("latest release %1 (current %2), asset %3")
                            .arg(m_latest, currentVersion(), m_assetName.isEmpty() ? QStringLiteral("-") : m_assetName));
    if (!isNewer(m_latest, currentVersion())) {
        setState(UpToDate);
        return;
    }
    if (m_assetUrl.isEmpty()) {
        fail(TR("新版本 %1 的安装包还没有上传完成，请稍后再试").arg(m_latest));
        return;
    }
    setState(Available);
    emit updateAvailable();
}

void Updater::checkWeb()
{
    QNetworkRequest req{QUrl(webBase() + QStringLiteral("/releases/latest"))};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SchoolClock/%1").arg(currentVersion()));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(20000);
    m_reply = m_nam->head(req);
    connect(m_reply, &QNetworkReply::finished, this, &Updater::onWebFinished);
    Log::info("update", QStringLiteral("checking %1").arg(req.url().toString()));
}

void Updater::onWebFinished()
{
    QNetworkReply *reply = m_reply;
    if (!reply)
        return;
    reply->deleteLater();
    m_reply = nullptr;
    // 跟随跳转后的地址：…/releases/tag/v2.2.5
    const QString path = reply->url().path();
    const int at = path.lastIndexOf(QStringLiteral("/releases/tag/"));
    const QString tag = at >= 0 ? QUrl::fromPercentEncoding(path.mid(at + 14).toUtf8()) : QString();
    if (reply->error() != QNetworkReply::NoError || tag.isEmpty() || parseVersion(tag).isNull()) {
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        Log::warning("update", QStringLiteral("release page failed (HTTP %1, %2, url %3)")
                                   .arg(http)
                                   .arg(reply->errorString(), reply->url().toString()));
        if (m_rateLimited)
            fail(TR("GitHub 暂时拒绝了请求（访问太频繁），请稍后再试"));
        else
            fail(TR("连不上 GitHub：%1").arg(reply->error() != QNetworkReply::NoError ? reply->errorString() : m_apiError));
        return;
    }
    m_latest = parseVersion(tag).toString();
    m_notes.clear();
    m_assetName = QStringLiteral("SchoolClock-%1-win64.zip").arg(tag);
    m_assetUrl = webBase() + QStringLiteral("/releases/download/%1/%2").arg(tag, m_assetName);
    m_assetSize = 0; // 网页上拿不到大小与摘要：靠下载的完整性（Content-Length）与 zip 自身的校验
    m_digest.clear();
    Log::info("update", QStringLiteral("latest release %1 via release page (current %2)").arg(m_latest, currentVersion()));
    if (!isNewer(m_latest, currentVersion())) {
        setState(UpToDate);
        return;
    }
    // 更新说明：取那个版本的 CHANGELOG.md 里对应的一节（取不到也不影响更新）
    QNetworkRequest req{QUrl(rawBase() + QStringLiteral("/%1/CHANGELOG.md").arg(tag))};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SchoolClock/%1").arg(currentVersion()));
    req.setTransferTimeout(15000);
    m_reply = m_nam->get(req);
    connect(m_reply, &QNetworkReply::finished, this, [this, tag] {
        QNetworkReply *r = m_reply;
        if (!r)
            return;
        r->deleteLater();
        m_reply = nullptr;
        if (r->error() == QNetworkReply::NoError)
            m_notes = plainNotes(changelogSection(QString::fromUtf8(r->readAll()), tag));
        else
            Log::info("update", QStringLiteral("release notes unavailable: %1").arg(r->errorString()));
        setState(Available);
        emit updateAvailable();
    });
}

void Updater::download()
{
    if (m_state != Available && !(m_state == Failed && !m_assetUrl.isEmpty()))
        return;
    m_error.clear();
    QDir().mkpath(updateDir());
    m_file.setFileName(QDir(updateDir()).filePath(m_assetName));
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(TR("无法写入临时文件：%1").arg(QDir::toNativeSeparators(m_file.fileName())));
        return;
    }
    m_hash.reset();
    m_received = 0;
    m_total = m_assetSize;
    QNetworkRequest req{QUrl(m_assetUrl)};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("SchoolClock/%1").arg(currentVersion()));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(30000); // 30 秒没有任何数据才算超时（慢速网络也能下完）
    m_reply = m_nam->get(req);
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        if (!m_reply)
            return;
        const QByteArray chunk = m_reply->readAll();
        m_hash.addData(chunk);
        m_file.write(chunk);
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        m_received = got;
        if (total > 0)
            m_total = total;
        emit changed();
    });
    connect(m_reply, &QNetworkReply::finished, this, &Updater::onDownloadFinished);
    Log::info("update", QStringLiteral("downloading %1").arg(m_assetUrl));
    setState(Downloading);
}

void Updater::cancel()
{
    if (m_state != Downloading || !m_reply)
        return;
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    m_file.close();
    m_file.remove();
    Log::info("update", QStringLiteral("download cancelled"));
    setState(Available);
}

void Updater::onDownloadFinished()
{
    QNetworkReply *reply = m_reply;
    if (!reply)
        return;
    reply->deleteLater();
    m_reply = nullptr;
    const QByteArray rest = reply->readAll();
    m_hash.addData(rest);
    m_file.write(rest);
    m_file.close();
    if (reply->error() != QNetworkReply::NoError) {
        m_file.remove();
        fail(TR("下载失败：%1").arg(reply->errorString()));
        return;
    }
    if (m_assetSize > 0 && m_file.size() != m_assetSize) {
        m_file.remove();
        fail(TR("下载的文件不完整，请重试"));
        return;
    }
    const QString got = QString::fromLatin1(m_hash.result().toHex());
    if (!m_digest.isEmpty() && got != m_digest) {
        m_file.remove();
        fail(TR("下载的文件校验不通过，请重试"));
        return;
    }
    Log::info("update", QStringLiteral("downloaded %1 bytes, sha256 %2").arg(m_file.size()).arg(got));
    setState(Installing);
    // 让界面先显示“正在安装”，再做（同步的）解包替换
    QTimer::singleShot(60, this, [this] { install(); });
}

QString Updater::installZip(const QString &zipPath, const QString &appDir, const QString &exeName, int *replaced,
                            int *skipped)
{
    QZipReader zip(zipPath);
    if (!zip.isReadable() || zip.status() != QZipReader::NoError)
        return TR("安装包无法打开（可能已损坏）");
    const QList<QZipReader::FileInfo> entries = zip.fileInfoList();
    // 包的根：SchoolClock.exe 所在的那一层（CI 的包里就在最外层；兼容多套一层文件夹）
    QString root;
    bool found = false;
    for (const QZipReader::FileInfo &e : entries) {
        const QString p = QDir::fromNativeSeparators(e.filePath);
        if (e.isFile && QFileInfo(p).fileName().compare(QStringLiteral("SchoolClock.exe"), Qt::CaseInsensitive) == 0) {
            const QString dir = p.left(p.size() - QStringLiteral("SchoolClock.exe").size());
            if (!found || dir.size() < root.size())
                root = dir;
            found = true;
        }
    }
    if (!found)
        return TR("安装包里没有 SchoolClock.exe");

    struct Item
    {
        QString rel, dest;
        QByteArray data;
    };
    QList<Item> items;
    int same = 0;
    for (const QZipReader::FileInfo &e : entries) {
        if (!e.isFile)
            continue;
        QString p = QDir::fromNativeSeparators(e.filePath);
        if (!p.startsWith(root))
            continue;
        QString rel = p.mid(root.size());
        if (rel.isEmpty() || QDir::isAbsolutePath(rel) || rel.split(u'/').contains(QStringLiteral("..")))
            continue; // 不允许写到程序文件夹以外
        if (isProtected(rel)) {
            Log::info("update", QStringLiteral("keep user file %1").arg(rel));
            continue;
        }
        // 程序被改过名时，新 exe 写到正在运行的那个文件名上
        if (rel.compare(QStringLiteral("SchoolClock.exe"), Qt::CaseInsensitive) == 0)
            rel = exeName;
        const QByteArray data = zip.fileData(p);
        if (data.size() != e.size || crc32(data) != e.crc)
            return TR("安装包里的 %1 读取失败（可能已损坏）").arg(rel);
        const QString dest = QDir(appDir).filePath(rel);
        if (sameContent(dest, data)) {
            ++same;
            continue;
        }
        items.append({rel, dest, data});
    }

    // 先确认程序文件夹可写（装在 Program Files 之类的位置时需要管理员权限）
    {
        QFile probe(QDir(appDir).filePath(QStringLiteral(".update-write-test")));
        if (!probe.open(QIODevice::WriteOnly))
            return TR("程序文件夹没有写入权限：%1").arg(QDir::toNativeSeparators(appDir));
        probe.close();
        probe.remove();
    }

    struct Done
    {
        QString dest, old; // old 为空 = 原来没有这个文件
    };
    QList<Done> done;
    auto rollback = [&done] {
        for (auto it = done.crbegin(); it != done.crend(); ++it) {
            QFile::remove(it->dest);
            if (!it->old.isEmpty())
                QFile::rename(it->old, it->dest);
        }
    };
    for (const Item &item : items) {
        QDir().mkpath(QFileInfo(item.dest).absolutePath());
        Done d{item.dest, QString()};
        if (QFileInfo::exists(item.dest)) {
            // 运行中的 exe / DLL 不能覆盖，但可以改名
            QString old = item.dest + QLatin1String(kOldSuffix);
            for (int n = 2; QFileInfo::exists(old) && !QFile::remove(old); ++n)
                old = item.dest + QLatin1String(kOldSuffix) + QString::number(n);
            if (!QFile::rename(item.dest, old)) {
                rollback();
                return TR("无法替换 %1（文件被占用？）").arg(item.rel);
            }
            d.old = old;
        }
        done.append(d);
        QFile out(item.dest);
        if (!out.open(QIODevice::WriteOnly) || out.write(item.data) != item.data.size() || !out.flush()) {
            out.close();
            rollback();
            return TR("写入 %1 失败").arg(item.rel);
        }
        out.close();
        Log::info("update", QStringLiteral("replaced %1").arg(item.rel));
    }
    if (replaced)
        *replaced = int(items.size());
    if (skipped)
        *skipped = same;
    return QString();
}

void Updater::install()
{
    const QString zipPath = m_file.fileName();
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString exeName = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
    int replaced = 0, skipped = 0;
    const QString err = installZip(zipPath, appDir, exeName, &replaced, &skipped);
    QFile::remove(zipPath);
    if (!err.isEmpty()) {
        fail(err);
        return;
    }
    Log::info("update", QStringLiteral("installed %1: %2 files replaced, %3 unchanged; restarting")
                            .arg(m_latest).arg(replaced).arg(skipped));
    setState(Restarting);
    // 稍候片刻让用户看到“更新完成”，再启动新版本并退出本进程
    QTimer::singleShot(1400, this, [this] {
        const QString exe = QCoreApplication::applicationFilePath();
        if (QProcess::startDetached(exe, {QStringLiteral("--after-update")}, QCoreApplication::applicationDirPath()))
            QCoreApplication::exit(0);
        else
            fail(TR("新版本已装好，但没能自动重新启动，请手动重新打开时钟"));
    });
}

void Updater::cleanupAfterUpdate()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    QDirIterator it(appDir, {QStringLiteral("*") + QLatin1String(kOldSuffix) + QStringLiteral("*")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (QFile::remove(path))
            Log::info("update", QStringLiteral("removed leftover %1").arg(QDir(appDir).relativeFilePath(path)));
    }
}
