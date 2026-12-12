#include "settings_dialog.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>
#include <memory>

#include "appsettings.h"
#include "autostart.h"
#include "clock_glyphs.h"
#include "flags.h"
#include "glass_calendar.h"
#include "highpriority.h"
#include "icon_egg.h"
#include "liquid_lens.h"
#include "logger.h"
#include "particle_exit.h"
#include "schedule.h"
#include "schedule_editor.h"
#include "scheduleswap.h"
#include "timesync.h"
#include "updater.h"
#include "weather.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

// tyme.h 里有 using namespace std：必须排在 <windows.h> 之后，否则 std::byte 与 Windows 的 byte 冲突
#include "tyme.h"

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {

const QSize kCardSize(780, 540);
constexpr int kCardRadius = 30;

// 星期一 … 星期日（当前语言；每次现取，切换语言后立即生效）
QStringList weekdayNames()
{
    QStringList names;
    for (int d = 0; d < 7; ++d)
        names << I18n::weekdayLong(d);
    return names;
}

struct RowParts
{
    GlassRow *row = nullptr;
    QHBoxLayout *layout = nullptr;
    QLabel *name = nullptr;
    QLabel *desc = nullptr;
};

// 托盘里的一行：左侧名称 + 说明，右侧控件由调用方追加；行放进 GlassGroup，
// 同组的行共用一块玻璃、由细分隔线隔开（iOS 设置的分组列表样式）
RowParts makeRow(QWidget *parent, const QString &name, const QString &desc)
{
    RowParts parts;
    parts.row = new GlassRow(parent);
    parts.layout = new QHBoxLayout(parts.row);
    parts.layout->setContentsMargins(16, 10, 12, 10);
    parts.layout->setSpacing(10);
    auto *text = new QVBoxLayout;
    text->setSpacing(3);
    parts.name = new QLabel(name, parts.row);
    parts.name->setObjectName(QStringLiteral("settingName"));
    text->addWidget(parts.name);
    parts.desc = new QLabel(desc, parts.row);
    parts.desc->setObjectName(QStringLiteral("settingDesc"));
    parts.desc->setWordWrap(true); // 英文说明较长：超出时换行而不是把右侧控件挤出去
    text->addWidget(parts.desc);
    parts.layout->addLayout(text, 1);
    return parts;
}

// 页面骨架：大标题 + 提示，返回内容布局
QVBoxLayout *makePage(QWidget *page, const QString &title, const QString &hint)
{
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(2, 2, 2, 0);
    layout->setSpacing(0);
    auto *t = new QLabel(title, page);
    t->setObjectName(QStringLiteral("pageTitle"));
    auto *h = new QLabel(hint, page);
    h->setObjectName(QStringLiteral("pageHint"));
    layout->addWidget(t);
    layout->addSpacing(2);
    layout->addWidget(h);
    layout->addSpacing(16);
    return layout;
}

// 分组上方的小标题（iOS 设置的 section header，与行内文字左对齐）
QLabel *makeSectionHeader(QWidget *parent, const QString &text)
{
    auto *label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("sectionHeader"));
    label->setContentsMargins(16, 0, 0, 6);
    return label;
}

// 导航与内容之间的竖向细线（两端渐隐）
class NavDivider : public QWidget
{
public:
    explicit NavDivider(QWidget *parent)
        : QWidget(parent)
    {
        setFixedWidth(1);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const QColor c = glassThemeOf(this).separator;
        QColor clear = c;
        clear.setAlpha(0);
        QLinearGradient g(0, 0, 0, height());
        g.setColorAt(0.0, clear);
        g.setColorAt(0.12, c);
        g.setColorAt(0.88, c);
        g.setColorAt(1.0, clear);
        QPainter p(this);
        p.fillRect(QRectF(0, 0, 1.0 / devicePixelRatioF(), height()), g);
    }
};

QScrollArea *makeScroll(QWidget *parent, QWidget *content)
{
    auto *scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->viewport()->setAutoFillBackground(false);
    content->setObjectName(QStringLiteral("scrollContent"));
    content->setAutoFillBackground(false);
    scroll->setWidget(content);
    return scroll;
}

GlassLineEdit *makeNumberEdit(QWidget *parent, const QString &accessibleName, int width,
                              QValidator *validator)
{
    auto *edit = new GlassLineEdit(parent);
    edit->setAccessibleName(accessibleName);
    edit->setAlignment(Qt::AlignRight);
    edit->setFixedWidth(width);
    validator->setParent(edit);
    edit->setValidator(validator);
    return edit;
}

QLabel *makeUnit(QWidget *parent, const QString &text)
{
    auto *unit = new QLabel(text, parent);
    unit->setObjectName(QStringLiteral("settingDesc"));
    return unit;
}

// 回显自动补正负号：正数带 "+"，负数自带 "-"，0 显示 "0"
QString signedText(int value)
{
    return value > 0 ? QStringLiteral("+") + QString::number(value) : QString::number(value);
}

QString daysBadge(const QDate &date)
{
    const qint64 d = QDate::currentDate().daysTo(date);
    if (d > 0)
        return I18n::textN(QStringLiteral("还有 %1 天"), int(d)).arg(d);
    if (d == 0)
        return TR("就是今天");
    return I18n::textN(QStringLiteral("已过 %1 天"), int(-d)).arg(-d);
}

// 标题栏小图标（矢量，颜色跟随玻璃主题）
class GlyphIcon : public QWidget
{
public:
    GlyphIcon(GlassGlyph glyph, QWidget *parent)
        : QWidget(parent)
        , m_glyph(std::move(glyph))
    {
        setFixedSize(20, 20);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        m_glyph(p, QRectF(rect()).adjusted(1, 1, -1, -1), glassThemeOf(this).text);
    }

private:
    GlassGlyph m_glyph;
};

// 玻璃日历每格日期下的小字：农历节日 / 公历节日 / 节气（强调色），农历初一写月名，其余写农历日
GlassDayNote lunarNote(const QDate &d)
{
    try {
        const tyme::SolarDay sd = tyme::SolarDay::from_ymd(d.year(), d.month(), d.day());
        const tyme::LunarDay ld = sd.get_lunar_day();
        if (const auto f = ld.get_festival())
            return {QString::fromStdString(f->get_name()), true};
        if (const auto f = sd.get_festival())
            return {QString::fromStdString(f->get_name()), true};
        const tyme::SolarTermDay td = sd.get_term_day();
        if (td.get_day_index() == 0)
            return {QString::fromStdString(td.get_solar_term().get_name()), true};
        if (ld.get_day() == 1)
            return {QString::fromStdString(ld.get_lunar_month().get_name()), false};
        return {QString::fromStdString(ld.get_name()), false};
    } catch (...) {
        return {};
    }
}

// 字体选择下拉的字族列表：常用的排前面，然后是能显示中文的，最后是其余（跳过竖排 @ 字体与符号字体）
const QStringList &fontFamilyList()
{
    static QStringList cached;
    if (!cached.isEmpty())
        return cached;
    const QStringList all = QFontDatabase::families();
    const QStringList cjkFamilies = QFontDatabase::families(QFontDatabase::SimplifiedChinese);
    QStringList cjk, latin;
    for (const QString &f : all) {
        if (f.startsWith(u'@') || QFontDatabase::isPrivateFamily(f))
            continue;
        const auto systems = QFontDatabase::writingSystems(f);
        if (systems.isEmpty() || (systems.size() == 1 && systems.first() == QFontDatabase::Symbol))
            continue;
        (cjkFamilies.contains(f) ? cjk : latin).append(f);
    }
    const QStringList preferred = {
        QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei"), QStringLiteral("微软雅黑"),
        QStringLiteral("DengXian"),           QStringLiteral("等线"),            QStringLiteral("SimHei"),
        QStringLiteral("黑体"),               QStringLiteral("KaiTi"),           QStringLiteral("楷体"),
        QStringLiteral("Segoe UI"),           QStringLiteral("Bahnschrift"),     QStringLiteral("Consolas"),
        QStringLiteral("Cascadia Mono"),      QStringLiteral("Arial"),
    };
    QStringList out;
    for (const QString &p : preferred) {
        if (all.contains(p) && !out.contains(p))
            out << p;
    }
    for (const QString &f : cjk) {
        if (!out.contains(f))
            out << f;
    }
    for (const QString &f : latin) {
        if (!out.contains(f))
            out << f;
    }
    cached = out;
    return cached;
}

// 二次确认小窗（液态玻璃；确定按钮是红色有色玻璃）
class ConfirmDialog : public GlassDialog
{
public:
    ConfirmDialog(QWidget *parent, const QString &title, const QString &text, const QString &okText,
                  const QColor &okColor = QColor(0xFF, 0x3B, 0x30), const QSize &size = QSize(420, 220))
        : GlassDialog(parent, size, 26)
    {
        setWindowTitle(title);
        auto *layout = new QVBoxLayout(card());
        layout->setContentsMargins(24, 10, 14, 18);
        layout->setSpacing(0);
        auto *bar = new QWidget(card());
        bar->setFixedHeight(42);
        auto *barLayout = new QHBoxLayout(bar);
        barLayout->setContentsMargins(0, 0, 0, 0);
        auto *titleLabel = new QLabel(title, bar);
        titleLabel->setObjectName(QStringLiteral("dialogTitle"));
        titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *close = new GlassCloseButton(bar);
        connect(close, &QAbstractButton::clicked, this, &QDialog::reject);
        barLayout->addWidget(titleLabel);
        barLayout->addStretch(1);
        barLayout->addWidget(close);
        setDragHandle(bar);
        layout->addWidget(bar);
        layout->addSpacing(6);
        auto *body = new QLabel(text, card());
        body->setObjectName(QStringLiteral("settingName"));
        body->setWordWrap(true);
        body->setContentsMargins(0, 0, 10, 0);
        layout->addWidget(body);
        layout->addStretch(1);
        auto *buttons = new QHBoxLayout;
        buttons->setContentsMargins(0, 0, 8, 0);
        buttons->addStretch(1);
        auto *cancel = new GlassButton(TR("取消"), GlassButton::Subtle, card());
        auto *ok = new GlassButton(okText, GlassButton::Primary, card());
        if (okColor.isValid())
            ok->setColorOverride(okColor);
        buttons->addWidget(cancel);
        buttons->addSpacing(6);
        buttons->addWidget(ok);
        layout->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(ok, &QPushButton::clicked, this, &QDialog::accept);
        if (parent)
            move(parent->frameGeometry().center() - QPoint(width() / 2, height() / 2));
    }
};

// 添加/修改倒计时：同款液态玻璃小窗（它抓到的身后正是设置窗口——玻璃叠玻璃）
class CountdownEditDialog : public GlassDialog
{
public:
    CountdownEditDialog(QWidget *parent, const QString &title, const QString &name, const QDate &date)
        : GlassDialog(parent, QSize(400, 262), 26)
    {
        setWindowTitle(title);
        auto *layout = new QVBoxLayout(card());
        layout->setContentsMargins(22, 10, 14, 18);
        layout->setSpacing(0);

        auto *bar = new QWidget(card());
        bar->setFixedHeight(42);
        auto *barLayout = new QHBoxLayout(bar);
        barLayout->setContentsMargins(0, 0, 0, 0);
        auto *titleLabel = new QLabel(title, bar);
        titleLabel->setObjectName(QStringLiteral("dialogTitle"));
        titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *close = new GlassCloseButton(bar);
        connect(close, &QAbstractButton::clicked, this, &QDialog::reject);
        barLayout->addWidget(titleLabel);
        barLayout->addStretch(1);
        barLayout->addWidget(close);
        setDragHandle(bar);
        layout->addWidget(bar);
        layout->addSpacing(8);

        auto *form = new QGridLayout;
        form->setContentsMargins(0, 0, 8, 0);
        form->setHorizontalSpacing(14);
        form->setVerticalSpacing(10);
        auto *nameLabel = new QLabel(TR("事件名称"), card());
        nameLabel->setObjectName(QStringLiteral("settingName"));
        m_name = new GlassLineEdit(card());
        m_name->setMaxLength(20);
        m_name->setPlaceholderText(TR("例如：期末考试"));
        m_name->setText(name);
        auto *dateLabel = new QLabel(TR("日期"), card());
        dateLabel->setObjectName(QStringLiteral("settingName"));
        // 新的玻璃日期框：点开是自绘玻璃日历（附农历 / 节气 / 节日）；没有上下微调（滚轮 / 方向键不改日期）
        m_date = new GlassDateEdit(date, card());
        m_date->setDayAnnotator(lunarNote);
        form->addWidget(nameLabel, 0, 0);
        form->addWidget(m_name, 0, 1);
        form->addWidget(dateLabel, 1, 0);
        form->addWidget(m_date, 1, 1);
        layout->addLayout(form);
        layout->addStretch(1);

        auto *buttons = new QHBoxLayout;
        buttons->setContentsMargins(0, 0, 8, 0);
        buttons->addStretch(1);
        auto *cancel = new GlassButton(TR("取消"), GlassButton::Subtle, card());
        auto *ok = new GlassButton(TR("确定"), GlassButton::Primary, card());
        buttons->addWidget(cancel);
        buttons->addSpacing(6);
        buttons->addWidget(ok);
        layout->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(ok, &QPushButton::clicked, this, [this] { tryAccept(); });

        if (parent)
            move(parent->frameGeometry().center() - QPoint(width() / 2, height() / 2));
        m_name->setFocus();
        if (!name.isEmpty())
            m_name->selectAll();
    }

    QString name() const { return m_name->text().trimmed(); }
    QDate date() const { return m_date->date(); }

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            tryAccept();
            return;
        }
        GlassDialog::keyPressEvent(event);
    }

private:
    void tryAccept()
    {
        // 名称为空：窗口摇头提示，而不是像以前那样“确定了却什么都没发生”
        if (name().isEmpty()) {
            shake();
            m_name->setFocus();
            return;
        }
        accept();
    }

    GlassLineEdit *m_name = nullptr;
    GlassDateEdit *m_date = nullptr;
};

// 一行“名称 + 当前值 / 说明 + 滑块”（透明度页的时钟不透明度、液态玻璃页的各项参数）。
// 滑块两端各留 GlassSlider::kPad 给抬起的透镜和橡皮筋：行边距收小、文字另补回来，
// 旋钮停在两端时外沿正好与上面的文字左右对齐（左 16、右 14）
struct SliderRow
{
    GlassRow *row = nullptr;
    GlassSlider *slider = nullptr;
    QLabel *value = nullptr;
};

SliderRow makeSliderRow(QWidget *parent, const QString &name, const QString &desc, int minimum, int maximum)
{
    SliderRow r;
    r.row = new GlassRow(parent);
    auto *layout = new QVBoxLayout(r.row);
    layout->setContentsMargins(16 - 12, 10, 14 - 12, 6);
    layout->setSpacing(2);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(12, 0, 12, 0);
    auto *text = new QVBoxLayout;
    text->setSpacing(3);
    auto *nameLabel = new QLabel(name, r.row);
    nameLabel->setObjectName(QStringLiteral("settingName"));
    text->addWidget(nameLabel);
    if (!desc.isEmpty()) {
        auto *descLabel = new QLabel(desc, r.row);
        descLabel->setObjectName(QStringLiteral("settingDesc"));
        descLabel->setWordWrap(true);
        text->addWidget(descLabel);
    }
    head->addLayout(text, 1);
    r.value = new QLabel(r.row);
    r.value->setObjectName(QStringLiteral("settingName"));
    r.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    r.value->setMinimumWidth(48);
    head->addWidget(r.value, 0, Qt::AlignVCenter);
    layout->addLayout(head);
    r.slider = new GlassSlider(r.row);
    r.slider->setAccessibleName(name);
    r.slider->setRange(minimum, maximum);
    layout->addWidget(r.slider);
    return r;
}

