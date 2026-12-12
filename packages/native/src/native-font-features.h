#pragma once

#include <QFont>
#include <QObject>

namespace workspace {

// Issue #1508 (docs/NATIVE_DESKTOP_SIDEBAR_PREVIEWS.md): the reference renders the sidebar
// row timestamp with the OpenType tabular-nums feature (sidebar-chat-row-meta.ui.tsx,
// `text-xs tabular-nums`). QML exposes no font-feature API on the Text `font` group, so
// the feature is applied through this C++ helper via QFont::setFeature.
class NativeFontFeatures final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    // The sidebar row/topic timestamp font: the application font at the reference 12 px
    // size (text-xs) with the `tnum` feature applied so digit columns keep a fixed advance.
    Q_INVOKABLE QFont sidebarRowTimeFont() const;
};

} // namespace workspace
