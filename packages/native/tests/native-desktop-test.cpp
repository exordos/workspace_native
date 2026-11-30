#include "native-desktop.h"
#include "native-deeplink.h"

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QSignalSpy>
#include <QSystemTrayIcon>
#include <QTest>
#include <QWindow>
#ifdef Q_OS_LINUX
#include "linux-audio-backend.h"
#include <QDBusConnection>
#include <QLocalServer>
#include <QTemporaryDir>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#endif

using namespace workspace;

class NativeDesktopTest final : public QObject {
    Q_OBJECT
private slots:
#ifdef Q_OS_LINUX
    void linuxAudioBackendUsesPulseOnlyWhenAvailableAndRespectsOverrides()
    {
        QTemporaryDir runtime;
        QVERIFY(runtime.isValid());
        const auto backend = qgetenv("QT_AUDIO_BACKEND");
        const auto pulseServer = qgetenv("PULSE_SERVER");
        const auto pulseRuntime = qgetenv("PULSE_RUNTIME_PATH");
        const auto restoreEnvironment = qScopeGuard([&] {
            const auto restore = [](const char *name, const QByteArray &value) {
                if (value.isNull())
                    qunsetenv(name);
                else
                    qputenv(name, value);
            };
            restore("QT_AUDIO_BACKEND", backend);
            restore("PULSE_SERVER", pulseServer);
            restore("PULSE_RUNTIME_PATH", pulseRuntime);
        });
        qunsetenv("QT_AUDIO_BACKEND");
        qunsetenv("PULSE_SERVER");
        qputenv("PULSE_RUNTIME_PATH", QFile::encodeName(runtime.path()));

        QVERIFY(!configureLinuxAudioBackend());
        QVERIFY(!qEnvironmentVariableIsSet("QT_AUDIO_BACKEND"));

        QLocalServer pulse;
        QVERIFY(pulse.listen(runtime.filePath("native")));
        const QByteArray expected = qstrcmp(qVersion(), "6.10.2") == 0
            ? QByteArray("pulseaudio") : QByteArray();
        QCOMPARE(configureLinuxAudioBackend(), !expected.isNull());
        QCOMPARE(qgetenv("QT_AUDIO_BACKEND"), expected);

        pulse.close();
        qunsetenv("QT_AUDIO_BACKEND");
        qputenv("PULSE_SERVER", "tcp:pulse.example");
        QCOMPARE(configureLinuxAudioBackend(), !expected.isNull());
        QCOMPARE(qgetenv("QT_AUDIO_BACKEND"), expected);

        qputenv("QT_AUDIO_BACKEND", "pipewire");
        QVERIFY(!configureLinuxAudioBackend());
        QCOMPARE(qgetenv("QT_AUDIO_BACKEND"), QByteArray("pipewire"));

        qputenv("QT_AUDIO_BACKEND", "");
        QVERIFY(!configureLinuxAudioBackend());
        QVERIFY(qEnvironmentVariableIsSet("QT_AUDIO_BACKEND"));
        QVERIFY(qEnvironmentVariableIsEmpty("QT_AUDIO_BACKEND"));
    }