// “液态玻璃”页顶部的预览：一张彩色“壁纸”上的玻璃数字，参数一变就按时钟同一套光学重画
class GlassPreview : public QWidget
{
public:
    explicit GlassPreview(QWidget *parent)
        : QWidget(parent)
    {
        setFixedHeight(116);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void setParams(const AppSettings::GlassParams &p)
    {
        if (p == m_params && !m_cache.isNull())
            return;
        m_params = p;
        m_cache = QImage();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const qreal dpr = devicePixelRatioF();
        const QSize phys(std::max(8, qRound(width() * dpr)), std::max(8, qRound(height() * dpr)));
        if (m_cache.size() != phys)
            m_cache = QImage();
        if (m_cache.isNull())
            rebuild(phys, dpr);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), 12, 12);
        p.setClipPath(clip);
        p.drawImage(QRectF(rect()), m_cache);
    }

private:
    void rebuild(const QSize &phys, qreal dpr)
    {
        // 壁纸：天蓝 → 紫 → 橙的渐变，叠几条斜纹和两团柔光（看得出折射、色散与磨砂）
        QImage wall(phys, QImage::Format_RGB32);
        {
            QPainter w(&wall);
            w.setRenderHint(QPainter::Antialiasing);
            QLinearGradient g(0, 0, phys.width(), phys.height());
            g.setColorAt(0.0, QColor(0x2E, 0x8B, 0xE6));
            g.setColorAt(0.5, QColor(0x8E, 0x5C, 0xE0));
            g.setColorAt(1.0, QColor(0xF2, 0x8C, 0x3C));
            w.fillRect(wall.rect(), g);
            w.setPen(Qt::NoPen);
            QRadialGradient a(QPointF(phys.width() * 0.22, phys.height() * 0.30), phys.height() * 0.55);
            a.setColorAt(0.0, QColor(255, 255, 255, 120));
            a.setColorAt(1.0, QColor(255, 255, 255, 0));
            w.setBrush(a);
            w.drawRect(wall.rect());
            QRadialGradient b(QPointF(phys.width() * 0.80, phys.height() * 0.85), phys.height() * 0.6);
            b.setColorAt(0.0, QColor(255, 220, 120, 130));
            b.setColorAt(1.0, QColor(255, 220, 120, 0));
            w.setBrush(b);
            w.drawRect(wall.rect());
            w.setPen(QPen(QColor(255, 255, 255, 70), std::max(1.0, 3.0 * dpr)));
            for (int x = -phys.height(); x < phys.width(); x += qRound(22 * dpr))
                w.drawLine(QPointF(x, phys.height()), QPointF(x + phys.height(), 0));
        }
        QFont font(QStringLiteral("Segoe UI"));
        font.setWeight(QFont::Black);
        font.setPixelSize(qRound(phys.height() * 0.66));
        const std::vector<float> cover =
            ClockGlyphs::coverField(QStringLiteral("12:45"), font, phys.width(), phys.height(), Qt::AlignCenter, true);
        const double px = font.pixelSize() / dpr;
        const LiquidLens::FieldStyle st = ClockGlyphs::glassTimeStyle(m_params, px, false);
        QImage behind = wall;
        const int blur = ClockGlyphs::glassFrostRadius(m_params, dpr);
        if (blur >= 1)
            GlassBackdrop::boxBlur(behind, blur, 3);
        const QImage glass = LiquidLens::renderField(cover, phys.width(), phys.height(), behind, st, dpr);
        m_cache = wall.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter c(&m_cache);
        c.drawImage(QRect(QPoint(0, 0), phys), glass);
    }

    AppSettings::GlassParams m_params;
    QImage m_cache;
};

// 选城市对话框里的搜索结果列表（自绘：名称 + 省份 / 国家；单击选中，双击确定）
class CityList : public QWidget
{
public:
    explicit CityList(QWidget *parent)
        : QWidget(parent)
    {
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(kRowH);
    }

    void setPlaces(const QVector<Weather::Place> &places)
    {
        m_places = places;
        m_selected = places.isEmpty() ? -1 : 0;
        m_hover = -1;
        setFixedHeight(std::max(1, int(places.size())) * kRowH);
        update();
        if (onSelect)
            onSelect();
    }
    int selected() const { return m_selected; }
    Weather::Place place() const { return m_places.value(m_selected); }
    std::function<void()> onSelect, onActivate;

protected:
    void paintEvent(QPaintEvent *) override
    {
        const GlassTheme &t = glassThemeOf(this);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QFont nameFont = font();
        nameFont.setPixelSize(13);
        nameFont.setWeight(QFont::DemiBold);
        QFont subFont = font();
        subFont.setPixelSize(11);
        for (int i = 0; i < m_places.size(); ++i) {
            const QRectF r(2, i * kRowH + 2, width() - 4, kRowH - 4);
            const bool sel = i == m_selected;
            if (sel) {
                QPainterPath path;
                path.addRoundedRect(r, 9, 9);
                p.fillPath(path, t.accent);
            } else if (i == m_hover) {
                QPainterPath path;
                path.addRoundedRect(r, 9, 9);
                p.fillPath(path, t.hoverFill);
            }
            const Weather::Place &pl = m_places[i];
            QString name = pl.name, region = pl.region;
            if (I18n::isTraditional()) {
                name = I18n::toTraditional(name);
                region = I18n::toTraditional(region);
            }
            p.setFont(nameFont);
            p.setPen(sel ? QColor(Qt::white) : t.text);
            p.drawText(QRectF(r.left() + 12, r.top() + 3, r.width() - 24, r.height() / 2.0), Qt::AlignLeft | Qt::AlignBottom, name);
            p.setFont(subFont);
            QColor sub = sel ? QColor(255, 255, 255, 210) : t.textSecondary;
            p.setPen(sub);
            const QString source = pl.provider == QLatin1String("cma") ? TR("中国气象局") : QStringLiteral("Open-Meteo");
            p.drawText(QRectF(r.left() + 12, r.center().y() + 1, r.width() - 24, r.height() / 2.0 - 3),
                       Qt::AlignLeft | Qt::AlignTop, region.isEmpty() ? source : region + QStringLiteral(" · ") + source);
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int i = int(e->position().y()) / kRowH;
        const int h = (i >= 0 && i < m_places.size()) ? i : -1;
        if (h != m_hover) {
            m_hover = h;
            update();
        }
    }
    void leaveEvent(QEvent *) override
    {
        m_hover = -1;
        update();
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        const int i = int(e->position().y()) / kRowH;
        if (i >= 0 && i < m_places.size()) {
            m_selected = i;
            update();
            if (onSelect)
                onSelect();
        }
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        mousePressEvent(e);
        if (m_selected >= 0 && onActivate)
            onActivate();
    }

private:
    static constexpr int kRowH = 46;
    QVector<Weather::Place> m_places;
    int m_selected = -1;
    int m_hover = -1;
};

// 选择天气城市：输入城市名（中文 / 拼音 / 英文）即搜，中国的城市来自中国气象局的站点，国外来自 Open-Meteo；
// 也可以改回“自动定位”
class CityPickerDialog : public GlassDialog
{
public:
    explicit CityPickerDialog(QWidget *parent)
        : GlassDialog(parent, QSize(460, 470), 26)
    {
        setWindowTitle(TR("选择城市"));
        auto *layout = new QVBoxLayout(card());
        layout->setContentsMargins(22, 10, 14, 18);
        layout->setSpacing(0);
        auto *bar = new QWidget(card());
        bar->setFixedHeight(42);
        auto *barLayout = new QHBoxLayout(bar);
        barLayout->setContentsMargins(0, 0, 0, 0);
        auto *titleLabel = new QLabel(TR("选择城市"), bar);
        titleLabel->setObjectName(QStringLiteral("dialogTitle"));
        titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *close = new GlassCloseButton(bar);
        connect(close, &QAbstractButton::clicked, this, &QDialog::reject);
        barLayout->addWidget(titleLabel);
        barLayout->addStretch(1);
        barLayout->addWidget(close);
        setDragHandle(bar);
        layout->addWidget(bar);
        layout->addSpacing(6);

        m_search = new GlassLineEdit(card());
        m_search->setPlaceholderText(TR("输入城市名，如 杭州 / hangzhou / London"));
        m_search->setContentsMargins(0, 0, 8, 0);
        layout->addWidget(m_search);
        layout->addSpacing(6);
        m_hint = new QLabel(TR("中国的城市使用中国气象局的数据，其他地区使用 Open-Meteo"), card());
        m_hint->setObjectName(QStringLiteral("settingDesc"));
        m_hint->setWordWrap(true);
        m_hint->setContentsMargins(4, 0, 8, 0);
        layout->addWidget(m_hint);
        layout->addSpacing(8);

        auto *listHost = new QWidget;
        auto *listLayout = new QVBoxLayout(listHost);
        listLayout->setContentsMargins(0, 0, 6, 0);
        listLayout->setSpacing(0);
        m_list = new CityList(listHost);
        listLayout->addWidget(m_list);
        listLayout->addStretch(1);
        layout->addWidget(makeScroll(card(), listHost), 1);
        layout->addSpacing(10);

        auto *buttons = new QHBoxLayout;
        buttons->setContentsMargins(0, 0, 8, 0);
        auto *autoButton = new GlassButton(TR("改用自动定位"), GlassButton::Ghost, card());
        autoButton->setGlyph(GlassGlyphs::recenter());
        buttons->addWidget(autoButton);
        buttons->addStretch(1);
        auto *cancel = new GlassButton(TR("取消"), GlassButton::Subtle, card());
        m_ok = new GlassButton(TR("确定"), GlassButton::Primary, card());
        m_ok->setEnabled(false);
        buttons->addWidget(cancel);
        buttons->addSpacing(6);
        buttons->addWidget(m_ok);
        layout->addLayout(buttons);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(m_ok, &QPushButton::clicked, this, [this] {
            if (m_list->selected() >= 0)
                accept();
        });
        connect(autoButton, &QPushButton::clicked, this, [this] {
            m_auto = true;
            accept();
        });
        m_list->onSelect = [this] { m_ok->setEnabled(m_list->selected() >= 0); };
        m_list->onActivate = [this] { accept(); };

        // 打字停顿 0.35 秒就搜（回车立即搜）
        m_debounce.setSingleShot(true);
        m_debounce.setInterval(350);
        connect(&m_debounce, &QTimer::timeout, this, [this] { runSearch(); });
        connect(m_search, &QLineEdit::textEdited, this, [this] { m_debounce.start(); });
        connect(m_search, &QLineEdit::returnPressed, this, [this] {
            m_debounce.stop();
            runSearch();
        });
        if (parent)
            move(parent->frameGeometry().center() - QPoint(width() / 2, height() / 2));
        m_search->setFocus();
    }

    bool useAuto() const { return m_auto; }
    Weather::Place place() const { return m_list->place(); }

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            return; // 回车交给搜索框（搜索），不关闭对话框
        GlassDialog::keyPressEvent(event);
    }

private:
    void runSearch()
    {
        const QString q = m_search->text().trimmed();
        const int seq = ++m_seq;
        if (q.isEmpty()) {
            m_list->setPlaces({});
            m_hint->setText(TR("中国的城市使用中国气象局的数据，其他地区使用 Open-Meteo"));
            return;
        }
        m_hint->setText(TR("正在搜索…"));
        Weather::Service::instance()->search(q, this, [this, seq, q](const QVector<Weather::Place> &places, bool networkError) {
            if (seq != m_seq)
                return; // 已经又输入了别的
            m_list->setPlaces(places);
            if (networkError)
                m_hint->setText(TR("搜索失败：连不上天气服务，请检查网络后再试"));
            else
                m_hint->setText(places.isEmpty() ? TR("没有找到“%1”，换个写法试试").arg(q)
                                                 : I18n::textN(QStringLiteral("找到 %1 个地点"), int(places.size())).arg(places.size()));
        });
    }

    GlassLineEdit *m_search = nullptr;
    QLabel *m_hint = nullptr;
    CityList *m_list = nullptr;
    GlassButton *m_ok = nullptr;
    QTimer m_debounce;
    int m_seq = 0;
    bool m_auto = false;
};

// 本次构建的日期（编译器的 __DATE__：“Dec 11 2026”）
QDate buildDate()
{
    return QLocale::c().toDate(QString::fromLatin1(__DATE__).simplified(), QStringLiteral("MMM d yyyy"));
}

} // namespace

SettingsDialog::SettingsDialog(QWidget *dragWindow, QWidget *parent)
    : GlassDialog(parent, kCardSize, kCardRadius)
    , m_dragWindow(dragWindow)
{
    // 实时玻璃恒开（不再提供开关）：身后放视频玻璃里也跟着动；本窗口因此对截图 / 录屏不可见
    setLiveGlass(true);

    auto *cardLayout = new QVBoxLayout(card());
    cardLayout->setContentsMargins(0, 0, 0, 0);
    cardLayout->setSpacing(0);
    // “关于”页的图标彩蛋与检查更新：状态跨页面重建（切换语言）保留，所以挂在窗口上
    m_iconEgg = new AboutIconEgg(this);
    m_updater = new Updater(this);
    connect(m_updater, &Updater::changed, this, &SettingsDialog::refreshUpdateRow);
    connect(m_updater, &Updater::updateAvailable, this, &SettingsDialog::promptUpdate, Qt::QueuedConnection);
    buildContent(0); // 默认停留在“启动”

    // 数值编辑框“点击框外即提交”：应用级过滤器，所有鼠标按下先过一遍提交
    qApp->installEventFilter(this);
    connect(&m_clickWatch, &QTimer::timeout, this, &SettingsDialog::watchBlockedClick);

    // 除 Esc / × 外也支持 Ctrl+W 关闭
    auto *closeShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+W")), this);
    connect(closeShortcut, &QShortcut::activated, this, &QDialog::reject);

    // 居中到鼠标所在屏幕
    QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (screen) {
        const QRect avail = screen->availableGeometry();
        move(avail.center() - QPoint(width() / 2, height() / 2));
    }
}

