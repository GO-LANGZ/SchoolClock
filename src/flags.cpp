#include "flags.h"

#include <QBrush>
#include <QHash>
#include <QIconEngine>
#include <QImage>
#include <QPaintDevice>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QSvgRenderer>

#include <algorithm>

#include "i18n.h" // 最后包含：TR 宏不影响任何其他头文件

namespace {

QString resourceFor(I18n::Lang lang)
{
    switch (lang) {
    case I18n::Lang::ZhHK:
        return QStringLiteral(":/assets/flags/hk.svg");
    case I18n::Lang::ZhTW:
        return QStringLiteral(":/assets/flags/tw.svg");
    case I18n::Lang::En:
        return QStringLiteral(":/assets/flags/gb.svg");
    case I18n::Lang::ZhHans:
    default:
        return QStringLiteral(":/assets/flags/cn.svg");
    }
}

// 圆角小旗：按物理像素矢量渲染后裁圆角、描细边。结果带 devicePixelRatio（按逻辑尺寸绘制）；
// 同一面旗同一物理尺寸只渲染一次（切换语言重建设置页时直接取缓存）
QImage renderBadge(I18n::Lang lang, const QSize &logical, qreal dpr)
{
    const QSize phys(std::max(1, qRound(logical.width() * dpr)), std::max(1, qRound(logical.height() * dpr)));
    static QHash<QString, QImage> cache;
    const QString key = QStringLiteral("%1|%2x%3").arg(int(lang)).arg(phys.width()).arg(phys.height());
    QImage out = cache.value(key);
    if (out.isNull()) {
        // 1) 旗面铺满整幅（DPR=1 的像素：纹理笔刷会把图像自带的 DPR 再乘一遍）
        QImage flag(phys, QImage::Format_ARGB32_Premultiplied);
        flag.fill(Qt::transparent);
        {
            QSvgRenderer svg(resourceFor(lang));
            QPainter fp(&flag);
            fp.setRenderHint(QPainter::Antialiasing);
            svg.render(&fp, QRectF(QPointF(0, 0), QSizeF(phys)));
        }
        // 2) 圆角裁切（抗锯齿）+ 一圈细描边
        out = QImage(phys, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        {
            QPainter p(&out);
            p.setRenderHint(QPainter::Antialiasing);
            const QRectF box(QPointF(0, 0), QSizeF(phys));
            const qreal radius = std::min(2.6 * dpr, phys.height() / 3.0);
            QPainterPath shape;
            shape.addRoundedRect(box, radius, radius);
            p.fillPath(shape, QBrush(flag));
            const qreal w = std::max(1.0, 0.8 * dpr);
            const qreal h = w / 2.0;
            p.setPen(QPen(QColor(0, 0, 0, 52), w));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(box.adjusted(h, h, -h, -h), radius - h, radius - h);
        }
        cache.insert(key, out);
    }
    out.setDevicePixelRatio(dpr);
    return out;
}

class FlagIconEngine : public QIconEngine
{
public:
    explicit FlagIconEngine(I18n::Lang lang)
        : m_lang(lang)
    {
    }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        if (rect.isEmpty())
            return;
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
        const QImage img = renderBadge(m_lang, rect.size(), dpr);
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        if (mode == QIcon::Disabled)
            painter->setOpacity(painter->opacity() * 0.45);
        painter->drawImage(QRectF(rect), img);
        painter->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State, qreal scale) override
    {
        QImage img = renderBadge(m_lang, size, scale).copy();
        img.setDevicePixelRatio(scale);
        if (mode == QIcon::Disabled) {
            QPainter p(&img);
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            p.fillRect(img.rect(), QColor(0, 0, 0, 115));
        }
        return QPixmap::fromImage(img);
    }

    QIconEngine *clone() const override { return new FlagIconEngine(m_lang); }
    QString key() const override { return QStringLiteral("SchoolClockFlag"); }

private:
    I18n::Lang m_lang;
};

} // namespace

namespace Flags {

QSize badgeSize()
{
    return QSize(21, 14);
}

QIcon forLanguage(I18n::Lang lang)
{
    return QIcon(new FlagIconEngine(lang));
}

} // namespace Flags
