#pragma once

#include <QImage>
#include <QQuickImageProvider>
#include <QSize>
#include <QString>

namespace workspace {

// Issue #1162: Qt Quick's software adaptation renders no shader effects, so a
// glyph slot that tints its white mask at runtime with a MultiEffect layer
// comes out as an empty slot on the raster fallback (Bug #1162). This provider
// bakes the palette tint into the very same vendored mask variant with
// QPainter, so QML can load the pre-tinted raster whenever the active
// scene-graph backend cannot run the colorization shader. Request ids are
// "<rrggbb>/<name>.svg", e.g. image://masked-icons/707070/bell_off.svg.
class MaskedIconProvider final : public QQuickImageProvider {
public:
    MaskedIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
    // Pure seam used by both requestImage and tests: renders the vendored
    // white mask <name> at <size> and flat-fills <tintHex> ("#rrggbb") over it
    // with SourceIn, mirroring the MultiEffect colorization result (a full
    // colorization of a white mask is exactly the flat tint). Returns a null
    // image when the mask is missing or the color does not parse.
    static QImage tintedMask(const QString &name, const QString &tintHex, const QSize &size);
};

} // namespace workspace