// 整个窗口内容（标题栏 + 导航 + 各页）都建在 m_content 里：切换语言时整块重建，窗口本身不动
void SettingsDialog::buildContent(int row)
{
    setWindowTitle(TR("设置"));
    for (auto &list : m_reloaders)
        list.clear();
    m_content = new QWidget(card());
    auto *contentLayout = new QVBoxLayout(m_content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->setSpacing(0);

    // 标题栏（无边框窗口的拖动区）
    m_titleBar = new QWidget(m_content);
    m_titleBar->setFixedHeight(54);
    auto *barLayout = new QHBoxLayout(m_titleBar);
    barLayout->setContentsMargins(22, 6, 14, 0);
    barLayout->setSpacing(9);
    auto *title = new QLabel(TR("设置"), m_titleBar);
    title->setObjectName(QStringLiteral("dialogTitle"));
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_closeButton = new GlassCloseButton(m_titleBar);
    connect(m_closeButton, &QAbstractButton::clicked, this, &QDialog::reject);
    barLayout->addWidget(new GlyphIcon(GlassGlyphs::gear(), m_titleBar));
    barLayout->addWidget(title);
    barLayout->addStretch(1);
    barLayout->addWidget(m_closeButton);
    setDragHandle(m_titleBar);
    contentLayout->addWidget(m_titleBar);

    // 主体：左侧导航 + 右侧内容页（按导航顺序直接追加，页序 = 导航序）
    auto *body = new QWidget(m_content);
    auto *bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(14, 0, 18, 18);
    bodyLayout->setSpacing(0);
    m_nav = new GlassNav(body);
    m_nav->addItem(TR("启动"), GlassNav::IconPower);
    m_nav->addItem(TR("时间"), GlassNav::IconClock);
    m_nav->addItem(TR("外观"), GlassNav::IconAppearance);
    m_nav->addItem(TR("液态玻璃"), GlassNav::IconGlass);
    m_nav->addItem(TR("文字"), GlassNav::IconText);
    m_nav->addItem(TR("透明度"), GlassNav::IconDrop);
    m_nav->addItem(TR("课程表"), GlassNav::IconCalendar);
    m_nav->addItem(TR("倒计时"), GlassNav::IconHourglass);
    m_nav->addItem(TR("日志"), GlassNav::IconLog);
    m_nav->addItem(TR("重置"), GlassNav::IconReset);
    m_nav->addItem(TR("关于"), GlassNav::IconInfo);
    bodyLayout->addWidget(m_nav);
    bodyLayout->addSpacing(12);
    bodyLayout->addWidget(new NavDivider(body));
    bodyLayout->addSpacing(22);

    m_pages = new QStackedWidget(body);
    m_pages->addWidget(buildStartPage());
    m_pages->addWidget(buildTimePage());
    m_pages->addWidget(buildAppearancePage());
    m_pages->addWidget(buildGlassPage());
    m_pages->addWidget(buildTextPage());
    m_pages->addWidget(buildTransparencyPage());
    m_pages->addWidget(buildSchedulePage());
    m_pages->addWidget(buildCountdownPage());
    m_pages->addWidget(buildLogsPage());
    m_pages->addWidget(buildResetPage());
    m_pages->addWidget(buildAboutPage());
    bodyLayout->addWidget(m_pages, 1);
    contentLayout->addWidget(body, 1);
    card()->layout()->addWidget(m_content);

    m_nav->setCurrentRow(row); // 新建的导航此刻还没显示：胶囊直接落位，不滑动
    m_pages->setCurrentIndex(row);
    connect(m_nav, &GlassNav::currentRowChanged, this, [this](int r) { switchPage(r); });
    refreshPriorityState();
    refreshCountdownList();
}

// 切换语言：整块内容按新语言重建，停在原来那一页；旧内容里的控件指针先作废——
// 应用级事件过滤器（点击框外提交数值）在重建前后随时可能用到它们
void SettingsDialog::retranslate()
{
    const int row = m_nav ? m_nav->currentRow() : 0;
    m_rateEdit = m_durationEdit = m_offsetEdit = nullptr;
    for (QLineEdit *&e : m_fontSizeEdits)
        e = nullptr;
    m_refreshAlignState = nullptr;
    if (QWidget *old = m_content) {
        m_content = nullptr;
        card()->layout()->removeWidget(old);
        old->hide();
        old->deleteLater(); // 触发切换的下拉框还在调用栈上：延后析构
    }
    buildContent(row);
    if (m_refreshAlignState)
        m_refreshAlignState();
    applyTheme(); // 样式表 / 弹层身后的内容层随新内容刷新
    if (isVisible())
        jellyIn(m_content, 10.0, 0.985);
}

// 关闭设置窗口：整窗化作粒子随风消散（鸿蒙式，与退出时钟同一套粒子引擎）。
// 窗口此刻的样子由覆盖窗接管，原窗口立即关闭——不必等粒子飞完
void SettingsDialog::done(int r)
{
    if (!isVisible() || m_dissolving || m_plainClose) {
        GlassDialog::done(r); // 不可见 / 已在消散 / 要切换精简模式：普通的果冻收起
        return;
    }
    m_dissolving = true;
    m_clickWatch.stop();
    // 前沿从关闭按钮那一侧扫向窗口另一端，粒子顺风飘走
    const QPoint origin = m_closeButton ? m_closeButton->mapToGlobal(m_closeButton->rect().center())
                                        : card()->mapToGlobal(card()->rect().topRight());
    QList<QWidget *> sources{this};
    if (QWidget *falling = m_iconEgg ? m_iconEgg->fallingWindow() : nullptr)
        sources << falling; // 掉出去的图标一起化作粒子
    ParticleDissolve::run(sources, origin, nullptr, 2.0);
    QDialog::done(r); // 跳过玻璃窗的果冻收起：画面已交给粒子
}

SettingsDialog::~SettingsDialog()
{
    qApp->removeEventFilter(this);
}

void SettingsDialog::switchPage(int row)
{
    const int old = m_pages->currentIndex();
    m_pages->setCurrentIndex(row);
    // 新页从导航移动方向弹入（往下切从下方弹上来，往上切从上方落下）；
    // 按住胶囊上下拖动时一路连续换页，弹入幅度收小，不至于晃眼
    if (old >= 0 && old != row && isVisible()) {
        if (m_nav->isDragging())
            jellyIn(m_pages->currentWidget(), row > old ? 12.0 : -12.0, 0.985);
        else
            jellyIn(m_pages->currentWidget(), row > old ? 26.0 : -26.0, 0.965);
    }
}

// —— 启动 ——————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildStartPage()
{
    auto *page = new QWidget;
    auto *layout = makePage(page, TR("启动"), TR("管理时钟的启动行为"));
    auto *group = new GlassGroup(page);

    // 开机自启动 + 左侧“高优先级”按钮：未开启自启动时按钮置灰；开启后点击弹 UAC，
    // 创建登录时以最高权限启动的计划任务（此时 Run 键移除以免重复启动）
    RowParts autoRow = makeRow(group, TR("开机自启动"), TR("登录 Windows 后自动启动时钟"));
    m_autoStartDesc = autoRow.desc;
    m_priorityButton = new GlassButton(TR("设置高优先级"), GlassButton::Ghost, autoRow.row);
    m_priorityButton->setGlyph(GlassGlyphs::shield());
    connect(m_priorityButton, &QPushButton::clicked, this, [this] {
        const bool wasHigh = isHighPriorityEnabled();
        m_priorityButton->setEnabled(false);
        m_priorityButton->setBusy(true);
        m_priorityButton->repaint();
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        const bool ok = wasHigh ? disableHighPriority(true) : enableHighPriority();
        QGuiApplication::restoreOverrideCursor();
        m_priorityButton->setBusy(false);
        refreshPriorityState();
        if (ok) {
            showToast();
        } else {
            showToast(TR("操作未完成：需要管理员权限"), true);
            shake();
        }
    });
    autoRow.layout->addWidget(m_priorityButton, 0, Qt::AlignVCenter);

    m_autoStartBox = new LiquidSwitch(autoRow.row);
    m_autoStartBox->setAccessibleName(TR("开机自启动"));
    connect(m_autoStartBox, &QCheckBox::toggled, this, [this](bool enabled) {
        if (enabled) {
            setAutoStartEnabled(true);
            refreshPriorityState();
            showToast();
            return;
        }
        // 关闭开机自启动：高优先级任务必须一并撤掉，否则程序仍会随登录启动
        bool ok = true;
        if (isHighPriorityEnabled()) {
            QGuiApplication::setOverrideCursor(Qt::WaitCursor);
            ok = disableHighPriority(false);
            QGuiApplication::restoreOverrideCursor();
        }
        if (!isHighPriorityEnabled())
            setAutoStartEnabled(false);
        refreshPriorityState(); // UAC 被取消时开关会自己弹回“开”
        if (ok) {
            showToast();
        } else {
            showToast(TR("无法移除高优先级任务：需要管理员权限"), true);
            shake();
        }
    });
    autoRow.layout->addWidget(m_autoStartBox, 0, Qt::AlignVCenter);
    group->addRow(autoRow.row);

    // 默认对齐方式 + “立即更改”
    RowParts alignRow = makeRow(group, TR("默认对齐方式"), TR("启动时钟时的对齐方式"));
    auto *alignCombo = new GlassCombo(alignRow.row);
    alignCombo->setAccessibleName(TR("默认对齐方式"));
    alignCombo->setFixedWidth(170); // “右上（默认）”等长文案与箭头不重合
    alignCombo->setPopupMinWidth(170);
    const QStringList alignments = {
        QStringLiteral("上次位置"),
        QStringLiteral("左上"), QStringLiteral("左中"), QStringLiteral("左下"),
        QStringLiteral("中上"), QStringLiteral("中心"), QStringLiteral("中下"),
        QStringLiteral("右上"), QStringLiteral("右中"), QStringLiteral("右下"),
    };
    for (const QString &name : alignments)
        alignCombo->addItem(I18n::text(name), name); // 显示译名，数据仍是简体键
    {
        const QSignalBlocker blocker(alignCombo);
        const int at = alignCombo->findData(AppSettings::defaultAlignment());
        if (at >= 0)
            alignCombo->setCurrentIndex(at);
    }

    // 立即更改：把正在运行的时钟立刻按所选对齐方式重新摆位（无需重启）。
    // 时钟已在该位置时置灰；被右键菜单临时改过或拖动过才可点
    auto *applyButton = new GlassButton(TR("立即更改"), GlassButton::Ghost, alignRow.row);
    applyButton->setGlyph(GlassGlyphs::refresh());
    auto refreshAlignState = [this, alignCombo, applyButton] {
        const QString selected = alignCombo->currentData().toString();
        // “上次位置”模式：立即更改永不可点（该选择在切换下拉时即写入存储）
        const bool inPlace = (selected == QStringLiteral("上次位置"))
                                 ? true
                                 : (m_alignmentChecker ? m_alignmentChecker(selected)
                                                       : selected == AppSettings::defaultAlignment());
        applyButton->setEnabled(!inPlace);
        // “（默认）”后缀跟随当前选中项
        for (int i = 0; i < alignCombo->count(); ++i) {
            const QString base = alignCombo->itemData(i).toString();
            alignCombo->setItemText(i, base == selected ? I18n::text(base) + TR("（默认）") : I18n::text(base));
        }
    };
    refreshAlignState(); // 先按默认值初始化一次；显示时用已注入的 checker 再刷新
    m_refreshAlignState = refreshAlignState;
    addReloader(AppSettings::SectionStartup, [alignCombo, refreshAlignState] {
        {
            const QSignalBlocker blocker(alignCombo);
            const int at = alignCombo->findData(AppSettings::defaultAlignment());
            alignCombo->setCurrentIndex(at >= 0 ? at : 0);
        }
        refreshAlignState();
    });
    connect(alignCombo, &QComboBox::currentIndexChanged, this, [this, alignCombo, refreshAlignState](int idx) {
        // 选中即写入存储（含“上次位置”与九宫格全部项）——不依赖“立即更改”确认
        AppSettings::setDefaultAlignment(alignCombo->itemData(idx).toString());
        refreshAlignState();
        showToast();
    });
    connect(applyButton, &QPushButton::clicked, this, [this, alignCombo, refreshAlignState] {
        const QString name = alignCombo->currentData().toString();
        if (name == QStringLiteral("上次位置")) {
            refreshAlignState();
            return;
        }
        if (m_alignmentApplier)
            m_alignmentApplier(name);
        refreshAlignState(); // 时钟摆到位之后再刷新（此前 checker 比较的仍是旧位置）
        showToast();
    });
    alignRow.layout->addWidget(applyButton, 0, Qt::AlignVCenter);
    alignRow.layout->addWidget(alignCombo, 0, Qt::AlignVCenter);
    group->addRow(alignRow.row);
    layout->addWidget(group);
    layout->addStretch(1);
    return page;
}

// —— 时间 ——————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildTimePage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("时间"), TR("管理时间设置"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0); // 右侧留滚动条空间
    rows->setSpacing(14);
    auto *offsetGroup = new GlassGroup(content);
    auto *netGroup = new GlassGroup(content);

    // 上下课时间补偿（±600 秒，回显带正负号）
    RowParts offsetRow = makeRow(offsetGroup, TR("上下课时间补偿"), TR("正数提前，负数延后"));
    m_offsetEdit = makeNumberEdit(offsetRow.row, TR("上下课时间补偿"), 88,
                                  new QIntValidator(-600, 600));
    m_offsetEdit->setText(signedText(qRound(AppSettings::timeOffsetSeconds())));
    connect(m_offsetEdit, &QLineEdit::editingFinished, this, [this] { commitOffsetEdit(); });
    offsetRow.layout->addWidget(m_offsetEdit, 0, Qt::AlignVCenter);
    offsetRow.layout->addWidget(makeUnit(offsetRow.row, QStringLiteral("s")), 0, Qt::AlignVCenter);
    offsetGroup->addRow(offsetRow.row);
    rows->addWidget(offsetGroup);

    // 跟随系统时间（开 = 时钟直接用本地系统时间，下面三行置灰）
    RowParts followRow = makeRow(netGroup, TR("跟随系统时间"), TR("与系统时间同步"));
    m_followBox = new LiquidSwitch(followRow.row);
    m_followBox->setAccessibleName(TR("跟随系统时间"));
    {
        const QSignalBlocker blocker(m_followBox);
        m_followBox->setChecked(AppSettings::followSystemTime());
    }
    followRow.layout->addWidget(m_followBox, 0, Qt::AlignVCenter);
    netGroup->addRow(followRow.row);

    // 时间服务器
    RowParts serverRow = makeRow(netGroup, TR("时间服务器"), TR("设置时间同步网站"));
    m_serverCombo = new GlassCombo(serverRow.row);
    m_serverCombo->setAccessibleName(TR("时间服务器"));
    m_serverCombo->setFixedWidth(170);
    m_serverCombo->setPopupMinWidth(220);
    for (const QString &vendor : AppSettings::timeServerVendors())
        m_serverCombo->addItem(I18n::text(vendor), vendor);
    {
        const QSignalBlocker blocker(m_serverCombo);
        m_serverCombo->setCurrentIndex(std::max(0, m_serverCombo->findData(AppSettings::timeServerVendor())));
    }
    connect(m_serverCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        AppSettings::setTimeServerVendor(m_serverCombo->itemData(index).toString());
        if (m_timeConfigChanged)
            m_timeConfigChanged();
        showToast();
    });
    serverRow.layout->addWidget(m_serverCombo, 0, Qt::AlignVCenter);
    netGroup->addRow(serverRow.row);

    // 立即同步：按钮内转圈表示进行中（不再用全局等待光标——旧实现里设置窗口
    // 在请求返回前被关掉的话，回调随窗口作废，restoreOverrideCursor 永远不会执行，
    // 整个程序的光标从此卡成沙漏）
    RowParts syncRow = makeRow(netGroup, TR("立即同步"), TR("立即从网站上拉取当前时间"));
    m_syncButton = new GlassButton(TR("立即同步"), GlassButton::Ghost, syncRow.row);
    m_syncButton->setGlyph(GlassGlyphs::refresh());
    m_syncButton->setOutlined(true);
    connect(m_syncButton, &QPushButton::clicked, this, [this] {
        if (m_syncButton->isBusy())
            return;
        m_syncButton->setBusy(true);
        TimeSync::fetchUtc(AppSettings::timeServerVendor(), this, [this](bool ok, const QDateTime &utc) {
            m_syncButton->setBusy(false);
            if (!ok) {
                Log::warning("time", QStringLiteral("sync with %1 failed").arg(AppSettings::timeServerVendor()));
                showToast(TR("同步失败：无法连接所选时间服务器"), true);
                shake();
                return;
            }
            if (m_timeSyncCommit)
                m_timeSyncCommit(utc);
            showToast(TR("同步成功"));
        });
    });
    syncRow.layout->addWidget(m_syncButton, 0, Qt::AlignVCenter);
    netGroup->addRow(syncRow.row);

    // 时区
    RowParts tzRow = makeRow(netGroup, TR("时区"), TR("设置时钟时区"));
    m_tzCombo = new GlassCombo(tzRow.row);
    m_tzCombo->setAccessibleName(TR("时区"));
    m_tzCombo->setFixedWidth(230);
    m_tzCombo->setPopupMinWidth(390); // 完整时区显示名很长
    for (const auto &entry : AppSettings::timeZoneTable())
        m_tzCombo->addItem(I18n::timeZoneName(entry.display, entry.iana), entry.display);
    {
        const QSignalBlocker blocker(m_tzCombo);
        const int at = m_tzCombo->findData(AppSettings::clockTimeZone());
        if (at >= 0)
            m_tzCombo->setCurrentIndex(at);
    }
    connect(m_tzCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        AppSettings::setClockTimeZone(m_tzCombo->itemData(index).toString());
        if (m_timeConfigChanged)
            m_timeConfigChanged();
        showToast();
    });
    tzRow.layout->addWidget(m_tzCombo, 0, Qt::AlignVCenter);
    netGroup->addRow(tzRow.row);
    rows->addWidget(netGroup);
    rows->addStretch(1);

    // 跟随系统开启 → 服务器 / 立即同步 / 时区三张卡片置灰不可点
    const auto applyDimmed = [serverRow, syncRow, tzRow](bool dim) {
        for (GlassRow *row : {serverRow.row, syncRow.row, tzRow.row})
            row->setEnabled(!dim);
    };
    applyDimmed(AppSettings::followSystemTime());
    connect(m_followBox, &QCheckBox::toggled, this, [this, applyDimmed](bool enabled) {
        AppSettings::setFollowSystemTime(enabled);
        applyDimmed(enabled);
        if (m_timeConfigChanged)
            m_timeConfigChanged();
        showToast();
    });
    addReloader(AppSettings::SectionTime, [this, applyDimmed] {
        m_offsetEdit->setText(signedText(qRound(AppSettings::timeOffsetSeconds())));
        {
            const QSignalBlocker blocker(m_followBox);
            m_followBox->setChecked(AppSettings::followSystemTime());
        }
        applyDimmed(AppSettings::followSystemTime());
        {
            const QSignalBlocker blocker(m_serverCombo);
            m_serverCombo->setCurrentIndex(std::max(0, m_serverCombo->findData(AppSettings::timeServerVendor())));
        }
        {
            const QSignalBlocker blocker(m_tzCombo);
            const int at = m_tzCombo->findData(AppSettings::clockTimeZone());
            if (at >= 0)
                m_tzCombo->setCurrentIndex(at);
        }
    });

    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