    void linuxDockBadgeFollowsUnreadAndClearsAtZero()
    {
        if (!qEnvironmentVariableIsSet("WORKSPACE_NATIVE_DOCK_BADGE_TEST_CHILD")) {
            const auto runner = QStandardPaths::findExecutable("dbus-run-session");
            if (runner.isEmpty()) QSKIP("Requires dbus-run-session to host a private launcher");
            QProcess child;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("WORKSPACE_NATIVE_DOCK_BADGE_TEST_CHILD", "1");
            environment.insert("QT_QPA_PLATFORM", "offscreen");
            child.setProcessEnvironment(environment);
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(runner, {"--", QCoreApplication::applicationFilePath(),
                "linuxDockBadgeFollowsUnreadAndClearsAtZero"});
            QVERIFY(child.waitForFinished(15000));
            const auto output = child.readAll();
            QCOMPARE(child.exitStatus(), QProcess::NormalExit);
            QVERIFY2(child.exitCode() == 0, output.constData());
            return;
        }
        auto bus = QDBusConnection::sessionBus();
        QVERIFY(bus.isConnected());
        const QString interface = "com.canonical.Unity.LauncherEntry";
        QVERIFY(bus.connect({}, {}, interface, "Update", this, SLOT(launcherUpdate(QString,QVariantMap))));
        const auto disconnect = qScopeGuard([&] {
            bus.disconnect({}, {}, interface, "Update", this, SLOT(launcherUpdate(QString,QVariantMap)));
            m_launcherUpdates.clear();
        });
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return false; });
        desktop.setUnreadCount(4);
        QTRY_COMPARE(m_launcherUpdates.size(), 1);
        QCOMPARE(m_launcherUpdates.last().value("count").typeId(), int(QMetaType::LongLong));
        QCOMPARE(m_launcherUpdates.last().value("count").toLongLong(), 1);
        QVERIFY(m_launcherUpdates.last().value("count-visible").toBool());
        QVERIFY(!m_launcherUpdates.last().contains("progress-visible"));

        {
            QVERIFY(bus.registerService("com.canonical.Unity"));
            const auto unregister = qScopeGuard([&] { bus.unregisterService("com.canonical.Unity"); });
            QTRY_COMPARE(m_launcherUpdates.size(), 2);
            QVERIFY(m_launcherUpdates.last().value("count-visible").toBool());
        }

        // A listener arriving late may use only a signal match and own no name.
        QVERIFY(bus.disconnect({}, {}, interface, "Update", this, SLOT(launcherUpdate(QString,QVariantMap))));
        m_launcherUpdates.clear();
        QVERIFY(bus.connect({}, {}, interface, "Update", this, SLOT(launcherUpdate(QString,QVariantMap))));
        QTRY_COMPARE_WITH_TIMEOUT(m_launcherUpdates.size(), 1, 3500);
        QVERIFY(m_launcherUpdates.last().value("count-visible").toBool());

        desktop.setUnreadCount(1);
        desktop.setUnreadCount(0);
        QTRY_COMPARE(m_launcherUpdates.size(), 2);
        QCOMPARE(m_launcherUpdates.last().value("count").toLongLong(), 0);
        QVERIFY(!m_launcherUpdates.last().value("count-visible").toBool());
        QTest::qWait(2200);
        QCOMPARE(m_launcherUpdates.size(), 2);
    }

    void launcherUpdate(const QString &application, const QVariantMap &properties)
    {
        if (application == "application://com.exordos.workspace.native.preview.desktop"
            && properties.contains("count")) m_launcherUpdates.append(properties);
    }
