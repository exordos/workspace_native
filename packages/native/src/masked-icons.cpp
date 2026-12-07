#include "masked-icons.h"

#include <QColor>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QSvgRenderer>

namespace workspace {

namespace {
// The baked raster depends only on (name, tint, size): four palettes x two
// modes x a handful of sidebar glyphs. The cap only bounds pathological ids.
constexpr int MaximumBakedRasters = 64;

QHash<QString, QImage> &bakedCache()
{
    static QHash<QString, QImage> cache;
    return cache;
}

QMutex &bakedCacheMutex()
{
    static QMutex mutex;
    return mutex;
}
} // namespace

MaskedIconProvider::MaskedIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage MaskedIconProvider::tintedMask(const QString &name, const QString &tintHex, const QSize &size)
{
    QColor tint;
    tint.setNamedColor(tintHex);
    if (!tint.isValid() || name.isEmpty() || !size.isValid() || size.isEmpty())
        return QImage();
    // The masked variants are qrc resources of the ui library; render through
    // QSvgRenderer so the raster path never depends on the runtime image
    // format plugin loading.
    QSvgRenderer renderer(QStringLiteral(":/workspace/icons-masked/") + name);
    if (!renderer.isValid())
        return QImage();
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        renderer.render(&painter, QRectF(QPointF(0.0, 0.0), QSizeF(size)));
    }
    {
        QPainter tinting(&image);
        tinting.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tinting.fillRect(image.rect(), tint);
    }
    return image;
}

QImage MaskedIconProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    // QML assembles "<hex6>/<name>.svg"; keep the parts free of separators so
    // no URL query/fragment normalisation can drop the tint token.
    const int slash = id.indexOf(QLatin1Char('/'));
    if (slash <= 0 || slash >= id.size() - 1)
        return QImage();
    const QString tintHex = QStringLiteral("#") + id.left(slash);
    const QString name = id.mid(slash + 1);
    const QSize target = requestedSize.isValid() && !requestedSize.isEmpty()
        ? requestedSize : QSize(16, 16);
    const QString key = id + QLatin1Char('@') + QString::number(target.width())
        + QLatin1Char('x') + QString::number(target.height());
    {
        QMutexLocker locker(&bakedCacheMutex());
        const auto found = bakedCache().constFind(key);
        if (found != bakedCache().constEnd()) {
            if (size)
                *size = found->size();
            return *found;
        }
    }
    const QImage baked = tintedMask(name, tintHex, target);
    if (baked.isNull())
        return QImage();
    {
        QMutexLocker locker(&bakedCacheMutex());
        if (bakedCache().size() < MaximumBakedRasters)
            bakedCache().insert(key, baked);
    }
    if (size)
        *size = baked.size();
    return baked;
}

} // namespace workspace