// —— 外观 ——————————————————————————————————————————————————————————————
// 显示方式（时间 / 其余详细信息各自选）、高对比度配色与刷新率；主窗口日期行显示哪几项；天气城市；语言
QWidget *SettingsDialog::buildAppearancePage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("外观"), TR("调整时钟的视觉表现"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0); // 右侧留滚动条空间
    rows->setSpacing(0);

    // —— 显示方式 ——
    auto *modeGroup = new GlassGroup(content);
    RowParts timeRow = makeRow(modeGroup, TR("时间"), TR("时间数字的显示方式"));
    auto *timeCombo = new GlassCombo(timeRow.row);
    timeCombo->setAccessibleName(TR("时间的显示方式"));
    timeCombo->setFixedWidth(170);
    timeCombo->setPopupMinWidth(170);
    timeCombo->addItem(TR("液态玻璃"), int(AppSettings::DisplayGlass));
    timeCombo->addItem(TR("黑白"), int(AppSettings::DisplayMono));
    timeCombo->addItem(TR("高对比度"), int(AppSettings::DisplayContrast));
    timeRow.layout->addWidget(timeCombo, 0, Qt::AlignVCenter);
    modeGroup->addRow(timeRow.row);

    RowParts detailRow = makeRow(modeGroup, TR("详细信息"), TR("课程状态、日期与倒计时的显示方式"));
    auto *detailCombo = new GlassCombo(detailRow.row);
    detailCombo->setAccessibleName(TR("详细信息的显示方式"));
    detailCombo->setFixedWidth(170);
    detailCombo->setPopupMinWidth(170);
    detailCombo->addItem(TR("黑白"), int(AppSettings::DisplayMono));
    detailCombo->addItem(TR("高对比度"), int(AppSettings::DisplayContrast));
    detailRow.layout->addWidget(detailCombo, 0, Qt::AlignVCenter);
    modeGroup->addRow(detailRow.row);

    RowParts contrastRow = makeRow(modeGroup, TR("高对比度模式"), TR("修改高对比度模式配色"));
    auto *contrastCombo = new GlassCombo(contrastRow.row);
    contrastCombo->setAccessibleName(TR("高对比度模式"));
    contrastCombo->setFixedWidth(170);
    contrastCombo->setPopupMinWidth(170);
    // 存储值是简体（“彩色” / “黑白”），显示用译名
    contrastCombo->addItem(TR("彩色"), QStringLiteral("彩色"));
    contrastCombo->addItem(TR("黑白"), QStringLiteral("黑白"));
    contrastRow.layout->addWidget(contrastCombo, 0, Qt::AlignVCenter);
    modeGroup->addRow(contrastRow.row);

    RowParts rateRow = makeRow(modeGroup, TR("背景刷新率"), TR("高对比度 / 液态玻璃的背景采样频率"));
    m_rateEdit = makeNumberEdit(rateRow.row, TR("高对比度刷新率"), 72, new QIntValidator(1, 30));
    connect(m_rateEdit, &QLineEdit::editingFinished, this, [this] { commitRateEdit(); });
    rateRow.layout->addWidget(m_rateEdit, 0, Qt::AlignVCenter);
    rateRow.layout->addWidget(makeUnit(rateRow.row, QStringLiteral("Hz")), 0, Qt::AlignVCenter);
    modeGroup->addRow(rateRow.row);
    rows->addWidget(makeSectionHeader(content, TR("显示方式")));
    rows->addWidget(modeGroup);
    rows->addSpacing(18);

    // 高对比度配色只对“高对比度”行有用；刷新率只对合成模式（玻璃 / 高对比度）有用：用不上时置灰
    const auto applyModeDimming = [timeCombo, detailCombo, contrastRow, rateRow] {
        const int t = timeCombo->currentData().toInt(), d = detailCombo->currentData().toInt();
        contrastRow.row->setEnabled(t == AppSettings::DisplayContrast || d == AppSettings::DisplayContrast);
        rateRow.row->setEnabled(t != AppSettings::DisplayMono || d != AppSettings::DisplayMono);
    };
    connect(timeCombo, &QComboBox::currentIndexChanged, this, [this, timeCombo, applyModeDimming](int index) {
        AppSettings::setTimeDisplay(timeCombo->itemData(index).toInt());
        applyModeDimming();
        // 时间行默认字体随显示方式变（玻璃 Segoe UI Black 40，其余 雅黑 36）：文字页的字号框跟着刷新
        if (QLineEdit *e = m_fontSizeEdits[AppSettings::LineTime])
            e->setText(QString::number(effectiveFontSize(AppSettings::LineTime)));
        notifyAppearance();
        showToast();
    });
    connect(detailCombo, &QComboBox::currentIndexChanged, this, [this, detailCombo, applyModeDimming](int index) {
        AppSettings::setDetailDisplay(detailCombo->itemData(index).toInt());
        applyModeDimming();
        notifyAppearance();
        showToast();
    });
    connect(contrastCombo, &QComboBox::currentIndexChanged, this, [this, contrastCombo](int index) {
        AppSettings::setContrastMode(contrastCombo->itemData(index).toString());
        showToast();
    });

    // —— 主窗口显示内容（日期行的三项，各自可关；全关时整行收起）——
    auto *showGroup = new GlassGroup(content);
    struct ShowItem
    {
        QString name, desc;
        bool (*get)();
        void (*set)(bool);
    };
    const ShowItem showItems[] = {
        {TR("日期"), TR("月、日与星期"), &AppSettings::showDate, &AppSettings::setShowDate},
        {TR("农历"), TR("农历日期与节气"), &AppSettings::showLunar, &AppSettings::setShowLunar},
        {TR("天气"), TR("农历右边显示当地天气"), &AppSettings::showWeather, &AppSettings::setShowWeather},
    };
    QVector<LiquidSwitch *> showSwitches;
    for (const ShowItem &item : showItems) {
        RowParts row = makeRow(showGroup, item.name, item.desc);
        auto *box = new LiquidSwitch(row.row);
        box->setAccessibleName(item.name);
        auto set = item.set;
        connect(box, &QCheckBox::toggled, this, [this, set](bool on) {
            set(on);
            notifyAppearance();
            showToast();
        });
        row.layout->addWidget(box, 0, Qt::AlignVCenter);
        showGroup->addRow(row.row);
        showSwitches.append(box);
    }
    rows->addWidget(makeSectionHeader(content, TR("主窗口显示内容")));
    rows->addWidget(showGroup);
    rows->addSpacing(18);

    // —— 天气：城市（自动定位 / 手动选择）+ 当前状态 ——
    auto *weatherGroup = new GlassGroup(content);
    RowParts cityRow = makeRow(weatherGroup, TR("城市"), QString());
    auto *refreshButton = new GlassButton(TR("刷新"), GlassButton::Ghost, cityRow.row);
    refreshButton->setGlyph(GlassGlyphs::refresh());
    auto *cityButton = new GlassButton(TR("选择城市…"), GlassButton::Ghost, cityRow.row);
    connect(refreshButton, &QPushButton::clicked, this, [] { Weather::Service::instance()->refresh(); });
    connect(cityButton, &QPushButton::clicked, this, [this] { chooseWeatherCity(); });
    cityRow.layout->addWidget(refreshButton, 0, Qt::AlignVCenter);
    cityRow.layout->addWidget(cityButton, 0, Qt::AlignVCenter);
    weatherGroup->addRow(cityRow.row);
    rows->addWidget(makeSectionHeader(content, TR("天气")));
    rows->addWidget(weatherGroup);
    rows->addSpacing(18);
    QLabel *cityName = cityRow.name;
    QLabel *cityDesc = cityRow.desc;
    const auto refreshWeatherInfo = [cityName, cityDesc, cityRow, refreshButton] {
        const AppSettings::WeatherCity city = AppSettings::weatherCity();
        QString name = city.isAuto() ? TR("自动定位") : city.name;
        if (I18n::isTraditional())
            name = I18n::toTraditional(name);
        cityName->setText(TR("城市：%1").arg(name));
        Weather::Service *svc = Weather::Service::instance();
        cityDesc->setText(svc->statusText());
        cityRow.row->setEnabled(AppSettings::showWeather());
        refreshButton->setEnabled(AppSettings::showWeather() && !svc->busy());
    };
    refreshWeatherInfo();
    // 天气更新 / 状态变化：状态行跟着变（连接挂在标签上：切语言重建页面时自动断开）
    connect(Weather::Service::instance(), &Weather::Service::updated, cityDesc, refreshWeatherInfo);
    connect(showSwitches[2], &QCheckBox::toggled, cityDesc, [cityDesc, refreshWeatherInfo] {
        QTimer::singleShot(0, cityDesc, [refreshWeatherInfo] { refreshWeatherInfo(); });
    });

    // —— 语言：选中即生效——设置窗口当场按新语言重建（停在本页），时钟文字一起换 ——
    auto *langGroup = new GlassGroup(content);
    RowParts langRow = makeRow(langGroup, TR("语言"), TR("界面与时钟显示的语言"));
    auto *langCombo = new GlassCombo(langRow.row);
    langCombo->setAccessibleName(TR("语言"));
    langCombo->setFixedWidth(290); // 最长的“繁體中文（中國香港特別行政區）”连同旗帜完整显示
    langCombo->setPopupMinWidth(290);
    langCombo->setIconSize(Flags::badgeSize());
    for (const I18n::Lang l : {I18n::Lang::ZhHans, I18n::Lang::ZhHK, I18n::Lang::ZhTW, I18n::Lang::En})
        // 每种语言用它自己的文字写，前面是对应的旗帜
        langCombo->addItem(Flags::forLanguage(l), I18n::nativeName(l), I18n::code(l));
    {
        const QSignalBlocker blocker(langCombo);
        langCombo->setCurrentIndex(std::max(0, langCombo->findData(I18n::code(I18n::current()))));
    }
    connect(langCombo, &QComboBox::currentIndexChanged, this, [this, langCombo](int index) {
        const QString code = langCombo->itemData(index).toString();
        AppSettings::setLanguage(code);
        I18n::setCurrent(I18n::fromCode(code));
        if (m_languageChanged)
            m_languageChanged();
        // 下拉框自己还在信号里：重建放到下一轮事件循环
        QTimer::singleShot(0, this, [this] {
            retranslate();
            showToast(TR("语言已切换"));
        });
    });
    langRow.layout->addWidget(langCombo, 0, Qt::AlignVCenter);
    langGroup->addRow(langRow.row);
    rows->addWidget(makeSectionHeader(content, TR("语言")));
    rows->addWidget(langGroup);
    rows->addSpacing(18);

    // —— 精简模式：整块时钟炸成粒子、飘散后重组，切换到更轻量的时钟（Rust 版开发中）——
    auto *liteGroup = new GlassGroup(content);
    RowParts liteRow = makeRow(liteGroup, TR("精简模式"), TR("更轻量的时钟（Rust 版开发中，目前只预览切换动画）"));
    auto *liteButton = new GlassButton(TR("切换"), GlassButton::Ghost, liteRow.row);
    liteButton->setGlyph(GlassGlyphs::leaf());
    connect(liteButton, &QPushButton::clicked, this, [this] {
        // 切换动画在时钟上播：设置窗口先收起（普通收起，不化作粒子）
        m_liteRequested = true;
        m_plainClose = true;
        accept();
    });
    liteRow.layout->addWidget(liteButton, 0, Qt::AlignVCenter);
    liteGroup->addRow(liteRow.row);
    rows->addWidget(makeSectionHeader(content, TR("精简模式")));
    rows->addWidget(liteGroup);
    rows->addStretch(1);

    const auto reload = [this, timeCombo, detailCombo, contrastCombo, showSwitches, applyModeDimming, refreshWeatherInfo] {
        {
            const QSignalBlocker blocker(timeCombo);
            timeCombo->setCurrentIndex(std::max(0, timeCombo->findData(AppSettings::timeDisplay())));
        }
        {
            const QSignalBlocker blocker(detailCombo);
            detailCombo->setCurrentIndex(std::max(0, detailCombo->findData(AppSettings::detailDisplay())));
        }
        {
            const QSignalBlocker blocker(contrastCombo);
            contrastCombo->setCurrentIndex(std::max(0, contrastCombo->findData(AppSettings::contrastMode())));
        }
        m_rateEdit->setText(QString::number(AppSettings::contrastRefreshRate()));
        const bool shown[] = {AppSettings::showDate(), AppSettings::showLunar(), AppSettings::showWeather()};
        for (int i = 0; i < showSwitches.size(); ++i) {
            const QSignalBlocker blocker(showSwitches[i]);
            showSwitches[i]->setChecked(shown[i]);
        }
        applyModeDimming();
        refreshWeatherInfo();
    };
    reload();
    addReloader(AppSettings::SectionAppearance, reload);

    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