#endif

    void updateActionRequestsOneCheckAndStopsAfterQuit()
    {
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return false; });
        auto *tray = desktop.findChild<QSystemTrayIcon *>();
        QVERIFY(tray && tray->contextMenu());
        auto *action = tray->contextMenu()->findChild<QAction *>("trayCheckForUpdates");
        QVERIFY(action && action->isEnabled());
        QSignalSpy checks(&desktop, &NativeDesktop::checkForUpdatesRequested);
        action->trigger();
        QCOMPARE(checks.count(), 1);
        desktop.requestQuit();
        action->trigger();
        QCOMPARE(checks.count(), 1);
    }

    void closeHidesToAnAvailableTrayAndActivationCanRestoreTheSameWindow()
    {
        QWindow window;
        window.show();
        NativeDesktop desktop(&window, nullptr, [] { return true; });
        QSignalSpy activate(&desktop, &NativeDesktop::activateRequested);
        QSignalSpy quit(&desktop, &NativeDesktop::quitRequested);
        connect(&desktop, &NativeDesktop::activateRequested, &window, &QWindow::show);
        QVERIFY(window.isVisible());
        QVERIFY(!window.close());
        QVERIFY(!window.isVisible());
        QCOMPARE(quit.count(), 0);
        auto *tray = desktop.findChild<QSystemTrayIcon *>();
        QVERIFY(tray);
        QVERIFY(tray->isVisible());
        emit tray->activated(QSystemTrayIcon::Trigger);
        QCOMPARE(activate.count(), 1);
        QVERIFY(window.isVisible());
        emit tray->activated(QSystemTrayIcon::Context);
        QCOMPARE(activate.count(), 1);
    }

    void unavailableOrDisappearingTrayDoesNotTrapTheApplication()
    {
        bool available = false;
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [&available] { return available; });
        window.show();
        QVERIFY(window.close());
        QVERIFY(!window.isVisible());
        available = true;
        window.show();
        QVERIFY(!window.close());
        available = false;
        window.show();
        QVERIFY(window.close());
    }

    void explicitQuitFromAHiddenWindowIsDeliveredOnceAndCannotHideAgain()
    {
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return true; });
        QSignalSpy quit(&desktop, &NativeDesktop::quitRequested);
        QSignalSpy activate(&desktop, &NativeDesktop::activateRequested);
        window.show();
        QVERIFY(!window.close());
        auto *tray = desktop.findChild<QSystemTrayIcon *>();
        QVERIFY(tray && tray->contextMenu());
        auto *action = tray->contextMenu()->findChild<QAction *>("trayQuit");
        QVERIFY(action);
        action->trigger();
        action->trigger();
        QCOMPARE(quit.count(), 1);
        QVERIFY(!tray->isVisible());
        emit tray->activated(QSystemTrayIcon::Trigger);
        QCOMPARE(activate.count(), 0);
        auto *messenger = tray->contextMenu()->findChild<QAction *>("trayMessenger");
        QVERIFY(messenger);
        messenger->trigger();
        QCOMPARE(activate.count(), 0);
        window.show();
        QVERIFY(window.close());
    }

    void trayUsesSourceIconsAndOpensWorkspaceSections()
    {
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return false; });
        auto *tray = desktop.findChild<QSystemTrayIcon *>();
        QVERIFY(tray && tray->contextMenu());
        auto *menu = tray->contextMenu();
        QCOMPARE(menu->actions().first()->text(), QString("Workspace"));
        QVERIFY(!menu->actions().first()->isEnabled());
        const auto normal = tray->icon().pixmap(32, 32).toImage();
        QVERIFY(!normal.isNull());
#ifdef Q_OS_MACOS
        const QString base = ":/workspace/tray/tray-icon-mac";
#elif defined(Q_OS_LINUX)
        const QString base = ":/workspace/tray/tray-icon-linux";
#else
        const QString base = ":/workspace/tray/tray-icon";
