#pragma once

#include <QObject>
#include <QQuickTextDocument>

namespace workspace {

class NativeMessageTypography final : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    Q_INVOKABLE void attach(QQuickTextDocument *textDocument) const;
};

} // namespace workspace