// —— 液态玻璃 ——————————————————————————————————————————————————————————
// 时间数字（显示方式为“液态玻璃”时）的折射 / 厚度 / 磨砂 / 色散 / 高光 / 投影。拖动滑块时
// 预览与时钟实时变化，松手才保存
QWidget *SettingsDialog::buildGlassPage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("液态玻璃"), TR("时间数字的玻璃质感（时间的显示方式为“液态玻璃”时生效）"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0); // 右侧留滚动条空间
    rows->setSpacing(0);

    auto *preview = new GlassPreview(content);
    rows->addWidget(preview);
    rows->addSpacing(14);

    auto params = std::make_shared<AppSettings::GlassParams>(AppSettings::glassParams());
    struct Param
    {
        QString name, desc;
        int AppSettings::GlassParams::*field;
        int minimum, maximum;
    };
    const Param defs[] = {
        {TR("折射"), TR("透过数字看到的背景弯折得多厉害"), &AppSettings::GlassParams::refraction, 0, 200},
        {TR("厚度"), TR("玻璃边缘圆弧斜面的宽度"), &AppSettings::GlassParams::thickness, 30, 200},
        {TR("磨砂"), TR("0% 为清透玻璃，越高越像磨砂玻璃"), &AppSettings::GlassParams::frost, 0, 200},
        {TR("色散"), TR("边缘的彩虹色边"), &AppSettings::GlassParams::dispersion, 0, 200},
        {TR("高光"), TR("边缘的亮弧与反光"), &AppSettings::GlassParams::highlight, 0, 200},
        {TR("投影"), TR("数字下方的柔和阴影"), &AppSettings::GlassParams::shadow, 0, 200},
    };
    auto *group = new GlassGroup(content);
    QVector<QPair<GlassSlider *, QLabel *>> sliders;
    for (const Param &d : defs) {
        SliderRow r = makeSliderRow(group, d.name, d.desc, d.minimum, d.maximum);
        group->addRow(r.row);
        sliders.append({r.slider, r.value});
        auto field = d.field;
        QLabel *value = r.value;
        connect(r.slider, &GlassSlider::valueChanged, this, [this, params, field, value, preview](int v) {
            (*params).*field = v;
            value->setText(QStringLiteral("%1%").arg(v));
            preview->setParams(*params);
            if (m_glassPreview)
                m_glassPreview(*params);
        });
        connect(r.slider, &GlassSlider::released, this, [this, params](int) {
            if (*params != AppSettings::glassParams()) {
                AppSettings::setGlassParams(*params);
                showToast();
            }
        });
    }
    rows->addWidget(makeSectionHeader(content, TR("参数（100% 为默认）")));
    rows->addWidget(group);
    rows->addStretch(1);

    const auto reload = [params, sliders, preview, defs] {
        *params = AppSettings::glassParams();
        for (int i = 0; i < sliders.size(); ++i) {
            const int v = (*params).*(defs[i].field);
            sliders[i].first->setValue(v);
            sliders[i].second->setText(QStringLiteral("%1%").arg(v));
        }
        preview->setParams(*params);
    };
    reload();
    addReloader(AppSettings::SectionGlass, reload);

    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

// —— 文字 ——————————————————————————————————————————————————————————————
// 主窗口每一行的字体 + 字号（默认 = 原来的样子；时间行默认随显示方式），以及时间数字“等距”。
// 改动即写存储并立刻重排时钟（玻璃数字的磨砂在“液态玻璃”页）
QWidget *SettingsDialog::buildTextPage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("文字"), TR("主窗口每一行的字体与字号"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0); // 右侧留滚动条空间
    rows->setSpacing(0);

    struct LineInfo
    {
        int line;
        QString name;
        QString desc;
    };
    const LineInfo infos[] = {
        {AppSettings::LineTime, TR("时间"), TR("HH:mm:ss 大字")},
        {AppSettings::LineStatus, TR("课程状态"), TR("正在上课 / 下节课倒计时")},
        {AppSettings::LineDate, TR("日期"), TR("日期、星期与农历")},
        {AppSettings::LineCountdown, TR("倒计时"), TR("重要日期倒计时")},
    };
    auto *fontGroup = new GlassGroup(content);
    for (const LineInfo &info : infos) {
        const int line = info.line;
        RowParts row = makeRow(fontGroup, info.name, info.desc);
        auto *combo = new GlassCombo(row.row);
        combo->setAccessibleName(TR("%1字体").arg(info.name));
        combo->setFixedWidth(196);
        combo->setPopupMinWidth(260);
        if (auto *list = qobject_cast<QListView *>(combo->view()))
            list->setUniformItemSizes(true); // 几百个字体：只量第一项的高度
        combo->addItem(TR("默认"), QString());
        for (const QString &family : fontFamilyList()) {
            combo->addItem(family, family);
            combo->setItemData(combo->count() - 1, QFont(family), Qt::FontRole); // 下拉里用字体本身预览
        }
        connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, line](int index) {
            AppSettings::LineFont lf = AppSettings::lineFont(line);
            lf.family = combo->itemData(index).toString();
            AppSettings::setLineFont(line, lf);
            notifyAppearance();
            showToast();
        });
        auto *size = makeNumberEdit(row.row, TR("%1字号").arg(info.name), 56,
                                    new QIntValidator(AppSettings::minFontSize(line), AppSettings::maxFontSize(line)));
        m_fontSizeEdits[line] = size;
        connect(size, &QLineEdit::editingFinished, this, [this, line] { commitFontSizeEdit(line); });
        row.layout->addWidget(combo, 0, Qt::AlignVCenter);
        row.layout->addWidget(size, 0, Qt::AlignVCenter);
        row.layout->addWidget(makeUnit(row.row, QStringLiteral("pt")), 0, Qt::AlignVCenter);
        fontGroup->addRow(row.row);

        const auto reload = [this, combo, size, line] {
            {
                const QSignalBlocker blocker(combo);
                const int at = combo->findData(AppSettings::lineFont(line).family);
                combo->setCurrentIndex(at >= 0 ? at : 0);
            }
            size->setText(QString::number(effectiveFontSize(line)));
        };
        reload();
        addReloader(AppSettings::SectionText, reload);
    }
    rows->addWidget(makeSectionHeader(content, TR("主窗口")));
    rows->addWidget(fontGroup);
    rows->addSpacing(18);

    auto *digitGroup = new GlassGroup(content);
    RowParts monoRow = makeRow(digitGroup, TR("等距数字"),
                               TR("每个数字等宽排布，跳秒时只有变化的数字渐变，整行不晃动；冒号两侧不留空"));
    auto *monoBox = new LiquidSwitch(monoRow.row);
    monoBox->setAccessibleName(TR("等距数字"));
    connect(monoBox, &QCheckBox::toggled, this, [this](bool on) {
        AppSettings::setTimeMonospace(on);
        notifyAppearance();
        showToast();
    });
    monoRow.layout->addWidget(monoBox, 0, Qt::AlignVCenter);
    digitGroup->addRow(monoRow.row);
    rows->addWidget(makeSectionHeader(content, TR("时间数字")));
    rows->addWidget(digitGroup);
    rows->addStretch(1);

    const auto reloadDigits = [monoBox] {
        const QSignalBlocker blocker(monoBox);
        monoBox->setChecked(AppSettings::timeMonospace());
    };
    reloadDigits();
    addReloader(AppSettings::SectionText, reloadDigits);

    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

int SettingsDialog::effectiveFontSize(int line) const
{
    const int stored = AppSettings::lineFont(line).pointSize;
    if (stored > 0)
        return stored;
    switch (line) {
    case AppSettings::LineTime:
        return AppSettings::timeDisplay() == AppSettings::DisplayGlass ? 40 : 36; // 液态玻璃默认 40，其余 36
    case AppSettings::LineStatus:
        return 14;
    default:
        return 16;
    }
}

// 字号框提交（回车 / 失焦 / 点击框外）：非法回退、越界钳位；与当前值不同才写存储
void SettingsDialog::commitFontSizeEdit(int line)
{
    QLineEdit *edit = (line >= 0 && line < AppSettings::LineCount) ? m_fontSizeEdits[line] : nullptr;
    if (!edit)
        return;
    const int current = effectiveFontSize(line);
    bool ok = false;
    const int v = edit->text().toInt(&ok);
    if (!ok) {
        edit->setText(QString::number(current));
        return;
    }
    const int clamped = qBound(AppSettings::minFontSize(line), v, AppSettings::maxFontSize(line));
    if (clamped != current) {
        AppSettings::LineFont lf = AppSettings::lineFont(line);
        lf.pointSize = clamped;
        AppSettings::setLineFont(line, lf);
        notifyAppearance();
        showToast();
    }
    if (edit->text() != QString::number(clamped))
        edit->setText(QString::number(clamped));
}

void SettingsDialog::notifyAppearance()
{
    if (m_appearanceChanged)
        m_appearanceChanged();
}

// —— 透明度 ————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildTransparencyPage()
{
    auto *page = new QWidget;
    auto *layout = makePage(page, TR("透明度"), TR("管理时钟的透明度选项"));

    // 时钟不透明度：iOS 式玻璃滑块。拖动时时钟实时变化（只预览），松手才写存储
    auto *opacityGroup = new GlassGroup(page);
    auto *opacityRow = new GlassRow(opacityGroup);
    // 滑块控件两端各留 GlassSlider::kPad 给抬起的透镜和橡皮筋：行边距收小、文字另补回来，
    // 旋钮停在两端时外沿正好与上面的文字左右对齐（左 16、右 14）
    auto *opacityLayout = new QVBoxLayout(opacityRow);
    opacityLayout->setContentsMargins(16 - 12, 10, 14 - 12, 6);
    opacityLayout->setSpacing(2);
    auto *opacityHead = new QHBoxLayout;
    opacityHead->setContentsMargins(12, 0, 12, 0);
    auto *opacityText = new QVBoxLayout;
    opacityText->setSpacing(3);
    auto *opacityName = new QLabel(TR("时钟不透明度"), opacityRow);
    opacityName->setObjectName(QStringLiteral("settingName"));
    auto *opacityDesc = new QLabel(TR("拖动滑块调整时钟的不透明度"), opacityRow);
    opacityDesc->setObjectName(QStringLiteral("settingDesc"));
    opacityDesc->setWordWrap(true);
    opacityText->addWidget(opacityName);
    opacityText->addWidget(opacityDesc);
    opacityHead->addLayout(opacityText, 1);
    auto *opacityValue = new QLabel(opacityRow);
    opacityValue->setObjectName(QStringLiteral("settingName"));
    opacityValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    opacityValue->setMinimumWidth(48);
    opacityHead->addWidget(opacityValue, 0, Qt::AlignVCenter);
    opacityLayout->addLayout(opacityHead);
    auto *opacitySlider = new GlassSlider(opacityRow);
    opacitySlider->setAccessibleName(TR("时钟不透明度"));
    opacitySlider->setRange(20, 100);
    opacityLayout->addWidget(opacitySlider);
    opacityGroup->addRow(opacityRow);
    const auto showPercent = [opacityValue](int v) { opacityValue->setText(QStringLiteral("%1%").arg(v)); };
    connect(opacitySlider, &GlassSlider::valueChanged, this, [this, showPercent](int v) {
        showPercent(v);
        if (m_opacityPreview)
            m_opacityPreview(v);
    });
    connect(opacitySlider, &GlassSlider::released, this, [this](int v) {
        if (v != AppSettings::clockOpacity()) {
            AppSettings::setClockOpacity(v);
            showToast();
        }
    });
    const auto reloadOpacity = [opacitySlider, showPercent] {
        opacitySlider->setValue(AppSettings::clockOpacity());
        showPercent(AppSettings::clockOpacity());
    };
    reloadOpacity();
    addReloader(AppSettings::SectionTransparency, reloadOpacity);
    layout->addWidget(opacityGroup);
    layout->addSpacing(14);

    auto *group = new GlassGroup(page);
    RowParts clickRow = makeRow(group, TR("点击时变透明"), TR("点击窗口时增加透明度"));
    auto *clickBox = new LiquidSwitch(clickRow.row);
    clickBox->setAccessibleName(TR("点击时变透明"));
    {
        const QSignalBlocker blocker(clickBox);
        clickBox->setChecked(AppSettings::clickTransparencyEnabled());
    }
    clickRow.layout->addWidget(clickBox, 0, Qt::AlignVCenter);
    group->addRow(clickRow.row);

    RowParts durationRow = makeRow(group, TR("透明时长"), TR("点击后透明持续时间"));
    m_durationEdit = makeNumberEdit(durationRow.row, TR("透明时长"), 72, new QIntValidator(1, 60));
    m_durationEdit->setText(QString::number(AppSettings::clickTransparencyDuration()));
    connect(m_durationEdit, &QLineEdit::editingFinished, this, [this] { commitDurationEdit(); });
    durationRow.layout->addWidget(m_durationEdit, 0, Qt::AlignVCenter);
    durationRow.layout->addWidget(makeUnit(durationRow.row, QStringLiteral("s")), 0, Qt::AlignVCenter);
    group->addRow(durationRow.row);
    layout->addWidget(group);
    layout->addStretch(1);

    // “点击时变透明”关闭 → 时长卡片整卡置灰不可点
    GlassRow *durationCard = durationRow.row;
    durationCard->setEnabled(AppSettings::clickTransparencyEnabled());
    connect(clickBox, &QCheckBox::toggled, this, [this, durationCard](bool enabled) {
        AppSettings::setClickTransparencyEnabled(enabled);
        durationCard->setEnabled(enabled);
        showToast();
    });
    addReloader(AppSettings::SectionTransparency, [this, clickBox, durationCard] {
        {
            const QSignalBlocker blocker(clickBox);
            clickBox->setChecked(AppSettings::clickTransparencyEnabled());
        }
        durationCard->setEnabled(AppSettings::clickTransparencyEnabled());
        m_durationEdit->setText(QString::number(AppSettings::clickTransparencyDuration()));
    });
    return page;
}

