#include "native-font-features.h"

#include <QGuiApplication>

namespace workspace {

QFont NativeFontFeatures::sidebarRowTimeFont() const
{
    QFont font = QGuiApplication::font();
    font.setPixelSize(12);
    font.setFeature(QFont::Tag("tnum"), 1);
    return font;
}

} // namespace workspace
