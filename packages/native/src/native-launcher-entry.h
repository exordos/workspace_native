#pragma once

#include <QtGlobal>

#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariantMap>

namespace workspace::launcherEntry {

inline const QString interface = QStringLiteral("com.canonical.Unity.LauncherEntry");

inline void publish(const QVariantMap &properties)
{
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    auto update = QDBusMessage::createSignal(QStringLiteral("/com/canonical/Unity/LauncherEntry"),
        interface, QStringLiteral("Update"));
    update << QStringLiteral("application://com.exordos.workspace.native.preview.desktop") << properties;
    bus.send(update);
}

} // namespace workspace::launcherEntry
#endif