// —— 课程表 ————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildSchedulePage()
{
    auto *page = new QWidget;
    auto *layout = makePage(page, TR("课程表"), TR("调整课程安排"));

    // 调休下拉：无 + 星期一至星期日（当天星期不列出）；选择后今日课程临时按所选星期显示
    auto *swapGroup = new GlassGroup(page);
    RowParts swapRow = makeRow(swapGroup, TR("调休"), TR("临时调整今日课程"));
    auto *swapCombo = new GlassCombo(swapRow.row);
    swapCombo->setAccessibleName(TR("调休"));
    swapCombo->setFixedWidth(150);
    swapCombo->setPopupMinWidth(150);
    const QStringList dayNames = weekdayNames();
    const int todayWeekday = QDate::currentDate().dayOfWeek() - 1;
    // “无”后面带上当日星期，明确它表示按真实星期走
    swapCombo->addItem(TR("无（%1）").arg(dayNames.at(todayWeekday)), -1);
    for (int i = 0; i < dayNames.size(); ++i) {
        if (i != todayWeekday)
            swapCombo->addItem(dayNames.at(i), i);
    }
    {
        const QSignalBlocker blocker(swapCombo);
        const int at = swapCombo->findData(ScheduleSwap::activeDay());
        if (at >= 0)
            swapCombo->setCurrentIndex(at);
    }
    connect(swapCombo, &QComboBox::currentIndexChanged, this, [this, swapCombo](int index) {
        const int day = swapCombo->itemData(index).toInt();
        ScheduleSwap::setDay(day);
        refreshSchedulePreview(day);
        showToast();
    });
    swapRow.layout->addWidget(swapCombo, 0, Qt::AlignVCenter);
    swapGroup->addRow(swapRow.row);

    // 编辑课程表：每节课的起止时间与周一至周五的科目，保存回 schedule.csv
    RowParts editRow = makeRow(swapGroup, TR("课程表"), TR("修改每节课的时间和科目"));
    auto *editButton = new GlassButton(TR("编辑课程表"), GlassButton::Ghost, editRow.row);
    connect(editButton, &QPushButton::clicked, this, [this] { editSchedule(); });
    editRow.layout->addWidget(editButton, 0, Qt::AlignVCenter);
    swapGroup->addRow(editRow.row);
    layout->addWidget(swapGroup);
    layout->addSpacing(14);
    addReloader(AppSettings::SectionTimetable, [this, swapCombo] {
        {
            const QSignalBlocker blocker(swapCombo);
            const int at = swapCombo->findData(ScheduleSwap::activeDay());
            swapCombo->setCurrentIndex(at >= 0 ? at : 0);
        }
        refreshSchedulePreview(ScheduleSwap::activeDay());
    });

    // 今日课表预览：调休效果所见即所得，正在上的那节高亮
    auto *previewCard = new GlassGroup(page);
    auto *previewInner = new QWidget(previewCard);
    previewCard->addRow(previewInner);
    auto *previewLayout = new QVBoxLayout(previewInner);
    previewLayout->setContentsMargins(14, 10, 14, 12);
    previewLayout->setSpacing(10);
    m_scheduleCaption = new QLabel(previewInner);
    m_scheduleCaption->setObjectName(QStringLiteral("settingName"));
    previewLayout->addWidget(m_scheduleCaption);
    auto *gridHost = new QWidget(previewInner);
    m_scheduleGrid = new QGridLayout(gridHost);
    m_scheduleGrid->setContentsMargins(0, 0, 0, 0);
    m_scheduleGrid->setHorizontalSpacing(16);
    m_scheduleGrid->setVerticalSpacing(10);
    previewLayout->addWidget(gridHost);
    layout->addWidget(previewCard);
    layout->addStretch(1);
    refreshSchedulePreview(ScheduleSwap::activeDay());
    return page;
}