#endif
        QCOMPARE(normal, QIcon(base + ".png").pixmap(32, 32).toImage());
        desktop.setUnreadCount(12);
        QCOMPARE(menu->actions().first()->text(), QString("Workspace (12)"));
        const auto unread = tray->icon().pixmap(32, 32).toImage();
        QVERIFY(!unread.isNull());
        QVERIFY(unread != normal);
        QCOMPARE(unread, QIcon(base + "-unread.png").pixmap(32, 32).toImage());
        desktop.setUnreadCount(-1);
        QCOMPARE(menu->actions().first()->text(), QString("Workspace"));
        QSignalSpy section(&desktop, &NativeDesktop::sectionRequested);
        QSignalSpy activate(&desktop, &NativeDesktop::activateRequested);
        for (const auto &route : {QStringLiteral("calendar"), QStringLiteral("mail")}) {
            auto name = route;
            name[0] = name[0].toUpper();
            auto *action = menu->findChild<QAction *>("tray" + name);
            QVERIFY(action && action->isEnabled());
            action->trigger();
            QCOMPARE(section.count(), 1);
            QCOMPARE(section.takeFirst().first().toString(), route);
        }
        auto *messenger = menu->findChild<QAction *>("trayMessenger");
        QVERIFY(messenger && messenger->isEnabled());
        messenger->trigger();
        QCOMPARE(activate.count(), 1);
    }

    // Issue #86: while a call is active the tray tooltip carries the room
    // (docs/NATIVE_DESKTOP_CALL_AWARENESS.md); unread refreshes must keep the
    // suffix, and the bare app-name tooltip returns with the call.
    void activeCallRenamesTheTrayTooltipAndRestoresTheBareName()
    {
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return false; });
        auto *tray = desktop.findChild<QSystemTrayIcon *>();
        QVERIFY(tray);
        QCOMPARE(tray->toolTip(), QString("Workspace"));
        desktop.setCallState("standup", -1);
        QCOMPARE(tray->toolTip(), QString("Workspace - In call: standup"));
        desktop.setCallState("standup", 5);
        QCOMPARE(tray->toolTip(), QString("Workspace - In call: standup (5 participants)"));
        desktop.setUnreadCount(7); // the unread repaint must keep the call
        QCOMPARE(tray->toolTip(), QString("Workspace - In call: standup (5 participants)"));
        QCOMPARE(tray->contextMenu()->actions().first()->text(), QString("Workspace (7)"));
        desktop.setCallState(QString(), -1);
        QCOMPARE(tray->toolTip(), QString("Workspace"));
    }

    void desktopQuitShortcutRequestsTheSameGracefulShutdown()
    {
        QWindow window;
        NativeDesktop desktop(&window, nullptr, [] { return true; });
        QSignalSpy quit(&desktop, &NativeDesktop::quitRequested);
        window.show();
        window.requestActivate();
        QTRY_COMPARE(QGuiApplication::focusWindow(), &window);
#ifdef Q_OS_MACOS
        QTest::keyClick(&window, Qt::Key_Q, Qt::MetaModifier);
#else
        QTest::keyClick(&window, Qt::Key_Q, Qt::ControlModifier);
#endif
        QTRY_COMPARE(quit.count(), 1);
    }

    void deepLinkAcceptsEveryWhitelistedRouteShape()
    {
        const QString uuid = "66666666-6666-4666-8666-666666666666";
        const QString upperUuid = "66666666-6666-4666-8666-66666666666A";
        const QList<QPair<QString, QString>> accepted = {
            {"ew://open/", "/"},
            {"ew://open", "/"},
            {"ew://open/calendar", "/calendar"},
            {"ew://open/calendar/", "/calendar/"},
            {"ew://open/mail", "/mail"},
            {"ew://open/calls?tab=1", "/calls?tab=1"},
            {"ew://open/services", "/services"},
            {"ew://open/services/", "/services/"},
            {"ew://open/all-services", "/all-services"},
            {"ew://open/services?tab=1", "/services?tab=1"},
            {"ew://open/licenses#top", "/licenses#top"},
            {"ew://open/settings", "/settings"},
            {"ew://open/logs", "/logs"},
            {"ew://open/settings/logs", "/settings/logs"},
            {"ew://open/settings/logs/", "/settings/logs/"},
            {"ew://open/org/acme/settings/logs", "/org/acme/settings/logs"},
            {"ew://open/org/acme", "/org/acme"},
            {"ew://open/org/acme/", "/org/acme/"},
            {"ew://open/org/acme/settings?x=1#h", "/org/acme/settings?x=1#h"},
            {"ew://open/org/acme/services", "/org/acme/services"},
            {"ew://open/org/acme/all-services", "/org/acme/all-services"},
            {"ew://open/org/acme/all-services?x=1#h", "/org/acme/all-services?x=1#h"},
            {"ew://open/org/acme/project/p1/messenger", "/org/acme/project/p1/messenger"},
            {"ew://open/org/acme/project/p1/inbox", "/org/acme/project/p1/inbox"},
            {"ew://open/org/acme/project/p1/feed", "/org/acme/project/p1/feed"},
            {"ew://open/org/acme/project/p1/activity/anything", "/org/acme/project/p1/activity/anything"},
            {"ew://open/org/acme/project/p1/activity/reactions",
                "/org/acme/project/p1/activity/reactions"},
            {"ew://open/org/acme/project/p1/message/" + uuid, "/org/acme/project/p1/message/" + uuid},
            {"ew://open/org/acme/project/p1/message/" + upperUuid, "/org/acme/project/p1/message/" + upperUuid},
            {"ew://open/org/acme/project/p1/message/" + uuid + "?focused=1",
                "/org/acme/project/p1/message/" + uuid + "?focused=1"},
            {"ew://open/org/acme/project/p1/stream/aaaaaaaa", "/org/acme/project/p1/stream/aaaaaaaa"},
            {"ew://open/org/acme/project/p1/stream/aaaaaaaa/topic/bbbbbbbb",
                "/org/acme/project/p1/stream/aaaaaaaa/topic/bbbbbbbb"},
            {"ew://open/org/acme/project/p1/stream/aaaaaaaa/topic/bbbbbbbb/?x=1#y",
                "/org/acme/project/p1/stream/aaaaaaaa/topic/bbbbbbbb/?x=1#y"},
            {"EW://open/calendar", "/calendar"},
            {"ew://OPEN/calendar", "/calendar"},
            {"ew://open/org/" + QString(506, 'a'), "/org/" + QString(506, 'a')},
        };
        for (const auto &[url, expected] : accepted) {
            const auto route = workspace::parseExternalDeepLink(url);
            QVERIFY2(route.has_value(), qPrintable(QStringLiteral("rejected: %1").arg(url)));
            QCOMPARE(*route, expected);
        }
    }

    void deepLinkRejectsEveryDocumentedEscapeAndShape()
    {
        const QString uuid = "66666666-6666-4666-8666-666666666666";
        const QStringList rejected = {
            QString(),
            QString("   "),
            QStringLiteral("ew://open/org/a\\b"),
            QStringLiteral("ew://open/cal endar"),
            QStringLiteral("ew://open/calendar\n"),
            QStringLiteral("ew://open/cal\rendar"),
            QStringLiteral("ew://open/cal\u0001endar"),
            QStringLiteral("https://open/calendar"),
            QStringLiteral("ew://evil/calendar"),
            QStringLiteral("ew://open:8443/calendar"),
            QStringLiteral("ew://user@open/calendar"),
            QStringLiteral("ew://user:pass@open/calendar"),
            QStringLiteral("ew://open//calendar"),
            QStringLiteral("ew://open/other"),
            QStringLiteral("ew://open/org"),
            QStringLiteral("ew://open/unknown/settings"),
            QStringLiteral("ew://open/calendar/extra"),
            QStringLiteral("ew://open/org/acme/unknown"),
            QStringLiteral("ew://open/org/acme/project/p1/unknown"),
            // Issue #43: activity collections are registered under the project
            // scope only (app-route-definitions.tsx:180), so the bare form is
            // not a reference route and stays outside the whitelist.
            QStringLiteral("ew://open/activity/reactions"),
            QStringLiteral("ew://open/org/acme/project/p1/stream/s/topic/t/deeper"),
            QStringLiteral("ew://open/org/acme/project/p1/message/not-a-uuid"),
            QStringLiteral("ew://open/org/acme/project/p1/message/"),
            QStringLiteral("ew://open/org/acme/project/p1/message/66666666-6666-4666-8666-66666666666"),
            QStringLiteral("ew://open/org/a%2Fb"),
            QStringLiteral("ew://open/org/a%2fb/settings"),
            QStringLiteral("ew://open/settings%5Cx"),
            QStringLiteral("ew://open/settings%00"),
            QStringLiteral("ew://open/settings%0A"),
            QStringLiteral("ew://open/settings%0d"),
            QStringLiteral("ew://open/org/acme/project/p1/message/") + uuid + QStringLiteral("?x=%2F"),
            QStringLiteral("ew://open/org/") + QString(508, 'a'),
            QStringLiteral("javascript:alert(1)"),
        };
        for (const auto &value : rejected)
            QVERIFY2(!workspace::parseExternalDeepLink(value).has_value(),
                qPrintable(QStringLiteral("accepted: %1").arg(value)));
    }

    void profileShareHashSurvivesExistingRouteAndQuery()
    {
        const QString uuid = "aa000000-0000-0000-0000-000000000123";
        const QList<QPair<QString, QString>> urls{
            {"ew://open/?view=all#user/" + uuid, "/?view=all#user/" + uuid},
            {"ew://open/org/acme#user/" + uuid, "/org/acme#user/" + uuid},
            {"ew://open/org/acme/project/p1/messenger?view=all#USER/" + uuid,
                "/org/acme/project/p1/messenger?view=all#USER/" + uuid},
        };
        for (const auto &[url, expected] : urls) {
            const auto route = workspace::parseExternalDeepLink(url);
            QVERIFY2(route.has_value(), qPrintable(url));
            QCOMPARE(*route, expected);
            const auto user = workspace::parseProfileShareRoute(*route);
            QVERIFY(user.has_value());
            QCOMPARE(*user, uuid);
        }
    }

    void messageRouteExtractionReadsTheMessageTriple()
    {
        const QString uuid = "66666666-6666-4666-8666-666666666666";
        const QString project = "11111111-1111-4111-8111-111111111111";
        const auto found = workspace::parseMessageRoute("/org/acme/project/" + project + "/message/" + uuid + "?x=1");
        QVERIFY(found.has_value());
        QCOMPARE(found->org, QString("acme"));
        QCOMPARE(found->project, project);
        QCOMPARE(found->message, uuid);
        QVERIFY(!workspace::parseMessageRoute("/org/acme/project/" + project + "/stream/aaaaaaaa").has_value());
        QVERIFY(!workspace::parseMessageRoute("/calendar").has_value());
    }

    // Issue #43: the activity deeplink carries its own collection segment, so
    // /activity/reactions resolves to the reactions unsupported-state view
    // (activity-page.ui.tsx:569-571) instead of falling through to the default
    // activity view like an unrecognised route does.
    void activityRouteExtractionResolvesTheReactionsCollection()
    {
        const auto reactions = workspace::parseActivityRoute(
            "/org/acme/project/p1/activity/reactions");
        QVERIFY(reactions.has_value());
        QCOMPARE(reactions->org, QString("acme"));
        QCOMPARE(reactions->project, QString("p1"));
        QCOMPARE(reactions->collection, QString("reactions"));
        for (const auto *collection : {"mentions", "starred", "drafts", "favorites"}) {
            const auto route = workspace::parseActivityRoute(
                QStringLiteral("/org/acme/project/p1/activity/%1").arg(collection));
            QVERIFY2(route.has_value(), collection);
            QCOMPARE(route->collection, QString(collection));
        }
        const auto withQuery = workspace::parseActivityRoute(
            "/org/acme/project/p1/activity/reactions?x=1#top");
        QVERIFY(withQuery.has_value());
        QCOMPARE(withQuery->collection, QString("reactions"));
        QVERIFY(!workspace::parseActivityRoute("/org/acme/project/p1/activity").has_value());
        QVERIFY(!workspace::parseActivityRoute("/org/acme/project/p1/inbox").has_value());
        QVERIFY(!workspace::parseActivityRoute("/activity/reactions").has_value());
        QVERIFY(!workspace::parseActivityRoute("/calendar").has_value());
    }

    void organizationRouteIdMatchesTheSourceDerivation()
    {
        QCOMPARE(workspace::orgRouteIdFromOrigin(QUrl("https://app.example.com")), QString("app.example.com"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QUrl("https://App.Example.com:8443")),
                 QString("app.example.com-8443"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QUrl("http://localhost:3000")), QString("localhost-3000"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QUrl("http://localhost:80")), QString("localhost"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QUrl("https://127.0.0.1:8080")), QString("127.0.0.1-8080"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QString("example.com")), QString("example.com"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QString("Example.com")), QString("example.com"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QString("exa_mple.com")), QString("exa-mple.com"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QString("!!!")), QString("org"));
        QCOMPARE(workspace::orgRouteIdFromOrigin(QString("   ")), QString("org"));
    }

    void canonicalMessageUrlUsesTheSourceRouteShape()
    {
        const QString uuid = "66666666-6666-4666-8666-666666666666";
        const QString project = "11111111-1111-4111-8111-111111111111";
        QCOMPARE(workspace::encodeRouteSegment("abc-._~"), QString("abc-._~"));
        QCOMPARE(workspace::encodeRouteSegment("a*b"), QString("a%2Ab"));
        QCOMPARE(workspace::encodeRouteSegment("a b"), QString("a%20b"));
        QCOMPARE(workspace::encodeRouteSegment("100%"), QString("100%25"));
        QCOMPARE(workspace::encodeRouteSegment(QString::fromUtf8("ä")), QString("%C3%A4"));
        QCOMPARE(workspace::messageRoute("acme", project, uuid),
                 "/org/acme/project/" + project + "/message/" + uuid);
        QCOMPARE(workspace::messageUrl(QUrl("http://127.0.0.1:8123"), project, uuid),
                 QStringLiteral("http://127.0.0.1:8123/org/127.0.0.1-8123/project/%1/message/%2").arg(project, uuid));
    }
#ifdef Q_OS_LINUX
private:
    QList<QVariantMap> m_launcherUpdates;
#endif
};

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    NativeDesktopTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "native-desktop-test.moc"