void SettingsDialog::refreshSchedulePreview(int swapDay)
{
    if (!m_scheduleGrid)
        return;
    while (QLayoutItem *item = m_scheduleGrid->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    const QStringList dayNames = weekdayNames();
    const int today = QDate::currentDate().dayOfWeek() - 1;
    const int day = swapDay >= 0 ? swapDay : today;
    m_scheduleCaption->setText(swapDay >= 0 ? TR("今日课表 · 按%1").arg(dayNames.at(day))
                                            : TR("今日课表 · %1").arg(dayNames.at(day)));
    const Schedule schedule;
    const auto addHint = [this](const QString &text) {
        auto *hint = new QLabel(text);
        hint->setObjectName(QStringLiteral("emptyHint"));
        m_scheduleGrid->addWidget(hint, 0, 0);
    };
    if (!schedule.isValid()) {
        addHint(TR("未能成功载入课程表（schedule.csv）"));
        return;
    }
    if (schedule.day(day).isEmpty()) {
        addHint(TR("今天没有课，好好休息"));
        return;
    }
    const QVector<ClassPeriod> &periods = schedule.day(day);
    const QTime now = QTime::currentTime();
    constexpr int kColumns = 4;
    for (int i = 0; i < periods.size(); ++i) {
        auto *cell = new QWidget;
        auto *v = new QVBoxLayout(cell);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(1);
        const bool current = swapDay < 0 && periods[i].start <= now && now <= periods[i].end;
        auto *name = new QLabel(periods[i].name, cell);
        name->setObjectName(current ? QStringLiteral("courseNameNow") : QStringLiteral("courseName"));
        auto *time = new QLabel(periods[i].start.toString(QStringLiteral("H:mm")) + QStringLiteral(" – ")
                                    + periods[i].end.toString(QStringLiteral("H:mm")),
                                cell);
        time->setObjectName(QStringLiteral("courseTime"));
        v->addWidget(name);
        v->addWidget(time);
        m_scheduleGrid->addWidget(cell, i / kColumns, i % kColumns);
    }
}

// —— 倒计时 ————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildCountdownPage()
{
    auto *page = new QWidget;
    auto *layout = makePage(page, TR("倒计时"), TR("重要日期提醒"));

    // 表头：计数 + 添加按钮（不放托盘，像 iOS 列表上方的分组标题行）
    auto *topRow = new QWidget(page);
    auto *topLayout = new QHBoxLayout(topRow);
    topLayout->setContentsMargins(6, 0, 2, 0);
    topLayout->setSpacing(12);
    m_countdownCountLabel = new QLabel(topRow);
    m_countdownCountLabel->setObjectName(QStringLiteral("settingName"));
    topLayout->addWidget(m_countdownCountLabel, 1);
    auto *addButton = new GlassButton(TR("添加倒计时"), GlassButton::Primary, topRow);
    addButton->setGlyph(GlassGlyphs::plus());
    connect(addButton, &QPushButton::clicked, this, [this] {
        QString name;
        QDate date = QDate::currentDate().addDays(7);
        if (!editCountdownDialog(TR("添加倒计时"), name, date))
            return;
        auto items = AppSettings::countdowns();
        AppSettings::CountdownItem item;
        item.name = name;
        item.date = date;
        items.append(item);
        AppSettings::setCountdowns(items);
        refreshCountdownList(name, date);
        showToast(TR("已添加"));
    });
    topLayout->addWidget(addButton, 0, Qt::AlignVCenter);
    layout->addWidget(topRow);
    layout->addSpacing(10);

    auto *box = new QWidget;
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(0, 0, 6, 0);
    boxLayout->setSpacing(0);
    m_countdownGroup = new GlassGroup(box);
    boxLayout->addWidget(m_countdownGroup);
    m_countdownEmpty = new QLabel(TR("还没有倒计时，点击“添加倒计时”创建一个"), box);
    m_countdownEmpty->setObjectName(QStringLiteral("emptyHint"));
    m_countdownEmpty->setAlignment(Qt::AlignCenter);
    m_countdownEmpty->setMinimumHeight(90);
    boxLayout->addWidget(m_countdownEmpty);
    boxLayout->addStretch(1);
    layout->addWidget(makeScroll(page, box), 1);
    addReloader(AppSettings::SectionCountdowns, [this] { refreshCountdownList(); });
    return page;
}

// 重建倒计时列表（按日期升序）并同步计数文案；列表变化即时通知时钟
void SettingsDialog::refreshCountdownList(const QString &popName, const QDate &popDate)
{
    const auto items = AppSettings::countdowns();
    m_countdownCountLabel->setText(TR("已有倒计时：%1").arg(items.size()));
    // 行内按钮的点击信号可能正在调用本函数：只隐藏 + deleteLater，不同步删除
    QVBoxLayout *rowsLayout = m_countdownGroup->rows();
    while (QLayoutItem *item = rowsLayout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }
    m_countdownGroup->setVisible(!items.isEmpty());
    m_countdownEmpty->setVisible(items.isEmpty());
    QWidget *popRow = nullptr;
    for (const auto &item : items) {
        auto *row = new GlassRow(m_countdownGroup);
        auto *lay = new QHBoxLayout(row);
        lay->setContentsMargins(14, 9, 8, 9);
        lay->setSpacing(8);
        auto *textCol = new QVBoxLayout;
        textCol->setSpacing(4);
        auto *name = new QLabel(item.name, row);
        name->setObjectName(QStringLiteral("settingName"));
        auto *dateLine = new QHBoxLayout;
        dateLine->setSpacing(8);
        auto *date = new QLabel(item.date.toString(QStringLiteral("yyyy-MM-dd")), row);
        date->setObjectName(QStringLiteral("settingDesc"));
        auto *badge = new QLabel(daysBadge(item.date), row);
        badge->setObjectName(QStringLiteral("badge"));
        dateLine->addWidget(date);
        dateLine->addWidget(badge);
        dateLine->addStretch(1);
        textCol->addWidget(name);
        textCol->addLayout(dateLine);
        lay->addLayout(textCol, 1);

        const QString oldName = item.name;
        const QDate oldDate = item.date;
        // 修改：预填当前值，确认后按值（名字+日期）定位替换——读取时按日期重排，
        // UI 上的序号可能与重排后的数据错位，值定位不依赖顺序
        auto *editBtn = new GlassButton(TR("修改"), GlassButton::Ghost, row);
        editBtn->setOutlined(true);
        connect(editBtn, &QPushButton::clicked, this, [this, oldName, oldDate] {
            auto current = AppSettings::countdowns();
            int at = -1;
            for (int i = 0; i < current.size(); ++i) {
                if (current[i].name == oldName && current[i].date == oldDate) {
                    at = i;
                    break;
                }
            }
            if (at < 0)
                return;
            QString name = current.at(at).name;
            QDate date = current.at(at).date;
            if (!editCountdownDialog(TR("修改倒计时"), name, date))
                return;
            current[at].name = name;
            current[at].date = date;
            AppSettings::setCountdowns(current); // 存储层会重新按日期排序
            refreshCountdownList(name, date);
            showToast();
        });
        auto *delBtn = new GlassButton(TR("删除"), GlassButton::Danger, row);
        delBtn->setOutlined(true);
        connect(delBtn, &QPushButton::clicked, this, [this, row, delBtn, oldName, oldDate] {
            auto current = AppSettings::countdowns();
            for (int i = 0; i < current.size(); ++i) {
                if (current[i].name == oldName && current[i].date == oldDate) {
                    current.removeAt(i);
                    break;
                }
            }
            AppSettings::setCountdowns(current);
            m_countdownCountLabel->setText(TR("已有倒计时：%1").arg(current.size()));
            if (m_countdownsChanged)
                m_countdownsChanged();
            dissolveCountdownRow(row, delBtn);
            showToast(TR("已删除"));
        });
        lay->addWidget(editBtn, 0, Qt::AlignVCenter);
        lay->addWidget(delBtn, 0, Qt::AlignVCenter);
        m_countdownGroup->addRow(row);
        if (!popName.isEmpty() && item.name == popName && item.date == popDate)
            popRow = row;
    }
    if (popRow && isVisible())
        jellyIn(popRow, -14.0, 0.82);
    if (m_countdownsChanged)
        m_countdownsChanged();
}

void SettingsDialog::dissolveCountdownRow(QWidget *row, QWidget *origin)
{
    if (!row->isEnabled())
        return; // 已在删除中
    WidgetDissolve::Options opt;
    opt.origin = origin->mapTo(card(), origin->rect().center());
    opt.bounds = card()->rect(); // 粒子可以飞出列表、越过导航栏，但不出玻璃窗（圆角也裁掉）
    opt.cornerRadius = kCardRadius;
    opt.anchor = m_countdownGroup->parentWidget(); // 滚动内容：滚动时尘埃随列表走，切页即收尾
    QPointer<SettingsDialog> self(this);
    QPointer<QWidget> slot(row);
    opt.onSwept = [self, slot] {
        if (self && slot)
            self->collapseCountdownRow(slot, true);
    };
    // 先冻住行高：消散接管时会藏起行内控件（换成“剩余原图层”），不冻的话布局立刻把这一行收小。
    // 行还在果冻弹入、页面还在果冻切入时删除也一样：剩余部分照样随之弹动，逐像素接上
    row->setFixedHeight(row->height());
    if (!isVisible() || !WidgetDissolve::run(row, card(), std::move(opt))) {
        collapseCountdownRow(row);
        return;
    }
    row->setEnabled(false); // 空位等前沿扫完再收起
}

void SettingsDialog::collapseCountdownRow(QWidget *row, bool dissolved)
{
    row->setEnabled(false);
    // 刚弹入的行还挂着入场动画：它收尾时会摘掉行上的效果，这里只持弱引用
    QPointer<JellyEffect> effect;
    if (!dissolved) {
        effect = new JellyEffect;
        row->setGraphicsEffect(effect);
    }
    const int h0 = row->height();
    // 果冻退路：先鼓一下再塌缩（“预备动作”）；粒子消散后内容已不在，空位近临界阻尼平滑收起
    auto spring = dissolved ? std::make_shared<Spring>(300.0, 0.9, 1.0, 0.003)
                            : std::make_shared<Spring>(380.0, 0.62, 1.0, 0.003);
    spring->target = 0.0;
    if (!dissolved)
        spring->v = 1.4;
    QPointer<SettingsDialog> self(this);
    auto *driver = new SpringDriver(row, [row, effect, h0, spring, self](double dt) {
        const bool moving = spring->step(dt);
        const double f = std::max(0.0, spring->x);
        if (effect)
            effect->setParams(0.92 + 0.08 * std::min(1.0, f), std::min(1.2, f), QPointF(), std::min(1.0, f * 1.5));
        row->setFixedHeight(std::max(0, int(std::lround(h0 * std::min(1.0, f)))));
        if (QWidget *group = row->parentWidget())
            group->update(); // 托盘玻璃随高度收缩重算
        if (!moving || spring->x <= 0.004) {
            row->hide();
            row->deleteLater();
            if (self && AppSettings::countdowns().isEmpty())
                self->refreshCountdownList(); // 删光了：换成空状态提示
            return false;
        }
        return true;
    });
    driver->kick();
}

void SettingsDialog::editSchedule()
{
    ScheduleEditorDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    refreshSchedulePreview(ScheduleSwap::activeDay());
    if (m_scheduleChanged)
        m_scheduleChanged();
    showToast(TR("课程表已保存"));
}

// —— 日志 ——————————————————————————————————————————————————————————————
// 日志保存位置（系统 / 程序文件夹 / 自定义文件夹）与级别；写不进所选文件夹时自动退回系统目录并说明
QWidget *SettingsDialog::buildLogsPage()
{
    auto *page = new QWidget;
    auto *layout = makePage(page, TR("日志"), TR("记录程序的运行情况，出了问题便于排查"));

    auto *where = new GlassGroup(page);
    RowParts dirRow = makeRow(where, TR("保存位置"), QString());
    auto *chooseButton = new GlassButton(TR("选择…"), GlassButton::Ghost, dirRow.row);
    chooseButton->setGlyph(GlassGlyphs::folder());
    auto *dirCombo = new GlassCombo(dirRow.row);
    dirCombo->setAccessibleName(TR("保存位置"));
    dirCombo->setFixedWidth(150);
    dirCombo->setPopupMinWidth(170);
    dirCombo->addItem(TR("系统"), int(AppSettings::LogDirSystem));
    dirCombo->addItem(TR("程序文件夹"), int(AppSettings::LogDirApp));
    dirCombo->addItem(TR("自定义文件夹"), int(AppSettings::LogDirCustom));
    dirRow.layout->addWidget(chooseButton, 0, Qt::AlignVCenter);
    dirRow.layout->addWidget(dirCombo, 0, Qt::AlignVCenter);
    dirRow.desc->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dirRow.desc->setWordWrap(false); // 路径已从中间省略到一行；完整路径在提示里
    where->addRow(dirRow.row);

    RowParts openRow = makeRow(where, TR("打开日志文件夹"),
                               TR("每天一个文件（SchoolClock_日期.log），保留最近 %1 天").arg(Log::retentionDays()));
    auto *openButton = new GlassButton(TR("打开"), GlassButton::Ghost, openRow.row);
    openButton->setGlyph(GlassGlyphs::folder());
    connect(openButton, &QPushButton::clicked, this, [] {
        const QString dir = Log::currentDirectory();
        if (!dir.isEmpty()) {
            QDir().mkpath(dir);
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        }
    });
    openRow.layout->addWidget(openButton, 0, Qt::AlignVCenter);
    where->addRow(openRow.row);
    layout->addWidget(makeSectionHeader(page, TR("位置")));
    layout->addWidget(where);
    layout->addSpacing(18);

    auto *levelGroup = new GlassGroup(page);
    RowParts levelRow = makeRow(levelGroup, TR("日志级别"), TR("级别越高记录越详细；排查问题时可临时改为“调试”"));
    auto *levelCombo = new GlassCombo(levelRow.row);
    levelCombo->setAccessibleName(TR("日志级别"));
    levelCombo->setFixedWidth(150);
    levelCombo->setPopupMinWidth(170);
    levelCombo->addItem(TR("不记录"), int(Log::Off));
    levelCombo->addItem(TR("错误"), int(Log::Error));
    levelCombo->addItem(TR("警告"), int(Log::Warning));
    levelCombo->addItem(TR("信息（推荐）"), int(Log::Info));
    levelCombo->addItem(TR("调试"), int(Log::Debug));
    levelRow.layout->addWidget(levelCombo, 0, Qt::AlignVCenter);
    levelGroup->addRow(levelRow.row);
    layout->addWidget(makeSectionHeader(page, TR("级别")));
    layout->addWidget(levelGroup);
    layout->addStretch(1);

    QLabel *dirDesc = dirRow.desc;
    const auto refreshInfo = [dirDesc, chooseButton, openButton] {
        const int mode = AppSettings::logDirMode();
        const QString dir = QDir::toNativeSeparators(Log::currentDirectory().isEmpty()
                                                         ? Log::directoryFor(mode, AppSettings::logCustomDir())
                                                         : Log::currentDirectory());
        QFont small = dirDesc->font();
        small.setPixelSize(11);
        const QString elided = QFontMetrics(small).elidedText(dir, Qt::ElideMiddle, 210);
        dirDesc->setText(Log::fallbackReason().isEmpty() ? elided : TR("所选文件夹无法写入，已改用：%1").arg(elided));
        dirDesc->setToolTip(dir);
        chooseButton->setVisible(mode == AppSettings::LogDirCustom);
        openButton->setEnabled(AppSettings::logLevel() != Log::Off);
    };
    // 选文件夹（原生对话框）；选好了才切到“自定义”
    const auto pickFolder = [this, refreshInfo]() -> bool {
        QString start = AppSettings::logCustomDir();
        if (start.isEmpty())
            start = Log::currentDirectory();
        const QString dir = QFileDialog::getExistingDirectory(this, TR("选择日志文件夹"), start);
        if (dir.isEmpty())
            return false;
        AppSettings::setLogCustomDir(QDir::cleanPath(dir));
        AppSettings::setLogDirMode(AppSettings::LogDirCustom);
        Log::reconfigure();
        refreshInfo();
        showToast(Log::fallbackReason().isEmpty() ? QString() : TR("所选文件夹无法写入，已改用系统目录"),
                  !Log::fallbackReason().isEmpty());
        return true;
    };
    connect(chooseButton, &QPushButton::clicked, this, [pickFolder] { pickFolder(); });
    connect(dirCombo, &QComboBox::currentIndexChanged, this, [this, dirCombo, pickFolder, refreshInfo](int index) {
        const int mode = dirCombo->itemData(index).toInt();
        if (mode == AppSettings::LogDirCustom && AppSettings::logCustomDir().isEmpty()) {
            // 还没选过文件夹：先让用户选；取消就退回原来的选项
            QTimer::singleShot(0, this, [dirCombo, pickFolder] {
                if (!pickFolder()) {
                    const QSignalBlocker blocker(dirCombo);
                    dirCombo->setCurrentIndex(std::max(0, dirCombo->findData(AppSettings::logDirMode())));
                }
            });
            return;
        }
        AppSettings::setLogDirMode(mode);
        Log::reconfigure();
        refreshInfo();
        showToast(Log::fallbackReason().isEmpty() ? QString() : TR("所选文件夹无法写入，已改用系统目录"),
                  !Log::fallbackReason().isEmpty());
    });
    connect(levelCombo, &QComboBox::currentIndexChanged, this, [this, levelCombo, refreshInfo](int index) {
        AppSettings::setLogLevel(levelCombo->itemData(index).toInt());
        Log::reconfigure();
        refreshInfo();
        showToast();
    });

    const auto reload = [dirCombo, levelCombo, refreshInfo] {
        {
            const QSignalBlocker blocker(dirCombo);
            dirCombo->setCurrentIndex(std::max(0, dirCombo->findData(AppSettings::logDirMode())));
        }
        {
            const QSignalBlocker blocker(levelCombo);
            levelCombo->setCurrentIndex(std::max(0, levelCombo->findData(AppSettings::logLevel())));
        }
        refreshInfo();
    };
    reload();
    addReloader(AppSettings::SectionLogs, reload);
    return page;
}

// —— 重置 ——————————————————————————————————————————————————————————————
// 每一页单独恢复默认（确认后立即生效）；最下面是全部重置
QWidget *SettingsDialog::buildResetPage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("重置"), TR("把某一页的设置恢复为默认值，其他页不受影响"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0);
    rows->setSpacing(0);

    struct Item
    {
        int section;
        QString page;
        QString desc;
    };
    const Item items[] = {
        {AppSettings::SectionStartup, TR("启动"), TR("默认对齐方式恢复为“右上”；开机自启动不变")},
        {AppSettings::SectionTime, TR("时间"), TR("时间补偿、跟随系统时间、时间服务器与时区")},
        {AppSettings::SectionAppearance, TR("外观"), TR("显示方式、高对比度配色、刷新率与主窗口显示内容；语言与天气城市不变")},
        {AppSettings::SectionGlass, TR("液态玻璃"), TR("折射、厚度、磨砂、色散、高光与投影")},
        {AppSettings::SectionText, TR("文字"), TR("各行字体、字号与等距数字")},
        {AppSettings::SectionTransparency, TR("透明度"), TR("时钟不透明度、点击时变透明与透明时长")},
        {AppSettings::SectionTimetable, TR("课程表"), TR("取消今天的调休；课程表文件不变")},
        {AppSettings::SectionLogs, TR("日志"), TR("日志保存位置与级别")},
    };
    auto *group = new GlassGroup(content);
    for (const Item &item : items) {
        RowParts row = makeRow(group, TR("重置“%1”设置").arg(item.page), item.desc);
        auto *button = new GlassButton(TR("重置"), GlassButton::Danger, row.row);
        const int section = item.section;
        connect(button, &QPushButton::clicked, this, [this, section] { resetSection(section); });
        row.layout->addWidget(button, 0, Qt::AlignVCenter);
        group->addRow(row.row);
    }
    rows->addWidget(makeSectionHeader(content, TR("按页重置")));
    rows->addWidget(group);
    rows->addSpacing(18);

    // 倒计时是数据不是设置：单独一组，按钮写明“清空”
    auto *dataGroup = new GlassGroup(content);
    RowParts countdownRow = makeRow(dataGroup, TR("清空倒计时"), TR("删除全部倒计时"));
    auto *clearButton = new GlassButton(TR("清空"), GlassButton::Danger, countdownRow.row);
    connect(clearButton, &QPushButton::clicked, this, [this] { resetSection(AppSettings::SectionCountdowns); });
    countdownRow.layout->addWidget(clearButton, 0, Qt::AlignVCenter);
    dataGroup->addRow(countdownRow.row);
    RowParts allRow = makeRow(dataGroup, TR("重置全部设置"),
                              TR("以上各页全部恢复默认；倒计时、课程表、语言、天气城市和开机自启动不变"));
    auto *allButton = new GlassButton(TR("全部重置"), GlassButton::Primary, allRow.row);
    allButton->setColorOverride(QColor(0xFF, 0x3B, 0x30));
    connect(allButton, &QPushButton::clicked, this, [this] { resetAllSettings(); });
    allRow.layout->addWidget(allButton, 0, Qt::AlignVCenter);
    dataGroup->addRow(allRow.row);
    rows->addWidget(makeSectionHeader(content, TR("更多")));
    rows->addWidget(dataGroup);
    rows->addStretch(1);
    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

// —— 关于 ——————————————————————————————————————————————————————————————
QWidget *SettingsDialog::buildAboutPage()
{
    auto *page = new QWidget;
    auto *outer = makePage(page, TR("关于"), TR("版本信息与致谢"));
    auto *content = new QWidget;
    auto *rows = new QVBoxLayout(content);
    rows->setContentsMargins(0, 0, 6, 0);
    rows->setSpacing(0);

    // 标题卡：程序图标 + 名称 + 一句话 + 版本
    auto *hero = new GlassGroup(content);
    auto *heroInner = new QWidget(hero);
    auto *heroLayout = new QHBoxLayout(heroInner);
    // 图标控件四周带一圈形变余量（EggIcon::kMargin*）：边距相应收小，图标仍在原位
    heroLayout->setContentsMargins(18 - EggIcon::kMarginX, 16 - EggIcon::kMarginTop, 18, 16 - EggIcon::kMarginBottom);
    heroLayout->setSpacing(16 - EggIcon::kMarginX);
    auto *icon = new EggIcon(m_iconEgg, heroInner); // 点它：果冻塌陷；点满 7 下会掉下去
    heroLayout->addWidget(icon, 0, Qt::AlignTop);
    auto *heroText = new QVBoxLayout;
    heroText->setSpacing(4);
    auto *name = new QLabel(QStringLiteral("SchoolClock"), heroInner);
    name->setObjectName(QStringLiteral("pageTitle"));
    auto *tagline = new QLabel(TR("液态玻璃风格的课堂桌面时钟"), heroInner);
    tagline->setObjectName(QStringLiteral("settingName"));
    const QDate built = buildDate();
    auto *version = new QLabel(TR("版本 %1 · %2 构建")
                                   .arg(QCoreApplication::applicationVersion(),
                                        built.isValid() ? built.toString(QStringLiteral("yyyy-MM-dd")) : QString()),
                               heroInner);
    version->setObjectName(QStringLiteral("settingDesc"));
    version->setTextInteractionFlags(Qt::TextSelectableByMouse);
    heroText->addWidget(name);
    heroText->addWidget(tagline);
    heroText->addSpacing(2);
    heroText->addWidget(version);
    heroText->addStretch(1);
    heroLayout->addSpacing(0);
    auto *heroTextBox = new QWidget(heroInner);
    heroTextBox->setLayout(heroText);
    heroTextBox->setContentsMargins(0, EggIcon::kMarginTop, 0, 0);
    heroLayout->addWidget(heroTextBox, 1);
    hero->addRow(heroInner);
    rows->addWidget(hero);
    rows->addSpacing(12);

    auto *descGroup = new GlassGroup(content);
    auto *desc = new QLabel(TR("为教室设计的桌面时钟：大字时间、课程状态与倒计时、日期、农历和天气一目了然。"
                               "液态玻璃、高对比度等显示方式会随身后的桌面自动调整，任何背景上都清楚易读；"
                               "置顶、不挡点击，拖动时钟旁的按钮即可移动。"),
                            descGroup);
    desc->setObjectName(QStringLiteral("settingName"));
    desc->setWordWrap(true);
    desc->setContentsMargins(16, 12, 16, 12);
    descGroup->addRow(desc);
    rows->addWidget(descGroup);
    rows->addSpacing(18);

    // 检查更新：对比 GitHub 上的最新发布版本，有新版本时询问是否下载；下载完自动替换程序文件并重启
    auto *updateGroup = new GlassGroup(content);
    RowParts updateRow = makeRow(updateGroup, TR("检查更新"), QString());
    m_updateDesc = updateRow.desc;
    m_updateButton = new GlassButton(TR("检查更新"), GlassButton::Ghost, updateRow.row);
    m_updateButton->setGlyph(GlassGlyphs::refresh());
    connect(m_updateButton, &QPushButton::clicked, this, [this] {
        switch (m_updater->state()) {
        case Updater::Available:
            promptUpdate();
            break;
        case Updater::Downloading:
            m_updater->cancel();
            break;
        case Updater::Failed:
            if (!m_updater->latestVersion().isEmpty() && Updater::isNewer(m_updater->latestVersion(), m_updater->currentVersion())) {
                m_updater->download(); // 下载 / 安装失败后：重试下载
                break;
            }
            m_updater->check();
            break;
        default:
            m_updater->check();
            break;
        }
    });
    updateRow.layout->addWidget(m_updateButton, 0, Qt::AlignVCenter);
    updateGroup->addRow(updateRow.row);
    rows->addWidget(makeSectionHeader(content, TR("更新")));
    rows->addWidget(updateGroup);
    rows->addSpacing(18);
    refreshUpdateRow();

    // 程序文件夹：schedule.csv 等外部文件都放在这里
    auto *infoGroup = new GlassGroup(content);
    const QString dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    QFont small = font();
    small.setPixelSize(11);
    RowParts dirRow = makeRow(infoGroup, TR("程序文件夹"), QFontMetrics(small).elidedText(dir, Qt::ElideMiddle, 330));
    dirRow.desc->setToolTip(dir);
    auto *openButton = new GlassButton(TR("打开"), GlassButton::Ghost, dirRow.row);
    openButton->setGlyph(GlassGlyphs::folder());
    connect(openButton, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QCoreApplication::applicationDirPath()));
    });
    dirRow.layout->addWidget(openButton, 0, Qt::AlignVCenter);
    infoGroup->addRow(dirRow.row);
    rows->addWidget(makeSectionHeader(content, TR("程序")));
    rows->addWidget(infoGroup);
    rows->addSpacing(18);

    // 致谢 / 数据来源
    auto *creditGroup = new GlassGroup(content);
    struct Credit
    {
        QString name, desc;
    };
    const Credit credits[] = {
        {QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion())), TR("界面框架（LGPL v3）")},
        {QStringLiteral("tyme4cpp"), TR("农历、节气与节日（MIT 许可）")},
        {TR("中国气象局（CMA）"), TR("中国城市的天气数据（weather.cma.cn）")},
        {QStringLiteral("Open-Meteo"), TR("其他地区的天气数据与城市搜索（open-meteo.com）")},
        {QStringLiteral("ip-api.com"), TR("天气“自动定位”使用的网络位置")},
    };
    for (const Credit &c : credits) {
        RowParts row = makeRow(creditGroup, c.name, c.desc);
        creditGroup->addRow(row.row);
    }
    rows->addWidget(makeSectionHeader(content, TR("致谢")));
    rows->addWidget(creditGroup);
    rows->addStretch(1);
    outer->addWidget(makeScroll(page, content), 1);
    return page;
}

// “检查更新”一行：说明文字与按钮跟随更新器的状态
void SettingsDialog::refreshUpdateRow()
{
    if (!m_updateDesc || !m_updateButton || !m_updater)
        return;
    const Updater::State st = m_updater->state();
    const QString cur = m_updater->currentVersion();
    QString desc;
    QString button = TR("检查更新");
    GlassButton::Kind kind = GlassButton::Ghost;
    bool busy = false, enabled = true;
    switch (st) {
    case Updater::Idle:
        desc = TR("当前版本 %1，从 GitHub 检查有没有新版本").arg(cur);
        break;
    case Updater::Checking:
        desc = TR("正在连接 GitHub…");
        busy = true;
        enabled = false;
        break;
    case Updater::UpToDate:
        desc = TR("已是最新版本（%1）").arg(cur);
        break;
    case Updater::Available:
        desc = TR("发现新版本 %1（当前 %2）").arg(m_updater->latestVersion(), cur);
        button = TR("下载更新");
        kind = GlassButton::Primary;
        break;
    case Updater::Downloading: {
        const double mb = 1024.0 * 1024.0;
        const qint64 total = m_updater->total();
        const int percent = total > 0 ? int(m_updater->received() * 100 / total) : 0;
        desc = total > 0 ? TR("正在下载 %1 · %2%（%3 / %4 MB）")
                               .arg(m_updater->latestVersion())
                               .arg(percent)
                               .arg(m_updater->received() / mb, 0, 'f', 1)
                               .arg(total / mb, 0, 'f', 1)
                         : TR("正在下载 %1…").arg(m_updater->latestVersion());
        button = TR("取消");
        kind = GlassButton::Subtle;
        break;
    }
    case Updater::Installing:
        desc = TR("正在安装 %1…（课程表等你的文件不会被替换）").arg(m_updater->latestVersion());
        busy = true;
        enabled = false;
        break;
    case Updater::Restarting:
        desc = TR("已更新到 %1，正在重新启动…").arg(m_updater->latestVersion());
        kind = GlassButton::Success;
        button = TR("完成");
        enabled = false;
        break;
    case Updater::Failed:
        desc = m_updater->errorText();
        button = TR("重试");
        break;
    }
    m_updateDesc->setText(desc);
    if (m_updateButton->text() != button)
        m_updateButton->setText(button);
    if (m_updateButton->kind() != kind)
        m_updateButton->setKind(kind);
    if (m_updateButton->isBusy() != busy)
        m_updateButton->setBusy(busy);
    m_updateButton->setEnabled(enabled);
    // 状态变化时的顶部提示（下载进度这类高频变化不弹）
    if (st != m_lastUpdateState) {
        if (st == Updater::UpToDate)
            showToast(TR("已是最新版本"));
        else if (st == Updater::Failed)
            showToast(TR("更新失败"), true);
        else if (st == Updater::Restarting)
            showToast(TR("更新完成，正在重新启动"));
        m_lastUpdateState = st;
    }
}

// 检查到新版本：询问是否下载（附上这一版的更新说明）
void SettingsDialog::promptUpdate()
{
    if (m_updatePromptOpen || !m_updater || m_updater->state() != Updater::Available)
        return;
    m_updatePromptOpen = true;
    // 更新说明最多约 520 字，窗口高度按正文实际折行数估算（宽 500 的窗口正文约 440px 宽）
    QString notes = m_updater->releaseNotes();
    if (notes.size() > 520)
        notes = notes.left(520).trimmed() + QStringLiteral("…");
    QString text = TR("发现新版本 %1（当前 %2）。是否下载并更新？下载完成后会自动替换程序文件并重新启动；"
                      "课程表、日志等你自己的文件保持不变。")
                       .arg(m_updater->latestVersion(), m_updater->currentVersion());
    if (!notes.isEmpty())
        text += QStringLiteral("\n\n") + TR("更新内容：") + QStringLiteral("\n") + notes;
    QFont bodyFont = font();
    bodyFont.setPixelSize(14);
    const QFontMetrics fm(bodyFont);
    int lines = 0;
    for (const QString &para : text.split(u'\n'))
        lines += std::max(1, int(std::ceil(fm.horizontalAdvance(para) / 430.0)));
    const int height = std::clamp(140 + lines * fm.lineSpacing(), 220, 640);
    ConfirmDialog dialog(this, TR("发现新版本"), text, TR("下载并更新"), QColor(), QSize(500, height));
    const bool yes = dialog.exec() == QDialog::Accepted;
    m_updatePromptOpen = false;
    if (yes && m_updater->state() == Updater::Available)
        m_updater->download();
}

void SettingsDialog::addReloader(int section, std::function<void()> reload)
{
    if (section >= 0 && section < AppSettings::SectionCount)
        m_reloaders[section].append(std::move(reload));
}

// 某一页恢复默认后：刷新那一页的控件，并把改动作用到时钟 / 日志
void SettingsDialog::applyReset(int section)
{
    for (const auto &reload : m_reloaders[section])
        reload();
    switch (section) {
    case AppSettings::SectionStartup:
        if (m_refreshAlignState)
            m_refreshAlignState();
        break;
    case AppSettings::SectionTime:
        if (m_timeConfigChanged)
            m_timeConfigChanged();
        break;
    case AppSettings::SectionAppearance:
        // 时间行的默认字号随显示方式变（玻璃 40 / 其余 36）：“文字”页的字号框跟着刷新
        if (QLineEdit *e = m_fontSizeEdits[AppSettings::LineTime])
            e->setText(QString::number(effectiveFontSize(AppSettings::LineTime)));
        notifyAppearance();
        break;
    case AppSettings::SectionGlass:
    case AppSettings::SectionText:
    case AppSettings::SectionTransparency:
        notifyAppearance();
        break;
    case AppSettings::SectionTimetable:
        if (m_scheduleChanged)
            m_scheduleChanged();
        break;
    case AppSettings::SectionLogs:
        Log::reconfigure();
        for (const auto &reload : m_reloaders[section])
            reload(); // 日志按新设置重新打开后，路径显示再刷新一次
        break;
    default:
        break;
    }
}

void SettingsDialog::resetSection(int section)
{
    if (section < 0 || section >= AppSettings::SectionCount)
        return;
    static const char *const kPages[AppSettings::SectionCount] = {"启动", "时间", "外观", "液态玻璃", "文字",
                                                                   "透明度", "课程表", "倒计时", "日志"};
    const QString pageName = I18n::text(QString::fromUtf8(kPages[section]));
    const bool countdowns = section == AppSettings::SectionCountdowns;
    const int n = countdowns ? int(AppSettings::countdowns().size()) : 0;
    if (countdowns && n == 0) {
        showToast(TR("还没有倒计时"));
        return;
    }
    ConfirmDialog dialog(this, countdowns ? TR("清空倒计时") : TR("重置“%1”设置").arg(pageName),
                         countdowns ? I18n::textN(QStringLiteral("确定要删除全部 %1 个倒计时吗？此操作无法撤销。"), n).arg(n)
                                    : TR("确定要把“%1”页的设置恢复为默认值吗？").arg(pageName),
                         countdowns ? TR("清空") : TR("重置"));
    if (dialog.exec() != QDialog::Accepted)
        return;
    AppSettings::resetSection(AppSettings::Section(section));
    applyReset(section);
    showToast(countdowns ? TR("已清空倒计时") : TR("已重置“%1”设置").arg(pageName));
}

void SettingsDialog::resetAllSettings()
{
    ConfirmDialog dialog(this, TR("重置全部设置"),
                         TR("确定要把全部设置恢复为默认值吗？\n倒计时、课程表、语言、天气城市和开机自启动不会改变。"),
                         TR("全部重置"));
    if (dialog.exec() != QDialog::Accepted)
        return;
    AppSettings::resetAll();
    for (int s = 0; s < AppSettings::SectionCount; ++s) {
        if (s != AppSettings::SectionCountdowns)
            applyReset(s);
    }
    showToast(TR("已重置全部设置"));
}

void SettingsDialog::chooseWeatherCity()
{
    CityPickerDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    AppSettings::WeatherCity city;
    if (!dialog.useAuto()) {
        const Weather::Place p = dialog.place();
        if (p.provider.isEmpty())
            return;
        city.provider = p.provider;
        city.id = p.id;
        city.name = p.name;
        city.region = p.region;
        city.lat = p.lat;
        city.lon = p.lon;
    }
    AppSettings::setWeatherCity(city);
    for (const auto &reload : m_reloaders[AppSettings::SectionAppearance])
        reload();
    Weather::Service::instance()->refresh();
    showToast();
}

bool SettingsDialog::editCountdownDialog(const QString &title, QString &name, QDate &date)
{
    CountdownEditDialog dialog(this, title, name, date);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    name = dialog.name();
    date = dialog.date();
    return !name.isEmpty();
}

void SettingsDialog::setAlignmentApplier(std::function<void(const QString &)> applier)
{
    m_alignmentApplier = std::move(applier);
}

void SettingsDialog::setAlignmentChecker(std::function<bool(const QString &)> checker)
{
    m_alignmentChecker = std::move(checker);
}

void SettingsDialog::setCountdownsChanged(std::function<void()> callback)
{
    m_countdownsChanged = std::move(callback);
}

void SettingsDialog::setTimeConfigChanged(std::function<void()> callback)
{
    m_timeConfigChanged = std::move(callback);
}

void SettingsDialog::setTimeSyncCommit(std::function<void(const QDateTime &)> callback)
{
    m_timeSyncCommit = std::move(callback);
}

void SettingsDialog::setAppearanceChanged(std::function<void()> callback)
{
    m_appearanceChanged = std::move(callback);
}

void SettingsDialog::setScheduleChanged(std::function<void()> callback)
{
    m_scheduleChanged = std::move(callback);
}

void SettingsDialog::setOpacityPreview(std::function<void(int)> callback)
{
    m_opacityPreview = std::move(callback);
}

void SettingsDialog::setLanguageChanged(std::function<void()> callback)
{
    m_languageChanged = std::move(callback);
}

void SettingsDialog::setGlassPreview(std::function<void(const AppSettings::GlassParams &)> callback)
{
    m_glassPreview = std::move(callback);
}

void SettingsDialog::showPageForTesting(int page)
{
    if (page < 0 || page >= PageCount)
        return;
    m_nav->setCurrentRow(page);
    m_pages->setCurrentIndex(page);
}

bool SettingsDialog::eventFilter(QObject *watched, QEvent *event)
{
    // 点击数值编辑框以外的任意位置 → 提交未落盘的修改；点击编辑框本体不提交。
    // 只认控件级事件：同一次点击会先以窗口（QWidgetWindow）身份过一遍应用级过滤器，
    // 旧实现按那一遍判断，“点进编辑框本身”也被当成框外点击——输入了一半的 “-”、
    // 清空待重填的框都会被回退
    if (event->type() == QEvent::MouseButtonPress && watched->isWidgetType()) {
        if (watched != m_rateEdit)
            commitRateEdit();
        if (watched != m_durationEdit)
            commitDurationEdit();
        if (watched != m_offsetEdit)
            commitOffsetEdit();
        for (int line = 0; line < AppSettings::LineCount; ++line) {
            if (m_fontSizeEdits[line] && watched != m_fontSizeEdits[line])
                commitFontSizeEdit(line);
        }
    }
    return GlassDialog::eventFilter(watched, event);
}

void SettingsDialog::showEvent(QShowEvent *event)
{
    GlassDialog::showEvent(event);
    // 打开时按时钟实际位置判定“立即更改”状态（构造时 checker 尚未注入）
    if (m_refreshAlignState)
        m_refreshAlignState();
    // 无边框窗口需要主动抢一次前台，否则第一次点击会被系统用来激活窗口
    activateWindow();
    raise();
    m_dissolving = false;
    m_mouseWasDown = false;
    m_clickWatch.setInterval(40);
    m_clickWatch.start();
}

void SettingsDialog::hideEvent(QHideEvent *event)
{
    m_clickWatch.stop();
    GlassDialog::hideEvent(event);
}

void SettingsDialog::watchBlockedClick()
{
#ifdef Q_OS_WIN
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool pressed = down && !m_mouseWasDown;
    m_mouseWasDown = down;
    if (!pressed || !m_dragWindow)
        return;

    POINT cursor{};
    if (!GetCursorPos(&cursor))
        return;
    RECT rect{};
    if (!GetWindowRect(reinterpret_cast<HWND>(m_dragWindow->winId()), &rect))
        return;
    if (cursor.x < rect.left || cursor.x >= rect.right || cursor.y < rect.top || cursor.y >= rect.bottom)
        return;

    // 模态期间这次点击被系统吞掉（伴随提示音）：闪任务栏按钮 + 设置窗口果冻摇头，
    // 指出“先把我关了”
    FLASHWINFO info{};
    info.cbSize = sizeof(info);
    info.hwnd = reinterpret_cast<HWND>(winId());
    info.dwFlags = FLASHW_TRAY;
    info.uCount = 3;
    info.dwTimeout = 0;
    FlashWindowEx(&info);
    activateWindow();
    raise();
    shake();
#endif
}

void SettingsDialog::showToast(const QString &text, bool error)
{
    toast(text.isEmpty() ? TR("修改成功") : text, error);
}

void SettingsDialog::refreshPriorityState()
{
    const bool high = isHighPriorityEnabled();
    const bool autoStart = high || isAutoStartEnabled();
    // 勾选状态 = 当前是否随登录启动（普通 Run 键或高优先级任务）
    {
        const QSignalBlocker blocker(m_autoStartBox);
        m_autoStartBox->setChecked(autoStart);
    }
    // 未开启开机自启动时，高优先级按钮置灰不可点；已开启高优先级时为绿色“移除”
    m_priorityButton->setText(high ? TR("移除高优先级") : TR("设置高优先级"));
    m_priorityButton->setKind(high ? GlassButton::Success : GlassButton::Ghost);
    m_priorityButton->setEnabled(autoStart);
    m_autoStartDesc->setText(high ? TR("由高优先级任务在登录时以管理员权限启动")
                                  : TR("登录 Windows 后自动启动时钟"));
}

// 数值编辑框提交：非法回退已存值，越界钳位回显；值有变化才写存储并弹提示
// （回车 / 失焦 / 全局“点击框外”共用，值比较天然去重）
void SettingsDialog::commitRateEdit()
{
    if (!m_rateEdit)
        return;
    bool ok = false;
    const int v = m_rateEdit->text().toInt(&ok);
    if (!ok) {
        m_rateEdit->setText(QString::number(AppSettings::contrastRefreshRate()));
        return;
    }
    const int clamped = qBound(1, v, 30);
    if (clamped != AppSettings::contrastRefreshRate()) {
        AppSettings::setContrastRefreshRate(clamped);
        showToast();
    }
    if (m_rateEdit->text() != QString::number(clamped))
        m_rateEdit->setText(QString::number(clamped));
}

void SettingsDialog::commitDurationEdit()
{
    if (!m_durationEdit)
        return;
    bool ok = false;
    const int v = m_durationEdit->text().toInt(&ok);
    if (!ok) {
        m_durationEdit->setText(QString::number(AppSettings::clickTransparencyDuration()));
        return;
    }
    const int clamped = qBound(1, v, 60);
    if (clamped != AppSettings::clickTransparencyDuration()) {
        AppSettings::setClickTransparencyDuration(clamped);
        showToast();
    }
    if (m_durationEdit->text() != QString::number(clamped))
        m_durationEdit->setText(QString::number(clamped));
}

void SettingsDialog::commitOffsetEdit()
{
    if (!m_offsetEdit)
        return;
    bool ok = false;
    const int v = m_offsetEdit->text().toInt(&ok);
    if (!ok) {
        m_offsetEdit->setText(signedText(qRound(AppSettings::timeOffsetSeconds())));
        return;
    }
    const int clamped = qBound(-600, v, 600);
    if (clamped != qRound(AppSettings::timeOffsetSeconds())) {
        AppSettings::setTimeOffsetSeconds(clamped);
        showToast();
    }
    if (m_offsetEdit->text() != signedText(clamped))
        m_offsetEdit->setText(signedText(clamped));
}
