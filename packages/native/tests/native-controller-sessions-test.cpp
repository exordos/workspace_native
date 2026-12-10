#include "native-auth-guard.h"
#include "native-realtime-cursor-store.h"
#include "workspace-sessions.h"

#include <QSettings>
#include "support/native-test-harness.h"
#include "support/controller-folder-fixtures.h"
#include "support/controller-identity-fixtures.h"
#include "support/controller-realtime-fixtures.h"
#include "support/controller-notifications-fixtures.h"

namespace {
// #1071 tests: fake token endpoint for the reauth-target/expiry contracts. A
// credential login (grant_type login+password) or a refresh_token grant maps
// through the given tables to the verified {user, project} pair it yields.
Session::RequestExecutor reauthLoginTransport(ApiClient &api, QHash<QString, QPair<QString, QString>> logins,
                                              QHash<QString, QPair<QString, QString>> refreshes)
{
    auto current = std::make_shared<QPair<QString, QString>>();
    return [&api, current, logins, refreshes](const QByteArray &, const QString &path, const QJsonValue &body,
        const QUrlQuery &, ApiClient::Callback done, bool,
        const QMap<QByteArray, QByteArray> &) {
        QJsonValue data; int status = 404; QString error{"not found"};
        const auto object = body.toObject();
        if (path.endsWith("/actions/get_token/invoke")) {
            const auto grant = object.value("grant_type").toString();
            const auto mapped = grant == QLatin1String("login+password")
                ? logins.value(object.value("login").toString())
                : refreshes.value(object.value("refresh_token").toString());
            if (!mapped.first.isEmpty())
                *current = mapped;
            // An already-rotated refresh token keeps the verified identity it
            // was issued for; an exchange with no identity yet is rejected.
            if (current->first.isEmpty()) { status = 401; error = "invalid grant"; }
            else {
                data = QJsonObject{{"access_token", "synthetic-token"},
                    {"refresh_token", "rotated-refresh"}, {"expires_in", 3600}};
                status = 200; error.clear();
            }
        } else if (path.endsWith("/actions/introspect")) {
            data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                {"project_id", current->second}, {"otp_verified", true},
                {"permissions", QJsonArray{}}};
            status = 200; error.clear();
        } else if (path == "/api/core/v1/iam/projects/") {
            data = QJsonArray{QJsonObject{{"uuid", current->second},
                {"name", "Reauth project"}, {"status", "ACTIVE"}}};
            status = 200; error.clear();
        }
        const ApiResult result{data, status, {}, error};
        QTimer::singleShot(0, &api, [done, result] { done(result); });
    };
}
} // namespace

class ControllerSessionsTest final : public NativeControllerTestHarness {
    Q_OBJECT
private slots:
    void staleOtpRejectionDoesNotClearNewAttempt()
    {
        QVector<ApiClient::Callback> replies;
        Session::RequestExecutor executor = [&](const QByteArray &, const QString &, const QJsonValue &,
                                               const QUrlQuery &, ApiClient::Callback callback, bool,
                                               const QMap<QByteArray, QByteArray> &) {
            replies.append(std::move(callback));
        };
        ApiClient api;
        Session session(&api, nullptr, executor);
        NativeController controller(&api, &session);
        QSignalSpy rejected(&controller, &NativeController::otpCodeRejected);
        ApiResult unauthorized; unauthorized.status = 401;
        controller.login("https://first.example", "first", "password", "");
        QCOMPARE(replies.size(), 1);
        auto initial = replies.takeFirst(); initial(unauthorized);
        QCOMPARE(controller.loginStep(), QString("otp"));
        controller.submitOtp("111111");
        QCOMPARE(replies.size(), 1);
        auto oldReply = replies.takeFirst();
        bool replaced = false;
        connect(&controller, &NativeController::stateChanged, &controller, [&] {
            if (!replaced && controller.error() == "The authentication code is invalid. Try again.") {
                replaced = true;
                controller.backToCredentials();
                controller.login("https://second.example", "second", "password", "");
                auto second = replies.takeFirst(); second(unauthorized);
                controller.submitOtp("222222");
                auto newReply = replies.takeFirst(); newReply(unauthorized);
            }
        });
        oldReply(unauthorized);
        QVERIFY(replaced);
        QCOMPARE(rejected.size(), 1); // only the new rejection belongs to the current form
        QCOMPARE(controller.loginUsername(), QString("second"));
    }

    void loginWizardStartsOnOrganizationStep()
    {
        Fixture fixture;
        auto &controller = fixture.controller;
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QVERIFY(controller.organizationSettings().isEmpty());
        QVERIFY(!controller.organizationLoading());
        QVERIFY(!controller.isOrganizationUrlValid(QStringLiteral("not a url")));
        QVERIFY(!controller.isOrganizationUrlValid(QStringLiteral("https://bad..host")));
        // Reference new URL(...).origin semantics: userinfo and query are
        // stripped by origin normalization, so the address stays valid.
        QVERIFY(controller.isOrganizationUrlValid(QStringLiteral("https://user@acme.example")));
        QVERIFY(controller.isOrganizationUrlValid(QStringLiteral("https://acme.example/with?query")));
        QVERIFY(controller.isOrganizationUrlValid(QStringLiteral("https://acme.example")));
        QVERIFY(controller.isOrganizationUrlValid(fixture.server.origin().toString()));
        controller.continueFromOrganization(QStringLiteral("not a url"));
        QCOMPARE(controller.error(), QStringLiteral("Server address must be a valid HTTPS URL"));
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QVERIFY(fixture.server.requests.isEmpty());
        QVERIFY(!controller.organizationLoading());
    }

    void loginWizardDiscoveryGatesCredentials()
    {
        Fixture fixture;
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.discoverOrganization(origin);
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.organizationSettings().value("realmName").toString(), QStringLiteral("Acme Realm"));
        QCOMPARE(controller.organizationSettings().value("realmIconUrl").toString(), origin + "/avatars/realm.png");
        QCOMPARE(controller.organizationSettings().value("registrationUrl").toString(),
                 QStringLiteral("https://reg.example/signup"));
        QCOMPARE(controller.organizationSettings().value("organizationOrigin").toString(), origin);
        // Blur discovery never advances the wizard by itself.
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        controller.continueFromOrganization(origin);
        QCOMPARE(controller.loginStep(), QStringLiteral("credentials"));
        QVERIFY(controller.error().isEmpty());
        // The checked origin advances without a second discovery request.
        const auto discoveryCount = std::count_if(fixture.server.requests.cbegin(),
            fixture.server.requests.cend(), [](const Request &request) {
                return request.target.path().endsWith("/server_settings");
            });
        QCOMPARE(discoveryCount, 1);
    }

    void loginWizardPendingAdvanceCompletesWithResponse()
    {
        Fixture fixture;
        std::function<void()> release;
        fixture.serverSettings = [&release](const Request &) {
            Response response{organizationSettingsDto()};
            response.defer = [&release](std::function<void()> send) { release = std::move(send); };
            return response;
        };
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.continueFromOrganization(origin);
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QVERIFY(controller.organizationLoading());
        QTRY_VERIFY(static_cast<bool>(release)); // the discovery request must reach the mock first
        QTRY_VERIFY(static_cast<bool>(release));
        release();
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.loginStep(), QStringLiteral("credentials"));
        QVERIFY(controller.error().isEmpty());
    }

    void loginWizardFailureKeepsCredentialsHidden()
    {
        Fixture fixture;
        std::function<void()> release;
        fixture.serverSettings = [&release](const Request &) {
            Response response{QJsonObject{}, 503};
            response.defer = [&release](std::function<void()> send) { release = std::move(send); };
            return response;
        };
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.continueFromOrganization(origin);
        QTRY_VERIFY(static_cast<bool>(release));
        release();
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QVERIFY(controller.organizationSettings().isEmpty());
        QCOMPARE(controller.error(),
                 QStringLiteral("Could not load organization settings. Check the server address and try again."));
        const auto discoveryCount = std::count_if(fixture.server.requests.cbegin(),
            fixture.server.requests.cend(), [](const Request &request) {
                return request.target.path().endsWith("/server_settings");
            });
        // A checked failed origin repeats the copy instead of refetching.
        controller.continueFromOrganization(origin);
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QCOMPARE(controller.error(),
                 QStringLiteral("Could not load organization settings. Check the server address and try again."));
        const auto repeatedCount = std::count_if(fixture.server.requests.cbegin(),
            fixture.server.requests.cend(), [](const Request &request) {
                return request.target.path().endsWith("/server_settings");
            });
        QCOMPARE(repeatedCount, discoveryCount);
    }

    void loginWizardAdvanceNormalizesRealmToOrigin()
    {
        Fixture fixture;
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        // Discovery and sign-in must both act on the normalized origin, the
        // way the reference submits `new URL(realm).origin` after the check.
        const auto noisy = origin + "/join/team?next=1";
        controller.organizationInputChanged(noisy);
        controller.continueFromOrganization(noisy);
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.loginStep(), QStringLiteral("credentials"));
        QCOMPARE(controller.organizationRealm(), origin);
        controller.login(controller.organizationRealm(), QStringLiteral("synthetic-user"),
            QStringLiteral("synthetic-password"), QString{});
        QTRY_COMPARE(controller.projects().size(), 1);
    }

    void loginWizardStaleDiscoveryIsIgnored()
    {
        Fixture fixture;
        std::vector<std::function<void()>> releases;
        int call = 0;
        fixture.serverSettings = [&releases, &call](const Request &) {
            Response response{organizationSettingsDto(call == 0
                ? QStringLiteral("First Realm") : QStringLiteral("Second Realm"))};
            response.defer = [&releases, &call](std::function<void()> send) {
                releases.push_back(std::move(send));
                ++call;
            };
            return response;
        };
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.discoverOrganization(origin);
        // A newer check supersedes the in-flight one (reference fetchIdRef guard).
        controller.organizationInputChanged(QStringLiteral("https://other.example"));
        controller.discoverOrganization(origin);
        QTRY_VERIFY(call == 2);
        releases[1]();
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.organizationSettings().value("realmName").toString(), QStringLiteral("Second Realm"));
        releases[0]();
        QTest::qWait(50);
        QCOMPARE(controller.organizationSettings().value("realmName").toString(), QStringLiteral("Second Realm"));
        QVERIFY(!controller.organizationLoading());
    }

    void loginWizardRealmEditInvalidatesCheck()
    {
        Fixture fixture;
        auto &controller = fixture.controller;
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.discoverOrganization(origin);
        QTRY_VERIFY(!controller.organizationLoading());
        controller.continueFromOrganization(origin);
        QCOMPARE(controller.loginStep(), QStringLiteral("credentials"));
        // Editing the address to a different origin returns to the
        // organization step and discards the completed check.
        MockServer second;
        second.handler = [](const Request &request) {
            if (request.target.path().endsWith("/server_settings"))
                return Response{organizationSettingsDto()};
            return sessionResponse(request);
        };
        const auto otherOrigin = second.origin().toString();
        controller.organizationInputChanged(otherOrigin);
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        QVERIFY(controller.organizationSettings().isEmpty());
        controller.discoverOrganization(otherOrigin);
        QTRY_VERIFY(!controller.organizationLoading());
        QCOMPARE(controller.organizationSettings().value("organizationOrigin").toString(), otherOrigin);
        QCOMPARE(controller.organizationSettings().value("realmIconUrl").toString(),
                 otherOrigin + "/avatars/realm.png");
    }

    void defaultOrganizationShortcutFillsRealmAndClearsState()
    {
        qputenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL", "https://public.example");
        qputenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME", "Public Test Org");
        Fixture fixture;
        auto &controller = fixture.controller;
        QCOMPARE(controller.defaultOrganizationUrl(), QStringLiteral("https://public.example"));
        QCOMPARE(controller.defaultOrganizationName(), QStringLiteral("Public Test Org"));
        const auto origin = fixture.server.origin().toString();
        controller.organizationInputChanged(origin);
        controller.discoverOrganization(origin);
        QTRY_VERIFY(!controller.organizationLoading());
        controller.continueFromOrganization(origin);
        QCOMPARE(controller.loginStep(), QStringLiteral("credentials"));
        controller.selectDefaultOrganization();
        QCOMPARE(controller.organizationRealm(), QStringLiteral("https://public.example"));
        QVERIFY(controller.organizationSettings().isEmpty());
        QVERIFY(controller.error().isEmpty());
        QCOMPARE(controller.loginStep(), QStringLiteral("organization"));
        qunsetenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL");
        qunsetenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME");
    }

    void defaultOrganizationNameFallsBackToTranslatedCopy()
    {
        qputenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL", "https://public.example");
        qputenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME", " ");
        Fixture fixture;
        QCOMPARE(fixture.controller.defaultOrganizationName(), QStringLiteral("Exordos Core Public"));
        qunsetenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL");
        qunsetenv("WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME");
    }

    void loginRecordsOrganizationHistory()
    {
        QTemporaryDir historyDirectory;
        QVERIFY(historyDirectory.isValid());
        const auto storePath = historyDirectory.filePath("history.ini");
        NativePreferences preferences(storePath);
        Fixture fixture;
        auto &controller = fixture.controller;
        controller.setPreferences(&preferences);
        const auto origin = fixture.server.origin().toString();
        controller.login(origin, QStringLiteral("synthetic-user"), QStringLiteral("synthetic-password"), QString{});
        QTRY_COMPARE(controller.projects().size(), 1);
        controller.openProject(projectId);
        QTRY_COMPARE(preferences.organizationHistory().size(), 1);
        QCOMPARE(preferences.organizationHistory().first(), QUrl(origin).toString());
        // Path fragments normalize to the origin and dedupe to the freshest slot.
        preferences.recordOrganizationOrigin(QUrl(origin).toString() + "/some/path");
        QCOMPARE(preferences.organizationHistory().size(), 1);
        NativePreferences reopened(storePath);
        QCOMPARE(reopened.organizationHistory(), preferences.organizationHistory());
    }

    // The controller-side half of docs/NATIVE_DESKTOP_AUTO_PAGING.md: a fetched
    // page whose every row is an account-irrelevant service entry must still
    // commit and move the older marker. The view-side zero-visible auto-advance
    // walks through exactly such pages, so marker traversal has to survive them.
    void allFilteredServicePageStillAdvancesMarkers()
    {
        Fixture fixture;
        const auto announcedRow = [&](int number) {
            auto entry = message(QString("Announced %1").arg(number),
                QString("88000000-0000-4000-8000-%1").arg(number, 12, 10, QLatin1Char('0')));
            entry["payload"] = QJsonObject{{"kind", "key_announced"},
                {"key_uuid", QString("77000000-0000-4000-8000-%1").arg(number, 12, 10, QLatin1Char('0'))}};
            return entry;
        };
        fixture.messages = [&](const Request &request) -> Response {
            const auto marker = QUrlQuery(request.target).queryItemValue("page_marker");
            if (marker.isEmpty()) {
                Response response{QJsonArray{announcedRow(12), announcedRow(11)}};
                response.headers.insert("X-Pagination-Marker", "svc-2");
                return response;
            }
            if (marker == "svc-2")
                return Response{QJsonArray{announcedRow(10), announcedRow(9)}};
            return Response{QJsonObject{}, 404};
        };
        QVERIFY(fixture.start());
        QTRY_COMPARE(fixture.controller.messages().size(), 2);
        QVERIFY(fixture.controller.canLoadOlder()); // a fully filtered page keeps the traversal alive
        fixture.controller.loadOlder();
        QTRY_COMPARE(fixture.controller.messages().size(), 4);
        QVERIFY(!fixture.controller.canLoadOlder()); // the final page carried no marker
    }

    void overlayBannerTransportDropFlipsPhaseOfflineThenRecovers()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        QCOMPARE(fixture.controller.connectionSeverity(), QString("warning"));
        QVERIFY(!fixture.controller.bootstrapError());
        const auto base = fixture.server.handler;
        // The outage window drops every request the snapshot issues, so an
        // unrelated in-flight success cannot clear the offline phase early.
        fixture.server.handler = [base](const Request &request) {
            const auto path = request.target.path();
            if (request.method == "GET"
                && (path.endsWith("/streams/") || path.endsWith("/users/"))) {
                Response dropped; dropped.abortConnection = true; return dropped;
            }
            return base(request);
        };
        fixture.controller.refresh();
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("offline"));
        QCOMPARE(fixture.controller.connectionSeverity(), QString("critical"));
        // Restoring the server and letting a response land clears the banner.
        fixture.server.handler = base;
        fixture.controller.refresh();
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("online"));
        QTRY_COMPARE(fixture.controller.streams().size(), 1);
    }

    void overlayBannerRateLimitShowsCountdownUntilItExpires()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        const auto base = fixture.server.handler;
        auto limitedFor = [base](const QString &seconds) {
            return [base, seconds](const Request &request) {
                if (request.method == "GET" && request.target.path().endsWith("/streams/")) {
                    Response limited{QJsonArray{}, 429};
                    limited.headers.insert("Retry-After", seconds.toLatin1());
                    return limited;
                }
                return base(request);
            };
        };
        fixture.server.handler = limitedFor("1");
        fixture.controller.refresh();
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("rate_limited"));
        QCOMPARE(fixture.controller.connectionSeverity(), QString("warning"));
        QVERIFY(fixture.controller.connectionRetryInSeconds() >= 1);
        // The countdown runs out even while the server answers again.
        fixture.server.handler = base;
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.connectionPhase(), QString("online"), 5000);
        // A generous Retry-After stays announced with its remaining seconds.
        fixture.server.handler = limitedFor("42");
        fixture.controller.refresh();
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("rate_limited"));
        const auto remaining = fixture.controller.connectionRetryInSeconds();
        QVERIFY2(remaining > 30 && remaining <= 42, qPrintable(QString::number(remaining)));
    }

    void overlayBannerBootstrapFailureClearsAfterRetrySucceeds()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QVERIFY(!fixture.controller.bootstrapError());
        const auto base = fixture.server.handler;
        // A malformed catalog row is a bootstrap failure: the snapshot is
        // cancelled and reported (report -> cancelSnapshot -> snapshotFailed).
        fixture.server.handler = [base](const Request &request) {
            if (request.method == "GET" && request.target.path().endsWith("/streams/"))
                return Response{QJsonArray{QJsonObject{{"uuid", QStringLiteral("not-a-uuid")}}}};
            return base(request);
        };
        fixture.controller.refresh();
        QTRY_VERIFY(fixture.controller.bootstrapError());
        QVERIFY(!fixture.controller.error().isEmpty());
        fixture.server.handler = base;
        fixture.controller.retryBootstrap();
        QTRY_VERIFY(!fixture.controller.bootstrapError());
        QVERIFY(fixture.controller.error().isEmpty());
        QTRY_COMPARE(fixture.controller.streams().size(), 1);
    }

    // Issue #717: a socket drop that the realtime client repairs with its
    // first reconnect retry is a self-recovering transition - the visible
    // interface must stay steady across it (reference: silent automatic
    // recovery, requestReconnect({showReconnecting:false})).
    void overlayBannerTransientRealtimeDropStaysHiddenThroughSelfRecovery()
    {
        Fixture fixture; RealtimeGateway gateway(fixture.server.serverPort());
        fixture.realtime = [](const Request &request) {
            if (request.target.path().endsWith("/epoch/"))
                return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                    {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            return Response{QJsonArray{}};
        };
        QVERIFY(fixture.start(gateway.origin()));
        RealtimeClient realtime(&fixture.api, &fixture.session);
        fixture.controller.useRealtime(&realtime);
        QTRY_COMPARE(fixture.controller.syncState(), QString("live"));
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        gateway.sockets.first()->close();
        QTRY_VERIFY(fixture.controller.syncState() != QLatin1String("live"));
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        // Sample the phase across every transition of the outage: the phase
        // must never leave online while the drop self-recovers.
        QStringList flashed;
        QElapsedTimer clock; clock.start();
        while (clock.elapsed() < 15000 && fixture.controller.syncState() != QLatin1String("live")) {
            if (fixture.controller.connectionPhase() != QLatin1String("online"))
                flashed.append(fixture.controller.syncState() + "/" + fixture.controller.connectionPhase());
            QTest::qWait(25);
        }
        QVERIFY2(flashed.isEmpty(), qPrintable(flashed.join(" ")));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.syncState(), QString("live"), 15000);
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
    }

    // Issue #717: a sustained outage - one whose first reconnect retry also
    // fails - must still raise the reconnecting banner and clear it on recovery.
    void overlayBannerSustainedRealtimeOutageSurfacesReconnectingUntilRecovery()
    {
        Fixture fixture; RealtimeGateway gateway(fixture.server.serverPort());
        fixture.realtime = [](const Request &request) {
            if (request.target.path().endsWith("/epoch/"))
                return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                    {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            return Response{QJsonArray{}};
        };
        QVERIFY(fixture.start(gateway.origin()));
        RealtimeClient realtime(&fixture.api, &fixture.session);
        fixture.controller.useRealtime(&realtime);
        QTRY_COMPARE(fixture.controller.syncState(), QString("live"));
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        // Take the whole gateway down: the first reconnect attempt is refused,
        // the outage escalates, and the banner surfaces for as long as it lasts.
        const auto gatewayPort = gateway.serverPort();
        for (const auto &socket : std::as_const(gateway.sockets))
            if (socket) socket->close();
        gateway.websocket.close();
        gateway.close();
        QTRY_VERIFY(fixture.controller.syncState() != QLatin1String("live"));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.connectionPhase(), QString("reconnecting"), 8000);
        QVERIFY(gateway.listen(QHostAddress::LocalHost, static_cast<quint16>(gatewayPort)));
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.connectionPhase(), QString("online"), 30000);
    }

    // exo-review finding 1 on PR #721: a catch-up request that the server
    // holds parks the client in catching_up without any further retry
    // transition, so the retry-count escalation alone never surfaces the
    // outage. Escalation must also be time-bounded: a prolonged unstable
    // phase surfaces the reconnecting banner even with zero retries.
    void overlayBannerStalledCatchUpEscalatesAfterGrace()
    {
        // Handler captures must outlive the Fixture and every deferred send.
        QVector<std::function<void()>> held;
        Fixture fixture; RealtimeGateway gateway(fixture.server.serverPort());
        fixture.realtime = [&held](const Request &request) {
            if (request.target.path().endsWith("/epoch/"))
                return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                    {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            if (request.target.path().contains("/events/")) {
                Response hold{QJsonArray{}};
                hold.defer = [&held](std::function<void()> send) { held.append(std::move(send)); };
                return hold;
            }
            return Response{QJsonArray{}};
        };
        QVERIFY(fixture.start(gateway.origin()));
        // Start with a wide window so the "quiet inside the window" half of
        // the contract is race-free; the seam below re-arms the escalation.
        fixture.controller.setReconnectEscalationGraceMs(20000);
        RealtimeClient realtime(&fixture.api, &fixture.session);
        fixture.controller.useRealtime(&realtime);
        // The epoch walk completes and the catch-up page stays held: the
        // client parks in catching_up without ever entering a retry.
        // (catching_up alone is ambiguous - baseline() uses it too - so the
        // stall is proven by the held catch-up request itself.)
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.syncState(), QString("catching_up"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(static_cast<int>(held.size()), 1, 10000);
        // Inside the escalation window a still-recovering interface is steady.
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        // Tighten the window: the stall alone, with zero retry transitions,
        // must raise the banner.
        fixture.controller.setReconnectEscalationGraceMs(250);
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("reconnecting"));
        QCOMPARE(fixture.controller.connectionSeverity(), QString("warning"));
        // Releasing the held page completes the catch-up and clears the banner.
        held.takeFirst()();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.syncState(), QString("live"), 15000);
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
    }

    // exo-review finding 1: a server that never answers must mark the
    // connection offline when the client request timeout fires.
    void overlayBannerRequestTimeoutMarksConnectionOffline()
    {
        // Handler captures must outlive the Fixture and every deferred send.
        QVector<std::function<void()>> held;
        Fixture fixture;
        QVERIFY(fixture.start());
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        // An outage window that never answers: the requests are neither
        // completed nor refused, so the client timeout fires without any
        // HTTP response - a transport-level failure for connection health.
        fixture.server.handler = [&held](const Request &) {
            Response hold{QJsonArray{}};
            hold.defer = [&held](std::function<void()> send) { held.append(std::move(send)); };
            return hold;
        };
        fixture.controller.refresh();
        // ApiClient::RequestTimeoutMs is 30 s; wait out the client timer.
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.connectionPhase(), QString("offline"), 35000);
        QCOMPARE(fixture.controller.connectionSeverity(), QString("critical"));
        held.clear(); // never released: teardown aborts the pending requests
    }

    // exo-review finding 2: a later 429 with a shorter Retry-After must not
    // shorten an already announced rate-limit countdown.
    void overlayBannerRateLimitKeepsTheLaterRetryDeadline()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        const auto base = fixture.server.handler;
        auto limitedFor = [base](const QString &seconds) {
            return [base, seconds](const Request &request) {
                if (request.method == "GET" && request.target.path().endsWith("/streams/")) {
                    Response limited{QJsonArray{}, 429};
                    limited.headers.insert("Retry-After", seconds.toLatin1());
                    return limited;
                }
                return base(request);
            };
        };
        fixture.server.handler = limitedFor("60");
        fixture.controller.refresh();
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("rate_limited"));
        const auto announced = fixture.controller.connectionRetryInSeconds();
        QVERIFY2(announced > 50, qPrintable(QString::number(announced)));
        // A racing response with a shorter Retry-After arrives afterwards.
        QSignalSpy snapshotFailed(&fixture.controller, &NativeController::snapshotFailed);
        QVERIFY(snapshotFailed.isValid());
        fixture.server.handler = limitedFor("5");
        fixture.controller.refresh();
        // The callback that fails the snapshot runs after the transport
        // observer has already seen this second 429.
        QVERIFY(snapshotFailed.wait(5000));
        const auto remaining = fixture.controller.connectionRetryInSeconds();
        QVERIFY2(remaining > 30 && remaining <= announced, qPrintable(QString::number(remaining)));
    }

    // exo-review finding 3: a successful realtime reconnect must clear a
    // stale transport-offline flag even when no JSON response was observed.
    void overlayBannerRealtimeReconnectClearsTransportOffline()
    {
        // Handler captures must outlive the Fixture and every deferred send.
        QVector<std::function<void()>> heldCatchUps, heldHistory;
        auto holdNextCatchUp = std::make_shared<bool>(false);
        Fixture fixture; fixture.extraTopic = true;
        RealtimeGateway gateway(fixture.server.serverPort());
        fixture.realtime = [holdNextCatchUp, &heldCatchUps](const Request &request) {
            if (request.target.path().endsWith("/epoch/"))
                return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                    {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            Response response{QJsonArray{}};
            if (*holdNextCatchUp) {
                *holdNextCatchUp = false;
                response.defer = [&heldCatchUps](std::function<void()> send) { heldCatchUps.append(std::move(send)); };
            }
            return response;
        };
        QVERIFY(fixture.start(gateway.origin()));
        RealtimeClient realtime(&fixture.api, &fixture.session);
        fixture.controller.useRealtime(&realtime);
        QTRY_COMPARE(fixture.controller.syncState(), QString("live"));
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        // Stall the reconnect catch-up so the websocket cannot report live
        // before the transport outage below has been observed by the client.
        *holdNextCatchUp = true;
        gateway.sockets.first()->close();
        QTRY_VERIFY(fixture.controller.syncState() != QLatin1String("live"));
        // Issue #717: a stalled-but-self-recovering reconnect must not surface
        // the banner; only the transport outage below raises a visible state.
        QCOMPARE(fixture.controller.connectionPhase(), QString("online"));
        QTRY_VERIFY(!heldCatchUps.isEmpty());
        // A controller request that dies at the transport level marks the
        // connection offline while realtime is still down.
        fixture.messages = [](const Request &) {
            Response dropped; dropped.abortConnection = true; return dropped;
        };
        fixture.controller.selectTopic(secondTopicId);
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("offline"));
        // The websocket reconnect completes without observing any JSON
        // response; a healthy realtime link must not leave the offline
        // banner set on top of live sync state.
        // Recovery retries the interrupted first page. Keep its HTTP outcome
        // pending while observing what the successful websocket reconnect does.
        fixture.messages = [&](const Request &) {
            Response reply{QJsonArray{}};
            reply.defer = [&](std::function<void()> send) { heldHistory.append(std::move(send)); };
            return reply;
        };
        const auto catchUps = heldCatchUps;
        heldCatchUps.clear();
        for (const auto &send : catchUps)
            send();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.syncState(), QString("live"), 15000);
        QTRY_COMPARE(fixture.controller.connectionPhase(), QString("online"));
        QTRY_VERIFY(!heldHistory.isEmpty());
        for (const auto &send : std::exchange(heldHistory, {})) send();
    }

    // --- Issue #144: top bar workspace session switcher -------------------
    // Reference: packages/web/src/widgets/top-bar/
    // top-bar-workspace-session-switcher.ui.tsx and
    // top-bar-workspace-session-unread.lib.ts at 61dacef7.

    void sessionSwitcherBadgeLabelUsesTheDisplayLimit()
    {
        // shared/lib/count-format.lib.ts:1 UNREAD_COUNT_DISPLAY_LIMIT = 1000;
        // the issue acceptance pins the cap label "1000+" for the native badge.
        QCOMPARE(NativeController::unreadBadgeLabel(0), QString("0"));
        QCOMPARE(NativeController::unreadBadgeLabel(37), QString("37"));
        QCOMPARE(NativeController::unreadBadgeLabel(1000), QString("1000"));
        QCOMPARE(NativeController::unreadBadgeLabel(1001), QString("1000+"));
        QCOMPARE(NativeController::unreadBadgeLabel(1500), QString("1000+"));
    }

    void sessionSwitcherProjectionUnreadFollowsTheReferenceLadder()
    {
        const QString all{"00000000-0000-0000-0000-000000000000"};
        const QString messageUuid{"55555555-5555-4555-8555-555555555555"};
        const auto candidate = [&messageUuid](const QString &stream, bool own = false, bool read = false) {
            return QVariantMap{{"messageUuid", messageUuid}, {"streamUuid", stream},
                {"isOwn", own}, {"read", read}};
        };
        // No projection yet -> no dot (unread lib :24).
        QCOMPARE(NativeController::backgroundProjectionUnread({}), 0);
        QCOMPARE(NativeController::backgroundProjectionUnread(
            QVariantMap{{"unreadByFolderId", QVariantMap{{all, 37}}}}), 37);
        // All-folder count is used as-is, clamped at zero (:26-29).
        QCOMPARE(NativeController::backgroundProjectionUnread(
            QVariantMap{{"unreadByFolderId", QVariantMap{{all, -5}, {"other", 9}}}}), 0);
        // Items placed in the all-chats folder sum before any other ladder (:31-39).
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"unreadByFolderItemId", QVariantMap{{"item-a", 4}, {"item-b", 3}, {"item-c", 9}}},
            {"folderItemTopologyById", QVariantMap{{"item-a", QVariantMap{{"folderUuid", all}}},
                {"item-b", QVariantMap{{"folderUuid", all}}}, {"item-c", QVariantMap{{"folderUuid", "f"}}}}}}), 7);
        // Folder sums (:41-43) and folder-item sums (:45-47), negatives clamped.
        QCOMPARE(NativeController::backgroundProjectionUnread(
            QVariantMap{{"unreadByFolderId", QVariantMap{{"f1", 2}, {"f2", -3}, {"f3", 5}}}}), 7);
        QCOMPARE(NativeController::backgroundProjectionUnread(
            QVariantMap{{"unreadByFolderItemId", QVariantMap{{"i1", 2}, {"i2", 3}}}}), 5);
        // Stream sums prefer activeUnreadCount and skip archived streams (:49-58).
        const auto streams = QVariantMap{
            {"s1", QVariantMap{{"streamUuid", "s1"}, {"unreadCount", 10}, {"activeUnreadCount", 4}}},
            {"s2", QVariantMap{{"streamUuid", "s2"}, {"unreadCount", 7}, {"isArchived", true}}},
            {"s3", QVariantMap{{"streamUuid", "s3"}, {"unreadCount", 2}, {"activeUnreadCount", 0}}}};
        QCOMPARE(NativeController::backgroundProjectionUnread(
            QVariantMap{{"streamSnapshotsById", streams}}), 4);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s9")}}}), 5);
        // A candidate on an unknown stream counts only while active (:60-65).
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s9", false, true)}}}), 4);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s9", true)}}}), 4);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s1")}}}), 4);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s9")}},
            {"messageIdSnapshotsById", QVariantMap{{messageUuid, QVariantMap{{"read", true}}}}}}), 4);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"streamSnapshotsById", streams},
            {"notificationCandidates", QVariantList{candidate("s9")}},
            {"messageIdSnapshotsById", QVariantMap{{messageUuid,
                QVariantMap{{"deletedAt", "2026-01-02T10:00:00Z"}}}}}}), 4);
        // Legacy candidate presence fallback (:68-71).
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"notificationCandidates", QVariantList{candidate("s1")}}}), 1);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"notificationCandidates", QVariantList{candidate("s1", false, true)}}}), 0);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"notificationCandidates", QVariantList{candidate("s1", true)}}}), 0);
        QCOMPARE(NativeController::backgroundProjectionUnread(QVariantMap{
            {"notificationCandidates", QVariantList{candidate("s1")}},
            {"messageIdSnapshotsById", QVariantMap{{messageUuid, QVariantMap{{"read", true}}}}}}), 0);
    }

    void sessionSwitcherRowsProjectRememberedAccounts()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString otherUser{"66666666-6666-4666-8666-666666666666"};
        const QString otherProject{"77777777-7777-4777-8777-777777777777"};
        SavedAccount alice{SessionVault::accountId(server, projectId, userId), server,
            projectId, userId, "alice", "Alpha project"};
        SavedAccount anonymous{SessionVault::accountId(server, otherProject, otherUser),
            server, otherProject, otherUser, "   ", "Beta project"};
        bool savedAlice = false;
        bool savedAnonymous = false;
        vault.save(alice, "synthetic-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedAlice = true; });
        vault.save(anonymous, "synthetic-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedAnonymous = true; });
        QTRY_VERIFY(savedAlice && savedAnonymous);
        ApiClient api; Session session(&api); session.setVault(&vault);
        NativeController controller(&api, &session);

        const auto rows = controller.sessionSwitcherSessions();
        QCOMPARE(rows.size(), 2);
        const auto rowFor = [&rows](const QString &id) {
            for (const auto &row : rows)
                if (row.toMap().value("id").toString() == id) return row.toMap();
            return QVariantMap{};
        };
        const auto aliceRow = rowFor(alice.id);
        QCOMPARE(aliceRow.value("primaryLabel").toString(), QString("alice"));
        QCOMPARE(aliceRow.value("secondaryLabel").toString(),
            QStringLiteral("switcher.invalid \xC2\xB7 ") + projectId);
        QCOMPARE(aliceRow.value("title").toString(),
            QStringLiteral("alice \xC2\xB7 switcher.invalid \xC2\xB7 ") + projectId);
        QCOMPARE(aliceRow.value("unread").toInt(), 0);   // no projection -> no dot
        QCOMPARE(aliceRow.value("isCurrent").toBool(), false);
        // The blank login falls back to the user uuid (switcher :40-43).
        QCOMPARE(rowFor(anonymous.id).value("primaryLabel").toString(), otherUser);
        // Per-account projections feed the badges (unread lib ladder shared).
        controller.publishSessionProjection(alice.id,
            QVariantMap{{"unreadByFolderId", QVariantMap{{QStringLiteral("00000000-0000-0000-0000-000000000000"), 37}}}});
        const auto projected = controller.sessionSwitcherSessions();
        const auto projectedAlice = [&]{ for (const auto &row : projected)
            if (row.toMap().value("id").toString() == alice.id) return row.toMap(); return QVariantMap{}; }();
        QCOMPARE(projectedAlice.value("unread").toInt(), 37);
        controller.publishSessionProjection(alice.id, {});
        const auto cleared = controller.sessionSwitcherSessions();
        const auto clearedAlice = [&]{ for (const auto &row : cleared)
            if (row.toMap().value("id").toString() == alice.id) return row.toMap(); return QVariantMap{}; }();
        QCOMPARE(clearedAlice.value("unread").toInt(), 0);
    }

    void sessionSwitcherSelectDetachAndAddServerTransitions()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "switch-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "switch-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("switch-refresh-a", {userId, projectId});
        transport->insert("switch-refresh-b", {userB, projectB});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Switcher project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);

        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        {
            const auto rows = controller.sessionSwitcherSessions();
            QCOMPARE(rows.first().toMap().value("isCurrent").toBool(), true);
            QCOMPARE(rows.last().toMap().value("isCurrent").toBool(), false);
        }
        // Selecting the current session changes nothing.
        controller.selectWorkspaceSession(a.id);
        QVERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        // Switching keeps every remembered identity (reference behaviour).
        QSignalSpy signedOut(&session, &Session::signedOut);
        controller.selectWorkspaceSession(b.id);
        QCOMPARE(signedOut.size(), 1);
        QTRY_VERIFY(controller.authenticated());
        QTRY_COMPARE(controller.sessionSwitcherSessions().first().toMap().value("isCurrent"), QVariant(true));
        QCOMPARE(controller.savedAccounts().size(), 2);
        QCOMPARE(secrets.values.size(), 2);
        // "Add server" opens the sign-in step with remembered sessions intact.
        QTRY_VERIFY(!controller.busy());
        controller.openAddServer();
        QTRY_VERIFY(!controller.authenticated());
        QCOMPARE(controller.loginStep(), QString("organization"));
        QCOMPARE(controller.savedAccounts().size(), 2);
    }

    void liveWorkspaceSwitchKeepsBothSocketsAndOpensNotificationMessage()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Fixture a, b;
        RealtimeGateway gatewayA(a.server.serverPort()), gatewayB(b.server.serverPort());
        LoopbackKeyTls tlsA(gatewayA.serverPort()), tlsB(gatewayB.serverPort());
        QVERIFY(tlsA.isListening() && tlsB.isListening());
        QList<QJsonObject> eventsA, eventsB;
        auto arrival = incomingDto(historyMessage(521), notificationAuthor);
        const auto id = arrival.value("uuid").toString();
        const auto configure = [&](Fixture &fixture, QList<QJsonObject> &events, const QString &name) {
            fixture.realtime = [&events](const Request &request) {
                if (request.target.path().endsWith("/epoch/"))
                    return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                        {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
                const auto after = QUrlQuery(request.target).queryItemValue("epoch_version>").toInt();
                QJsonArray result;
                for (const auto &event : events)
                    if (event.value("epoch_version").toInt() > after) result.append(event);
                return Response{result};
            };
            fixture.streams = [name](const Request &) {
                auto stream = notificationStreamDto();
                stream["name"] = name;
                stream["active_unread_count"] = 1;
                return Response{QJsonArray{stream}};
            };
            fixture.counters = [name](const Request &request) {
                if (request.target.path().endsWith(streamId)) {
                    auto stream = notificationStreamDto();
                    stream["name"] = name;
                    stream["active_unread_count"] = 1;
                    return Response{stream};
                }
                auto topic = notificationTopicDto();
                topic["user_uuid"] = userId;
                topic["is_done"] = false;
                topic["is_default"] = false;
                topic["unread_count"] = 1;
                topic["active_unread_count"] = 1;
                topic["passive_unread_count"] = 0;
                return Response{topic};
            };
            fixture.aggregateMessages = true;
            fixture.messages = [arrival](const Request &) { return Response{QJsonArray{arrival}}; };
        };
        configure(a, eventsA, "Organization A");
        configure(b, eventsB, "Organization B");

        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const auto remember = [&](const QUrl &origin) {
            SavedAccount account{SessionVault::accountId(origin, projectId, userId),
                origin, projectId, userId, "synthetic", "Synthetic"};
            vault.save(account, "synthetic-refresh-token");
            return account.id;
        };
        const auto accountA = remember(tlsA.origin());
        const auto accountB = remember(tlsB.origin());
        QTRY_COMPARE(vault.accounts().size(), 2);
        QVERIFY(vault.setCurrentAccountId(accountA).isEmpty());

        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        auto *sidebarModel = controller.sidebarStreamListModel();
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        RecordingNotifications notifications;
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.setNotificationTransport(&notifications);
        QSignalSpy activated(&workspaces, &WorkspaceSessions::activationRequested);
        workspaces.start();
        QTRY_COMPARE(session.currentSavedAccountId(), accountA);
        QTRY_COMPARE(controller.syncState(), QString("live"));
        QTRY_COMPARE(gatewayA.sockets.size(), 1);
        QTRY_COMPARE(gatewayB.sockets.size(), 1);
        const auto socketA = gatewayA.sockets.first();
        const auto socketB = gatewayB.sockets.first();

        const auto send = [&](const QPointer<QWebSocket> &socket, QList<QJsonObject> &events, int epoch) {
            QVERIFY(socket);
            const auto event = controllerEvent("message.created", arrival, epoch);
            events.append(event);
            socket->sendTextMessage(QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact)));
        };
        send(socketB, eventsB, 11);
        QTRY_COMPARE(notifications.shows.size(), 1);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        const auto tagB = notifications.lastTag();
        QSignalSpy adoptedTree(sidebarModel, &QAbstractItemModel::modelReset);
        workspaces.clickNotification(tagB);
        QCOMPARE(activated.size(), 1);
        QCOMPARE(session.currentSavedAccountId(), accountB);
        QCOMPARE(adoptedTree.size(), 1);
        QCOMPARE(sidebarModel->rowCount(), 1);
        QCOMPARE(sidebarModel->index(0).data(Qt::UserRole).toMap().value("name").toString(),
                 QString("Organization B"));
        QCOMPARE(controller.sidebarStreams().first().toMap().value("name").toString(),
                 QString("Organization B"));
        QTRY_COMPARE_WITH_TIMEOUT(controller.anchorMessageId(), id, 5000);
        QTRY_VERIFY(controller.sidebarTopicState(streamId, true).value("known").toBool());
        QVERIFY(socketA && socketB);

        // Same project, user and message UUID in another origin still produces
        // its own notification and navigation target.
        send(socketA, eventsA, 11);
        QTRY_COMPARE(notifications.shows.size(), 2);
        const auto tagA = notifications.lastTag();
        QVERIFY(tagA != tagB);
        QTRY_VERIFY(folderKeys(controller.folders()).contains(QStringLiteral("channels")));
        controller.selectFolder(channelsFolder);
        QCOMPARE(controller.selectedFolder(), channelsFolder);
        controller.selectWorkspaceSession(accountA);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QCOMPARE(controller.selectedFolder(), allChatsFolder);
        controller.selectWorkspaceSession(accountB);
        QCOMPARE(session.currentSavedAccountId(), accountB);
        QCOMPARE(controller.selectedFolder(), channelsFolder);
        QVERIFY(controller.sidebarTopicState(streamId, true).value("known").toBool());
        QCOMPARE(gatewayA.sockets.size(), 1);
        QCOMPARE(gatewayB.sockets.size(), 1);
        QVERIFY(socketA && socketB);
        workspaces.clickNotification(tagA);
        QCOMPARE(activated.size(), 2);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QTRY_COMPARE_WITH_TIMEOUT(controller.anchorMessageId(), id, 5000);

        // The second organization catches up from its own cursor after a
        // socket loss. The already delivered message must not pop again.
        socketB->close();
        const auto next = incomingDto(historyMessage(522), notificationAuthor);
        eventsB.append(controllerEvent("message.created", next, 12));
        QTRY_COMPARE_WITH_TIMEOUT(gatewayB.sockets.size(), 2, 8000);
        QTRY_COMPARE_WITH_TIMEOUT(notifications.shows.size(), 3, 8000);
        QCOMPARE(notifications.shows.last().body, QString("Message 522"));
        QCOMPARE(gatewayA.sockets.size(), 1);

        const auto unseen = notifications.lastTag();
        const auto closeCount = notifications.closed.count(unseen);
        vault.forget(accountB);
        QTRY_COMPARE(notifications.closed.count(unseen), closeCount + 1);
        workspaces.clickNotification(unseen);
        QCOMPARE(activated.size(), 2);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QVERIFY(socketA);
        QTRY_VERIFY(!controller.busy());
        controller.logoutWorkspaceSession(accountA);
        QTRY_VERIFY(!controller.authenticated() && !socketA);
    }

    void visibleWorkspaceKeepsVerifiedDirectoryWhenBackgroundCatalogArrives()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        std::function<void()> releaseEpoch;
        std::function<void()> releaseWindowStreams;
        std::function<void()> releaseBackgroundUsers;
        bool backgroundCatalog = false;
        Fixture fixture;
        RealtimeGateway gateway(fixture.server.serverPort());
        LoopbackKeyTls tls(gateway.serverPort());
        QVERIFY(tls.isListening());
        fixture.realtime = [&](const Request &request) {
            if (!request.target.path().endsWith("/epoch/")) return Response{QJsonArray{}};
            Response response{QJsonObject{{"epoch_generation", "controller-generation"},
                {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            response.defer = [&](auto send) { releaseEpoch = std::move(send); };
            return response;
        };
        fixture.streams = [&](const Request &) {
            Response response{QJsonArray{notificationStreamDto()}};
            if (!backgroundCatalog)
                response.defer = [&](auto send) { releaseWindowStreams = std::move(send); };
            return response;
        };
        fixture.users = [&](const Request &) {
            Response response{QJsonArray{QJsonObject{{"uuid", notificationAuthor}, {"username", "member"}}}};
            if (backgroundCatalog)
                response.defer = [&](auto send) { releaseBackgroundUsers = std::move(send); };
            return response;
        };

        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const SavedAccount account{SessionVault::accountId(tls.origin(), projectId, userId),
            tls.origin(), projectId, userId, "synthetic", "Synthetic"};
        vault.save(account, "synthetic-refresh-token");
        QTRY_COMPARE(vault.accounts().size(), 1);
        QVERIFY(vault.setCurrentAccountId(account.id).isEmpty());
        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.start();
        QTRY_VERIFY(controller.channelMembersVerified() && releaseEpoch && releaseWindowStreams);
        const auto verifiedChoices = controller.channelMemberChoices();
        QCOMPARE(verifiedChoices.size(), 1);
        QVERIFY(controller.streams().isEmpty());

        backgroundCatalog = true;
        releaseEpoch();
        QTRY_VERIFY(controller.streams().size() == 1 && releaseBackgroundUsers);
        QVERIFY(controller.channelMembersVerified());
        QCOMPARE(controller.channelMemberChoices(), verifiedChoices);
        releaseWindowStreams();
        releaseBackgroundUsers();
        QTRY_COMPARE(controller.syncState(), QStringLiteral("live"));
    }

    void visibleWorkspaceKeepsSelectedFolderWhenFirstStreamArrives()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Fixture fixture;
        RealtimeGateway gateway(fixture.server.serverPort());
        LoopbackKeyTls tls(gateway.serverPort());
        QVERIFY(tls.isListening());
        const QString customFolder = "9f9f9f9f-9f9f-4f9f-8f9f-9f9f9f9f9f9f";
        QJsonArray catalog;
        QJsonArray events;
        fixture.streams = [&](const Request &) { return Response{catalog}; };
        fixture.folders = [&](const Request &) {
            return Response{QJsonArray{
                folderRailFolder(allChatsFolder, "All chats", "all", 0, 0),
                folderRailFolder(customFolder, "Focus", "created", 0, 0)}};
        };
        fixture.realtime = [&](const Request &request) {
            if (request.target.path().endsWith("/epoch/"))
                return Response{QJsonObject{{"epoch_generation", "controller-generation"},
                    {"epoch_version", 10}, {"current_epoch_version", 10}, {"minimum_epoch_version", 1}}};
            return Response{events};
        };

        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const SavedAccount account{SessionVault::accountId(tls.origin(), projectId, userId),
            tls.origin(), projectId, userId, "synthetic", "Synthetic"};
        vault.save(account, "synthetic-refresh-token");
        QTRY_COMPARE(vault.accounts().size(), 1);
        QVERIFY(vault.setCurrentAccountId(account.id).isEmpty());

        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        auto *model = controller.sidebarStreamListModel();
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        QSignalSpy received(&workspaces, &WorkspaceSessions::eventReceived);
        workspaces.start();
        QTRY_COMPARE(controller.syncState(), QString("live"));
        QTRY_VERIFY(folderKeys(controller.folders()).contains(customFolder));
        QTRY_COMPARE(gateway.sockets.size(), 1);
        QVERIFY(gateway.sockets.first());
        QCOMPARE(model->rowCount(), 0);
        controller.selectFolder(customFolder);
        QCOMPARE(controller.selectedFolder(), customFolder);

        const auto stream = notificationStreamDto();
        const auto created = controllerEvent("stream.created", stream, 11);
        catalog.append(stream);
        events.append(created);
        gateway.sockets.first()->sendTextMessage(
            QString::fromUtf8(QJsonDocument(created).toJson(QJsonDocument::Compact)));
        QTRY_COMPARE(received.size(), 1);
        QVERIFY(!controller.streamById(streamId).isEmpty());
        QCOMPARE(controller.selectedFolder(), customFolder);
        QCOMPARE(model->rowCount(), 0);
        controller.selectFolder(allChatsFolder);
        QTRY_COMPARE(model->rowCount(), 1);
    }

    void sessionTransitionsRetireNotificationOwner_data()
    {
        QTest::addColumn<QString>("transition");
        QTest::addColumn<bool>("remembered");
        QTest::addColumn<bool>("successor");
        QTest::addColumn<QString>("observation");
        for (const auto &observation : {"banners", "pending", "actions"}) {
            for (const bool remembered : {false, true}) {
                for (const bool successor : {false, true})
                    QTest::addRow("switcher-%s-%s-%s", remembered ? "remembered" : "live",
                        successor ? "successor" : "last", observation)
                        << QString("switcher") << remembered << successor << QString(observation);
                QTest::addRow("ordinary-%s-%s", remembered ? "remembered" : "live", observation)
                    << QString("ordinary") << remembered << true << QString(observation);
            }
            for (const auto &transition : {"switch", "add-server", "refresh", "remove-other"})
                QTest::addRow("%s-%s", transition, observation)
                    << QString(transition) << true << true << QString(observation);
        }
    }

    void sessionTransitionsRetireNotificationOwner()
    {
        QFETCH(QString, transition); QFETCH(bool, remembered); QFETCH(bool, successor);
        QFETCH(QString, observation);
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("notification-accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectId, userB), server, projectId, userB, "bob", "Beta"};
        int saves = 0;
        if (remembered)
            vault.save(a, "switch-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); ++saves; });
        if (successor)
            vault.save(b, "switch-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); ++saves; });
        QTRY_COMPARE(saves, int(remembered) + int(successor));
        QString currentUser = userId;
        ApiClient api;
        Session session(&api, nullptr, [&](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                currentUser = body.toObject().value("refresh_token").toString() == "switch-refresh-b" ? userB : userId;
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    currentUser == userB ? "switch-refresh-b" : "switch-refresh-a"}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", currentUser}}},
                    {"project_id", projectId}, {"otp_verified", true}, {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", projectId}, {"name", "Notification project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        NativeController controller(&api, &session);
        controller.setRealtimeMode(true);
        if (remembered) {
            session.setVault(&vault);
            controller.resumeSavedAccount(a.id);
        } else {
            controller.login(server.toString(), "alice", "synthetic-password", "");
            QTRY_COMPARE(controller.projects().size(), 1);
            controller.openProject(projectId);
        }
        QTRY_VERIFY(controller.authenticated()); QTRY_VERIFY(!controller.busy());
        if (!remembered) session.setVault(&vault); // A stays a synthesized live row; B may be remembered.
        QCOMPARE(session.currentSavedAccountId(), remembered ? a.id : QString{});
        QCOMPARE(controller.sessionSwitcherSessions().first().toMap().value("id").toString(), a.id);
        QCOMPARE(controller.sessionSwitcherSessions().first().toMap().value("isCurrent").toBool(), true);
        const auto ownerA = controller.creationOwnerKey(); QVERIFY(!ownerA.isEmpty());
        RecordingNotifications sent;
        auto *service = controller.notifications(); service->setTransport(&sent);
        const auto resetTransport = qScopeGuard([&] { service->setTransport(nullptr); });
        int retiredMetadataLookups = 0;
        service->setMetadataResolver([&](NotificationCandidate &candidate) {
            if (candidate.owner != controller.creationOwnerKey()) ++retiredMetadataLookups;
            return candidate.messageUuid == historyMessage(500).value("uuid").toString();
        });
        NotificationCandidate candidate;
        candidate.owner = ownerA; candidate.messageUuid = historyMessage(500).value("uuid").toString();
        candidate.streamUuid = streamId; candidate.topicUuid = topicId;
        candidate.authorUuid = notificationAuthor; candidate.content = "Synthetic notification";
        candidate.streamMode = "all_messages"; candidate.streamKnown = true; candidate.topicKnown = true;
        candidate.streamName = "Channel"; candidate.topicName = "Topic"; candidate.senderName = "Author";
        service->ingest(candidate);
        QCOMPARE(sent.shows.size(), 1);
        const auto aggregate = sent.lastTag(); QVERIFY(aggregate.startsWith("bucket:"));
        service->setMetadataGrace(30, 5);
        candidate.messageUuid = historyMessage(501).value("uuid").toString();
        service->ingest(candidate);
        QTRY_COMPARE(sent.shows.size(), 2);
        const auto fallback = sent.lastTag(); QVERIFY(fallback.startsWith("msg:"));
        service->setMetadataGrace(250, 5);
        candidate.messageUuid = historyMessage(502).value("uuid").toString();
        service->ingest(candidate);
        QCOMPARE(service->pendingCount(), 1);
        QSignalSpy routed(service, &NotificationService::routeRequested);
        QSignalSpy activated(service, &NotificationService::activationRequested);
        if (transition == "switcher") controller.logoutWorkspaceSession(a.id);
        else if (transition == "ordinary") controller.logout();
        else if (transition == "switch") controller.selectWorkspaceSession(b.id);
        else if (transition == "add-server") controller.openAddServer();
        else if (transition == "refresh") session.requestRefresh();
        else controller.logoutWorkspaceSession(b.id);
        const bool keepsOwner = transition == "refresh" || transition == "remove-other";
        if (transition == "switch" || (transition == "switcher" && successor)) {
            QTRY_VERIFY(controller.authenticated()); QTRY_VERIFY(!controller.busy());
            QTRY_COMPARE(session.user(), userB);
            QVERIFY(controller.creationOwnerKey() != ownerA);
        } else if (keepsOwner) {
            QTRY_VERIFY(!controller.busy()); QVERIFY(controller.authenticated());
            QCOMPARE(controller.creationOwnerKey(), ownerA);
        } else {
            QTRY_VERIFY(!controller.authenticated());
        }
        if (observation == "banners") {
            QCOMPARE(sent.closed.contains(aggregate), !keepsOwner);
            QCOMPARE(sent.closed.contains(fallback), !keepsOwner);
            QCOMPARE(service->trackedTagCount(), keepsOwner ? 1 : 0);
        } else if (observation == "pending") {
            QTest::qWait(350); // Longer than the real shortened grace timer.
            QCOMPARE(sent.shows.size(), keepsOwner ? 3 : 2);
            QCOMPARE(service->pendingCount(), 0);
            QCOMPARE(retiredMetadataLookups, 0);
        } else {
            service->click(aggregate); service->click(fallback);
            QCOMPARE(routed.size(), keepsOwner ? 2 : 0);
            QCOMPARE(activated.size(), keepsOwner ? 2 : 0);
            if (!keepsOwner) {
                QVERIFY(controller.selectedStream().isEmpty());
                QVERIFY(controller.selectedTopic().isEmpty());
            }
        }
    }

    void sessionSwitcherLogoutRoutesThroughNextInbox()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        const QString userC{"88888888-8888-4888-8888-888888888888"};
        const QString projectC{"99999999-9999-4999-9999-999999999999"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        SavedAccount c{SessionVault::accountId(server, projectC, userC), server, projectC, userC, "cara", "Gamma"};
        bool savedA = false;
        bool savedB = false;
        bool savedC = false;
        vault.save(a, "switch-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "switch-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        vault.save(c, "switch-refresh-c", [&](const QString &error) { QVERIFY(error.isEmpty()); savedC = true; });
        QTRY_VERIFY(savedA && savedB && savedC);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("switch-refresh-a", {userId, projectId});
        transport->insert("switch-refresh-b", {userB, projectB});
        transport->insert("switch-refresh-c", {userC, projectC});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Switcher project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        controller.publishSessionProjection(a.id, QVariantMap{
            {"unreadByFolderId", QVariantMap{{QStringLiteral("00000000-0000-0000-0000-000000000000"), 5}}}});
        // Removing a non-current remembered account keeps the live session.
        controller.logoutWorkspaceSession(c.id);
        QVERIFY(controller.authenticated());
        QTRY_COMPARE(controller.savedAccounts().size(), 2);
        // The projection registry forgets removed accounts.
        controller.publishSessionProjection(c.id, QVariantMap{
            {"unreadByFolderId", QVariantMap{{QStringLiteral("00000000-0000-0000-0000-000000000000"), 9}}}});
        controller.forgetSavedAccount(c.id);
        QVERIFY(controller.authenticated());
        // Logging out of the current session removes it and activates the next
        // remembered inbox (workspace-post-logout-route.lib.ts).
        QTRY_VERIFY(!controller.busy());
        controller.logoutWorkspaceSession(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        QTRY_COMPARE(controller.savedAccounts().size(), 1);
        QTRY_COMPARE(controller.sessionSwitcherSessions().first().toMap().value("id").toString(), b.id);
        QCOMPARE(controller.sessionSwitcherSessions().first().toMap().value("isCurrent").toBool(), true);
        QVERIFY(!secrets.values.contains(a.id));
        // Removing the last remembered session leaves the sign-in step.
        controller.logoutWorkspaceSession(b.id);
        QTRY_VERIFY(!controller.authenticated());
        QCOMPARE(controller.savedAccounts().size(), 0);
        QVERIFY(secrets.values.isEmpty());
    }

    void sessionSwitcherLogoutReportsFailedCredentialRemoval()
    {
        // exo-review #170: resuming the successor must not swallow a failed
        // secure-store removal of the logged-out credential. The successor's
        // attempt may no longer discard the removal error, and the error has
        // to reach the user before the successor finishes taking over.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerFailingRemovalSecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "switch-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "switch-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("switch-refresh-a", {userId, projectId});
        transport->insert("switch-refresh-b", {userB, projectB});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Switcher project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        bool removalErrorSeen = false;
        bool removalBeforeSuccessor = false;
        bool loggedOut = false;
        bool successorReady = false;
        connect(&controller, &NativeController::stateChanged, &controller, [&] {
            if (!removalErrorSeen && controller.error().contains("could not be removed")) {
                removalErrorSeen = true;
                removalBeforeSuccessor = !successorReady;
            }
            if (!loggedOut && !controller.authenticated()) loggedOut = true;
            if (loggedOut && !successorReady && controller.authenticated() && !controller.busy())
                successorReady = true;
        });
        controller.logoutWorkspaceSession(a.id);
        // The successor promise still holds: the next remembered inbox wins.
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        QTRY_VERIFY(successorReady);
        QCOMPARE(controller.savedAccounts().size(), 1);
        QCOMPARE(controller.sessionSwitcherSessions().first().toMap().value("id").toString(), b.id);
        // The failed vault removal must surface, not be discarded by the
        // successor's advanced attempt, and it must precede the handover.
        QVERIFY2(removalErrorSeen, qPrintable(QStringLiteral("error=%1").arg(controller.error())));
        QVERIFY(removalBeforeSuccessor);
        // The credential genuinely survived the failed removal - which is
        // exactly why the user was told about it.
        QVERIFY(secrets.values.contains(a.id));
        QVERIFY(secrets.values.contains(b.id));
    }

    void sessionSwitcherLogoutClearsSynthesizedLiveSession()
    {
        // exo-review #170: while the live session has no saved-account
        // binding, the switcher renders a row with a synthesized id. Logging
        // out that row must clear the live session, not try to forget a row
        // that was never remembered.
        const QUrl server("https://switcher.invalid");
        ApiClient api;
        Session session(&api, nullptr, [&api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            const auto grant = body.toObject().value("grant_type").toString();
            if (path.endsWith("/actions/get_token/invoke")
                && (grant == "login+password" || grant == "refresh_token")) {
                data = QJsonObject{{"access_token", "synthetic-token"},
                    {"refresh_token", "synthetic-refresh"}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", userId}}},
                    {"project_id", projectId}, {"otp_verified", true}, {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", projectId},
                    {"name", "Live project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        NativeController controller(&api, &session);   // No vault: the live identity stays unsaved.
        controller.login(server.toString(), "alice", "synthetic-password", "");
        QTRY_COMPARE(controller.projects().size(), 1);
        controller.openProject(projectId);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        QVERIFY(session.currentSavedAccountId().isEmpty());
        const auto rows = controller.sessionSwitcherSessions();
        QCOMPARE(rows.size(), 1);
        const auto liveId = SessionVault::accountId(server, projectId, userId);
        QVERIFY(!liveId.isEmpty());
        QCOMPARE(rows.first().toMap().value("id").toString(), liveId);
        QCOMPARE(rows.first().toMap().value("isCurrent").toBool(), true);
        // Logging out the synthesized live row clears the live session and
        // lands back on the sign-in step instead of "forgetting" an unknown row.
        controller.logoutWorkspaceSession(liveId);
        QTRY_VERIFY(!controller.authenticated());
        QCOMPARE(controller.loginStep(), QString("organization"));
        QVERIFY(controller.error().isEmpty());
    }

    void sessionSwitcherDelayedLogoutKeepsNewerAccountChoice()
    {
        // exo-review #170 round 2: a logout whose secure-store removal stays
        // in flight must not override a session the user picked meanwhile.
        // The successor handover is captured at logout time; releasing the
        // held removal after the user selected another account must leave
        // the newer choice in charge.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerHeldRemovalSecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://switcher.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        const QString userC{"88888888-8888-4888-8888-888888888888"};
        const QString projectC{"99999999-9999-4999-9999-999999999999"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        SavedAccount c{SessionVault::accountId(server, projectC, userC), server, projectC, userC, "cara", "Gamma"};
        bool savedA = false;
        bool savedB = false;
        bool savedC = false;
        vault.save(a, "switch-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "switch-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        vault.save(c, "switch-refresh-c", [&](const QString &error) { QVERIFY(error.isEmpty()); savedC = true; });
        QTRY_VERIFY(savedA && savedB && savedC);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("switch-refresh-a", {userId, projectId});
        transport->insert("switch-refresh-b", {userB, projectB});
        transport->insert("switch-refresh-c", {userC, projectC});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Switcher project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        // Log out of the current account; the secure-store removal is held.
        controller.logoutWorkspaceSession(a.id);
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return secrets.releaseRemove != nullptr; })(), 5000);
        QTRY_VERIFY(!controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        // While the removal is pending, the user picks another remembered
        // account. The session binds the newer choice immediately, even while
        // the vault queue parks its load behind the pending removal.
        controller.selectWorkspaceSession(c.id);
        QCOMPARE(session.currentSavedAccountId(), c.id);
        // The removal completes late; its captured successor must not win.
        // The vault completion runs synchronously inside release(), so the
        // session binding right afterwards already shows the overwrite.
        const auto release = std::exchange(secrets.releaseRemove, {});
        QVERIFY(release);
        release();
        QCOMPARE(session.currentSavedAccountId(), c.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ const auto rows = controller.sessionSwitcherSessions();
            return !rows.isEmpty() && rows.first().toMap().value("id").toString() == c.id
                && rows.first().toMap().value("isCurrent").toBool(); })(), 10000);
        // The released removal did land; the untouched accounts survive.
        QVERIFY(!secrets.values.contains(a.id));
        QVERIFY(secrets.values.contains(b.id));
        QVERIFY(secrets.values.contains(c.id));
    }

    // Acceptance (6): the auth idle guard is inactive before login, armed for
    // the live session, and cancelled by a manual sign-out.
    void authIdleGuardFollowsTheLiveSession()
    {
        Fixture fixture;
        auto &c = fixture.controller;
        QSignalSpy changed(&c, &NativeController::authGuardActiveChanged);
        QVERIFY(!c.isAuthGuardActive()); // inactive before login
        QVERIFY(fixture.start());
        QVERIFY(c.isAuthGuardActive()); // armed for the live session
        QCOMPARE(changed.count(), 1);
        c.logout();
        QVERIFY(!c.isAuthGuardActive()); // cancelled by manual logout
        QCOMPARE(changed.count(), 2);
    }

    // Acceptance (2)/(6): an unattended deadline routes through the same
    // NativeController::logout as a manual sign-out: signedOut exactly once
    // with the same cleared session state, and the guard disarms with it.
    void authIdleGuardExpirySignsOutExactlyOnceLikeManualLogout()
    {
        Fixture fixture;
        auto &c = fixture.controller;
        QVERIFY(fixture.start());
        auto *guard = c.authGuard();
        QVERIFY(guard);
        guard->setWindowsVisible(true);
        guard->setPollIntervalMs(5);
        qint64 fake = 1'000'000'000LL;
        guard->setNowProvider([&fake] { return fake; });
        guard->setTimeoutPreset(QStringLiteral("6h"));
        QVERIFY(guard->active());
        QSignalSpy signedOut(&fixture.session, &Session::signedOut);
        fake += 21600000LL + 1; // the full idle window plus one millisecond
        QTRY_VERIFY_WITH_TIMEOUT(signedOut.count() == 1, 2000);
        // Same observable end state as a manual c.logout(): live credentials
        // are gone (Session::logout also wipes the secure store) and the
        // guard follows the signedOut signal down.
        QVERIFY(!c.authenticated());
        QVERIFY(c.account().isEmpty());
        QVERIFY(!c.isAuthGuardActive());
        fake += 7LL * 24 * 3600 * 1000;
        QTest::qWait(80);
        QCOMPARE(signedOut.count(), 1); // exactly once, never refires
    }

    // Live preset reaction: a preference change re-arms the running guard
    // without any restart, mirroring the layout hook effect dependency.
    void authIdleGuardReactsToPreferenceChangesLive()
    {
        Fixture fixture;
        auto &c = fixture.controller;
        QTemporaryDir directory;
        NativePreferences preferences(directory.filePath("preferences.ini"));
        c.setPreferences(&preferences);
        QVERIFY(fixture.start());
        auto *guard = c.authGuard();
        QVERIFY(guard);
        QVERIFY(guard->active());
        const auto threeDayDeadline = guard->expiresAtMs();
        preferences.setAuthIdleTimeout(QStringLiteral("6h"));
        const auto sixHours = 21600000LL;
        const auto elapsed = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(qAbs(guard->expiresAtMs() - (elapsed + sixHours)) < 5000); // re-armed to 6h
        preferences.setAuthIdleTimeout(QStringLiteral("never"));
        QVERIFY(!guard->active()); // cancel-only, like the hook cleanup test
        QVERIFY(!c.isAuthGuardActive());
        QVERIFY(threeDayDeadline > 0);
    }

    // Regression (PR #226 review, ID 4555758295): detaching the preferences
    // object, changing the preset on it while detached (the change signal is
    // ignored then), and reattaching the very same object must re-read the
    // current preset - skipping init on reattach would leave the guard armed
    // with the stale deadline from before the detach.
    void authIdleGuardReadoptsPresetChangedWhilePreferencesDetached()
    {
        Fixture fixture;
        auto &c = fixture.controller;
        QTemporaryDir directory;
        NativePreferences preferences(directory.filePath("preferences.ini"));
        c.setPreferences(&preferences);
        QVERIFY(fixture.start());
        auto *guard = c.authGuard();
        QVERIFY(guard);
        QVERIFY(guard->active());
        preferences.setAuthIdleTimeout(QStringLiteral("6h"));
        c.setPreferences(nullptr); // detach: signal changes from here on are missed
        preferences.setAuthIdleTimeout(QStringLiteral("24h")); // the missed change
        c.setPreferences(&preferences); // reattach the same object
        QVERIFY(guard->active());
        const auto twentyFourHours = 86400000LL;
        const auto elapsed = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(qAbs(guard->expiresAtMs() - (elapsed + twentyFourHours)) < 5000); // fresh 24h, not stale 6h
        // Live reaction still works after the reattachment, with exactly one
        // signal connection (no duplicate re-arm through the old binding).
        preferences.setAuthIdleTimeout(QStringLiteral("never"));
        QVERIFY(!guard->active());
        QVERIFY(!c.isAuthGuardActive());
    }

    // Issue #789 review (finding 4679305627): a fast token reply must not
    // cancel the startup cache attempt before the cached rows project. The
    // renewal sweep fires while the startup identity's cache open/lookup is
    // still in flight; the attempt is identity-fenced and must survive the
    // generation bump, so the cached rows still paint while the slow
    // introspect leg keeps the session unauthenticated.
    void fastTokenRenewalKeepsStartupCacheAttempt()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://startup-fast-token.invalid");
        SavedAccount saved{SessionVault::accountId(server, projectId, userId), server,
            projectId, userId, "alice", "Alpha"};
        bool stored = false;
        vault.save(saved, "fast-refresh", [&](const QString &error) {
            QVERIFY2(error.isEmpty(), qPrintable("vault save: " + error)); stored = true; });
        QTRY_VERIFY(stored);
        // The saved store holds one stale cached channel for this identity.
        const QString cachedStream = "55555555-5555-4555-8555-555555555555";
        const QJsonObject streamDto{
            {"uuid", cachedStream}, {"project_id", projectId}, {"user_uuid", userId},
            {"owner", userId}, {"name", "Cached startup channel"}, {"description", ""},
            {"role", "owner"}, {"notification_mode", "all_messages"}, {"source_name", "native"},
            {"provider_uuid", QJsonValue::Null}, {"provider_identity", QJsonValue::Null},
            {"invite_only", false}, {"announce", false}, {"private", false},
            {"is_archived", false}, {"encryption", false},
            {"current_encryption_key_uuid", QJsonValue::Null},
            {"direct_user_uuid", QJsonValue::Null},
            {"default_topic_uuid", "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"},
            {"unread_count", 0}, {"active_unread_count", 0}, {"passive_unread_count", 0},
            {"last_message_uuid", QJsonValue::Null},
            {"created_at", "2026-01-02T10:00:00Z"}, {"updated_at", "2026-01-02T10:00:00Z"}};
        {
            const auto savedAt = QDateTime::currentMSecsSinceEpoch() - NativeCache::Policy{}.ttlMs - 1000;
            NativeCache seed(directory.path(), {}, true, [savedAt] { return savedAt; });
            QVERIFY(seed.open(server, projectId, userId));
            QVERIFY(seed.put(seed.lease(), {NativeCache::Kind::Streams, {}, {}, {}},
                QJsonArray{streamDto}));
        }
        // The token leg answers synchronously (a fast reply), so the renewal
        // sweep lands while the startup cache open is provably still pending.
        // The introspect leg is held: the user-visible window is exactly
        // token-installed-but-not-yet-authenticated.
        std::function<void()> releaseIntrospect;
        ApiClient api;
        Session session(&api, nullptr, [&](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            if (path.endsWith("/actions/get_token/invoke")
                && body.toObject().value("grant_type") == QLatin1String("refresh_token")) {
                done(ApiResult{QJsonObject{{"access_token", "fast-token"},
                    {"refresh_token", body.toObject().value("refresh_token").toString()},
                    {"expires_in", 3600}}, 200, {}, {}});
                return;
            }
            if (path.contains("introspect")) {
                const ApiResult held{QJsonObject{{"user_info",
                    QJsonObject{{"uuid", userId}}}, {"project_id", projectId},
                    {"otp_verified", true}, {"permissions", QJsonArray{}}}, 200, {}, {}};
                releaseIntrospect = [done, held] { done(held); };
                return;
            }
            QTimer::singleShot(0, &api, [done] { done(ApiResult{QJsonArray{}, 404, {}, "unexpected"}); });
        });
        session.setVault(&vault);
        NativeCacheService cache(directory.path(), {}, true);
        NativeController controller(&api, &session);
        controller.useCache(&cache);
        controller.resumeSavedAccount(saved.id);
        // The fast token install happened (the held introspect proves the
        // renewal sweep already ran) while the session is still unauthenticated.
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return static_cast<bool>(releaseIntrospect); })(), 3000);
        QVERIFY(!controller.authenticated());
        // The identity-fenced attempt must survive the generation bump: the
        // stale cached channel paints under the startup shell. RED before the
        // guard widened to the pending attempt: closeCache had discarded the
        // open/lookup in flight and the shell never replaced the sign-in card.
        QTRY_VERIFY_WITH_TIMEOUT(controller.startupCacheMode(), 3000);
        QCOMPARE(controller.streams().size(), 1);
        QCOMPARE(controller.streams().first().toMap().value("id").toString(), cachedStream);
        // The late introspect completes the session: the handover keeps the
        // painted rows instead of blanking them.
        releaseIntrospect();
        releaseIntrospect = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.startupCacheMode(), 3000);
        QCOMPARE(controller.streams().size(), 1);
    }

    // Issue #836: a temporary outage (503) on the renewal after the cached
    // first paint must keep the saved-channel shell instead of dropping to
    // the sign-in screen; the identity is remembered and an explicit retry
    // completes the session without blanking the painted rows.
    void transientResumeFailureKeepsSavedChats()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://startup-refresh-outage.invalid");
        SavedAccount saved{SessionVault::accountId(server, projectId, userId), server,
            projectId, userId, "alice", "Alpha"};
        bool stored = false;
        vault.save(saved, "outage-refresh", [&](const QString &error) {
            QVERIFY2(error.isEmpty(), qPrintable("vault save: " + error)); stored = true; });
        QTRY_VERIFY(stored);
        const QString cachedStream = "55555555-5555-4555-8555-555555555555";
        const QJsonObject streamDto{
            {"uuid", cachedStream}, {"project_id", projectId}, {"user_uuid", userId},
            {"owner", userId}, {"name", "Cached startup channel"}, {"description", ""},
            {"role", "owner"}, {"notification_mode", "all_messages"}, {"source_name", "native"},
            {"provider_uuid", QJsonValue::Null}, {"provider_identity", QJsonValue::Null},
            {"invite_only", false}, {"announce", false}, {"private", false},
            {"is_archived", false}, {"encryption", false},
            {"current_encryption_key_uuid", QJsonValue::Null},
            {"direct_user_uuid", QJsonValue::Null},
            {"default_topic_uuid", "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"},
            {"unread_count", 0}, {"active_unread_count", 0}, {"passive_unread_count", 0},
            {"last_message_uuid", QJsonValue::Null},
            {"created_at", "2026-01-02T10:00:00Z"}, {"updated_at", "2026-01-02T10:00:00Z"}};
        {
            const auto savedAt = QDateTime::currentMSecsSinceEpoch() - NativeCache::Policy{}.ttlMs - 1000;
            NativeCache seed(directory.path(), {}, true, [savedAt] { return savedAt; });
            QVERIFY(seed.open(server, projectId, userId));
            QVERIFY(seed.put(seed.lease(), {NativeCache::Kind::Streams, {}, {}, {}},
                QJsonArray{streamDto}));
        }
        // Every renewal is held until the test answers it with a status.
        std::function<void(int)> answerToken;
        ApiClient api;
        Session session(&api, nullptr, [&](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            if (path.endsWith("/actions/get_token/invoke")
                && body.toObject().value("grant_type") == QLatin1String("refresh_token")) {
                const QString refreshToken = body.toObject().value("refresh_token").toString();
                answerToken = [done, refreshToken](int status) {
                    if (status == 200)
                        done(ApiResult{QJsonObject{{"access_token", "renewed-token"},
                            {"refresh_token", refreshToken}, {"expires_in", 3600}}, 200, {}, {}});
                    else
                        done(ApiResult{QJsonObject{}, status, {}, {}});
                };
                return;
            }
            if (path.contains("introspect")) {
                done(ApiResult{QJsonObject{{"user_info",
                    QJsonObject{{"uuid", userId}}}, {"project_id", projectId},
                    {"otp_verified", true}, {"permissions", QJsonArray{}}}, 200, {}, {}});
                return;
            }
            QTimer::singleShot(0, &api, [done] { done(ApiResult{QJsonArray{}, 404, {}, "unexpected"}); });
        });
        session.setVault(&vault);
        NativeCacheService cache(directory.path(), {}, true);
        NativeController controller(&api, &session);
        controller.useCache(&cache);
        controller.resumeSavedAccount(saved.id);
        // The cached channel paints while the renewal request is in flight.
        QTRY_VERIFY_WITH_TIMEOUT(controller.startupCacheMode(), 3000);
        QTRY_VERIFY(([&]{ return static_cast<bool>(answerToken); })());
        QVERIFY(!controller.authenticated());
        // The outage answers: the shell, the rows and the saved identity all
        // stay; the degraded state is exposed instead of a sign-out.
        answerToken(503);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.sessionRenewalUnavailable(), 3000);
        QVERIFY(controller.startupCacheMode());
        QCOMPARE(controller.streams().size(), 1);
        QCOMPARE(controller.streams().first().toMap().value("id").toString(), cachedStream);
        QVERIFY(!controller.authenticated());
        QCOMPARE(session.savedAccounts().size(), 1);
        // The recovery retry (the banner button's path) completes the session
        // in place: the painted rows survive the handover, no sign-in flash.
        controller.requestSessionRenewal();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return static_cast<bool>(answerToken); })(), 3000);
        answerToken(200);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.startupCacheMode(), 3000);
        QTRY_VERIFY(!controller.sessionRenewalUnavailable());
        QCOMPARE(controller.streams().size(), 1);
    }
    // Issue #836 review round (findings 1+3): the degraded-renewal branch must
    // not widen what happens to an ALREADY READY session. A transient
    // introspect outage during a ready-session renewal keeps the pre-existing
    // contract: the session ends through fail(), no degraded flag is raised,
    // and the saved identity survives for a fresh sign-in.
    void readySessionIntrospectOutageStillEndsTheSession()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://startup-refresh-ready.invalid");
        const SavedAccount saved{SessionVault::accountId(server, projectId, userId), server,
            projectId, userId, "alice", "Alpha"};
        bool stored = false;
        vault.save(saved, "ready-outage", [&](const QString &error) {
            QVERIFY2(error.isEmpty(), qPrintable("vault save: " + error)); stored = true; });
        QTRY_VERIFY(stored);
        const QString cachedStream = "55555555-5555-4555-8555-555555555555";
        const QJsonObject streamDto{
            {"uuid", cachedStream}, {"project_id", projectId}, {"user_uuid", userId},
            {"owner", userId}, {"name", "Cached startup channel"}, {"description", ""},
            {"role", "owner"}, {"notification_mode", "all_messages"}, {"source_name", "native"},
            {"provider_uuid", QJsonValue::Null}, {"provider_identity", QJsonValue::Null},
            {"invite_only", false}, {"announce", false}, {"private", false},
            {"is_archived", false}, {"encryption", false},
            {"current_encryption_key_uuid", QJsonValue::Null},
            {"direct_user_uuid", QJsonValue::Null},
            {"default_topic_uuid", "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"},
            {"unread_count", 0}, {"active_unread_count", 0}, {"passive_unread_count", 0},
            {"last_message_uuid", QJsonValue::Null},
            {"created_at", "2026-01-02T10:00:00Z"}, {"updated_at", "2026-01-02T10:00:00Z"}};
        {
            const auto savedAt = QDateTime::currentMSecsSinceEpoch() - NativeCache::Policy{}.ttlMs - 1000;
            NativeCache seed(directory.path(), {}, true, [savedAt] { return savedAt; });
            QVERIFY(seed.open(server, projectId, userId));
            QVERIFY(seed.put(seed.lease(), {NativeCache::Kind::Streams, {}, {}, {}},
                QJsonArray{streamDto}));
        }
        std::function<void(int)> answerToken;
        int introspectCalls = 0;
        ApiClient api;
        Session session(&api, nullptr, [&](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            if (path.endsWith("/actions/get_token/invoke")
                && body.toObject().value("grant_type") == QLatin1String("refresh_token")) {
                const QString refreshToken = body.toObject().value("refresh_token").toString();
                answerToken = [done, refreshToken](int status) {
                    if (status == 200)
                        done(ApiResult{QJsonObject{{"access_token", "renewed-token"},
                            {"refresh_token", refreshToken}, {"expires_in", 3600}}, 200, {}, {}});
                    else
                        done(ApiResult{QJsonObject{}, status, {}, {}});
                };
                return;
            }
            if (path.contains("introspect")) {
                ++introspectCalls;
                if (introspectCalls >= 2) {
                    done(ApiResult{QJsonObject{}, 503, {}, {}});
                    return;
                }
                done(ApiResult{QJsonObject{{"user_info",
                    QJsonObject{{"uuid", userId}}}, {"project_id", projectId},
                    {"otp_verified", true}, {"permissions", QJsonArray{}}}, 200, {}, {}});
                return;
            }
            QTimer::singleShot(0, &api, [done] { done(ApiResult{QJsonArray{}, 404, {}, "unexpected"}); });
        });
        session.setVault(&vault);
        NativeCacheService cache(directory.path(), {}, true);
        NativeController controller(&api, &session);
        controller.useCache(&cache);
        controller.resumeSavedAccount(saved.id);
        QTRY_VERIFY_WITH_TIMEOUT(controller.startupCacheMode(), 3000);
        QTRY_VERIFY(([&]{ return static_cast<bool>(answerToken); })());
        answerToken(200);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 3000);
        QVERIFY(!controller.sessionRenewalUnavailable());
        // The periodic renewal of the ready session now hits the outage.
        session.requestRefresh();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return static_cast<bool>(answerToken); })(), 3000);
        answerToken(200);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(introspectCalls == 2, 3000);
        // Pre-existing contract: the ready session is dropped through fail(),
        // the degraded flag is NOT raised, and the saved account survives.
        QTRY_VERIFY_WITH_TIMEOUT(!controller.authenticated(), 3000);
        QVERIFY(!controller.sessionRenewalUnavailable());
        QVERIFY(!session.ready());
        QCOMPARE(session.savedAccounts().size(), 1);
    }

    // Issue #836 review round (finding 2): while a degraded resume waits for
    // the manual retry, the unverified replacement credential must not keep
    // the expiry and refresh timers running - otherwise the scheduled renewal
    // re-fires or the expiry timer drops the saved-chats shell the issue
    // asks to keep.
    void degradedResumeDoesNotKeepRenewalTimersRunning()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://startup-refresh-timers.invalid");
        const SavedAccount saved{SessionVault::accountId(server, projectId, userId), server,
            projectId, userId, "alice", "Alpha"};
        bool stored = false;
        vault.save(saved, "timers-outage", [&](const QString &error) {
            QVERIFY2(error.isEmpty(), qPrintable("vault save: " + error)); stored = true; });
        QTRY_VERIFY(stored);
        const QString cachedStream = "55555555-5555-4555-8555-555555555555";
        const QJsonObject streamDto{
            {"uuid", cachedStream}, {"project_id", projectId}, {"user_uuid", userId},
            {"owner", userId}, {"name", "Cached startup channel"}, {"description", ""},
            {"role", "owner"}, {"notification_mode", "all_messages"}, {"source_name", "native"},
            {"provider_uuid", QJsonValue::Null}, {"provider_identity", QJsonValue::Null},
            {"invite_only", false}, {"announce", false}, {"private", false},
            {"is_archived", false}, {"encryption", false},
            {"current_encryption_key_uuid", QJsonValue::Null},
            {"direct_user_uuid", QJsonValue::Null},
            {"default_topic_uuid", "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee"},
            {"unread_count", 0}, {"active_unread_count", 0}, {"passive_unread_count", 0},
            {"last_message_uuid", QJsonValue::Null},
            {"created_at", "2026-01-02T10:00:00Z"}, {"updated_at", "2026-01-02T10:00:00Z"}};
        {
            const auto savedAt = QDateTime::currentMSecsSinceEpoch() - NativeCache::Policy{}.ttlMs - 1000;
            NativeCache seed(directory.path(), {}, true, [savedAt] { return savedAt; });
            QVERIFY(seed.open(server, projectId, userId));
            QVERIFY(seed.put(seed.lease(), {NativeCache::Kind::Streams, {}, {}, {}},
                QJsonArray{streamDto}));
        }
        std::function<void(int)> answerToken;
        int tokenCalls = 0;
        int introspectCalls = 0;
        ApiClient api;
        Session session(&api, nullptr, [&](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            if (path.endsWith("/actions/get_token/invoke")
                && body.toObject().value("grant_type") == QLatin1String("refresh_token")) {
                ++tokenCalls;
                const QString refreshToken = body.toObject().value("refresh_token").toString();
                answerToken = [done, refreshToken](int status) {
                    if (status == 200)
                        done(ApiResult{QJsonObject{{"access_token", "renewed-token"},
                            {"refresh_token", refreshToken}, {"expires_in", 2}}, 200, {}, {}});
                    else
                        done(ApiResult{QJsonObject{}, status, {}, {}});
                };
                return;
            }
            if (path.contains("introspect")) {
                ++introspectCalls;
                if (introspectCalls == 1) {
                    done(ApiResult{QJsonObject{}, 503, {}, {}});
                    return;
                }
                done(ApiResult{QJsonObject{{"user_info",
                    QJsonObject{{"uuid", userId}}}, {"project_id", projectId},
                    {"otp_verified", true}, {"permissions", QJsonArray{}}}, 200, {}, {}});
                return;
            }
            QTimer::singleShot(0, &api, [done] { done(ApiResult{QJsonArray{}, 404, {}, "unexpected"}); });
        });
        session.setVault(&vault);
        NativeCacheService cache(directory.path(), {}, true);
        NativeController controller(&api, &session);
        controller.useCache(&cache);
        controller.resumeSavedAccount(saved.id);
        QTRY_VERIFY_WITH_TIMEOUT(controller.startupCacheMode(), 3000);
        QTRY_VERIFY(([&]{ return static_cast<bool>(answerToken); })());
        answerToken(200);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.sessionRenewalUnavailable(), 3000);
        const int renewalCalls = tokenCalls;
        // Wait past the point where the accepted token would have expired and
        // past the point where the scheduled renewal timer would have re-fired.
        QTest::qWait(3000);
        // Neither timer fired: no silent renewal attempt, and the degraded
        // shell with the cached rows and the saved identity is still intact.
        QCOMPARE(tokenCalls, renewalCalls);
        QVERIFY(controller.sessionRenewalUnavailable());
        QVERIFY(controller.startupCacheMode());
        QCOMPARE(controller.streams().size(), 1);
        QVERIFY(!controller.authenticated());
        QCOMPARE(session.savedAccounts().size(), 1);
        // The manual retry still completes the session in place.
        controller.requestSessionRenewal();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return static_cast<bool>(answerToken); })(), 3000);
        answerToken(200);
        answerToken = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 3000);
        QTRY_VERIFY(!controller.sessionRenewalUnavailable());
    }

    void switcherUnavailableWorkspaceRetriesAndRecovers()
    {
        // #985: selecting a saved workspace whose token refresh answers 503
        // must expose a pending then retryable state on its own row while the
        // presented workspace stays usable; retrying after recovery switches.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        Fixture a, b;
        LoopbackKeyTls tlsA(a.server.serverPort()), tlsB(b.server.serverPort());
        QVERIFY(tlsA.isListening() && tlsB.isListening());
        std::atomic<bool> bDown{true};
        b.authentication = [&](const Request &request) -> Response {
            if (request.target.path().endsWith("/get_token/invoke") && bDown)
                return Response{QJsonObject{{"error", "temporarily_unavailable"}}, 503};
            return sessionResponse(request);
        };
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const auto remember = [&](const QUrl &origin) {
            SavedAccount account{SessionVault::accountId(origin, projectId, userId),
                origin, projectId, userId, "synthetic", "Synthetic"};
            vault.save(account, "synthetic-refresh-token");
            return account.id;
        };
        const auto accountA = remember(tlsA.origin());
        const auto accountB = remember(tlsB.origin());
        QTRY_COMPARE(vault.accounts().size(), 2);
        QVERIFY(vault.setCurrentAccountId(accountA).isEmpty());

        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        QSignalSpy sessionErrors(&session, &Session::error);
        workspaces.start();
        QTRY_COMPARE(session.currentSavedAccountId(), accountA);
        QTRY_VERIFY(controller.authenticated());

        const auto switchRow = [&](const QString &id) {
            for (const auto &row : controller.sessionSwitcherSessions())
                if (row.toMap().value("id").toString() == id) return row.toMap();
            return QVariantMap{};
        };
        // B's background resume already failed while nobody selected it: no
        // row state, no window-level disturbance.
        QTRY_COMPARE(switchRow(accountB).value("switchState").toInt(), 0);

        controller.selectWorkspaceSession(accountB);
        // The switch is in flight: pending on B's row, A still presented.
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 1);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QVERIFY(controller.authenticated());
        // The 503 lands: B becomes retryable on its own row, never a window error.
        QTRY_COMPARE_WITH_TIMEOUT(switchRow(accountB).value("switchState").toInt(), 2, 3000);
        QVERIFY(!switchRow(accountB).value("switchMessage").toString().isEmpty());
        QCOMPARE(sessionErrors.size(), 0);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QVERIFY(controller.authenticated());
        // The row state and the busy release are separate announcements of
        // the same failed resume: busy drops one loop pass after switchState
        // lands, so poll it instead of pinning the same-tick value.
        QTRY_VERIFY(!controller.busy());

        // Recovery: clicking B again retries its resume, switches once and
        // clears the state.
        bDown = false;
        controller.selectWorkspaceSession(accountB);
        QTRY_COMPARE_WITH_TIMEOUT(session.currentSavedAccountId(), accountB, 3000);
        QTRY_VERIFY(controller.authenticated());
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 0);
    }

    void switcherDelayedUnavailableResultCannotDisturbNewSelection()
    {
        // #985 acceptance: a delayed failure result for B may not surface an
        // error or switch anything after the user selected another workspace.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        Fixture a, b;
        LoopbackKeyTls tlsA(a.server.serverPort()), tlsB(b.server.serverPort());
        QVERIFY(tlsA.isListening() && tlsB.isListening());
        std::function<void()> releaseB;
        bool tokenHeld = false;
        b.authentication = [&](const Request &request) -> Response {
            if (request.target.path().endsWith("/get_token/invoke") && !tokenHeld) {
                tokenHeld = true;
                Response response{QJsonObject{{"error", "temporarily_unavailable"}}, 503};
                response.defer = [&releaseB](std::function<void()> send) { releaseB = std::move(send); };
                return response;
            }
            return sessionResponse(request);
        };
        auto releaseGuard = qScopeGuard([&releaseB] { if (releaseB) releaseB(); });
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const auto remember = [&](const QUrl &origin) {
            SavedAccount account{SessionVault::accountId(origin, projectId, userId),
                origin, projectId, userId, "synthetic", "Synthetic"};
            vault.save(account, "synthetic-refresh-token");
            return account.id;
        };
        const auto accountA = remember(tlsA.origin());
        const auto accountB = remember(tlsB.origin());
        QTRY_COMPARE(vault.accounts().size(), 2);
        QVERIFY(vault.setCurrentAccountId(accountA).isEmpty());

        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.start();
        QTRY_COMPARE(session.currentSavedAccountId(), accountA);
        QTRY_VERIFY(controller.authenticated());

        const auto switchRow = [&](const QString &id) {
            for (const auto &row : controller.sessionSwitcherSessions())
                if (row.toMap().value("id").toString() == id) return row.toMap();
            return QVariantMap{};
        };
        controller.selectWorkspaceSession(accountB);
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 1);
        // The user moves on to A before B's refresh answers.
        controller.selectWorkspaceSession(accountA);
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 0);

        QSignalSpy sessionErrors(&session, &Session::error);
        QVERIFY(releaseB);
        releaseB();
        QTest::qWait(500);
        QCOMPARE(sessionErrors.size(), 0);
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 0);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QVERIFY(controller.authenticated());
    }

    void switcherFailureFeedbackClearedByAnotherSelection()
    {
        // #985 review finding 1: a retryable failure must stay visible until
        // it is cleared or replaced - selecting another workspace (or signing
        // out) has to find and retire the destination's row state, so the
        // failed target may not be dropped the moment the failure is published.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        Fixture a, b;
        LoopbackKeyTls tlsA(a.server.serverPort()), tlsB(b.server.serverPort());
        QVERIFY(tlsA.isListening() && tlsB.isListening());
        std::atomic<bool> bDown{true};
        b.authentication = [&](const Request &request) -> Response {
            if (request.target.path().endsWith("/get_token/invoke") && bDown)
                return Response{QJsonObject{{"error", "temporarily_unavailable"}}, 503};
            return sessionResponse(request);
        };
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const auto remember = [&](const QUrl &origin) {
            SavedAccount account{SessionVault::accountId(origin, projectId, userId),
                origin, projectId, userId, "synthetic", "Synthetic"};
            vault.save(account, "synthetic-refresh-token");
            return account.id;
        };
        const auto accountA = remember(tlsA.origin());
        const auto accountB = remember(tlsB.origin());
        QTRY_COMPARE(vault.accounts().size(), 2);
        QVERIFY(vault.setCurrentAccountId(accountA).isEmpty());

        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.start();
        QTRY_COMPARE(session.currentSavedAccountId(), accountA);
        QTRY_VERIFY(controller.authenticated());

        const auto switchRow = [&](const QString &id) {
            for (const auto &row : controller.sessionSwitcherSessions())
                if (row.toMap().value("id").toString() == id) return row.toMap();
            return QVariantMap{};
        };
        controller.selectWorkspaceSession(accountB);
        QTRY_COMPARE_WITH_TIMEOUT(switchRow(accountB).value("switchState").toInt(), 2, 3000);
        QVERIFY(!switchRow(accountB).value("switchMessage").toString().isEmpty());
        // The failure holds its place on B's row until cleared or replaced.
        QTest::qWait(200);
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 2);
        // Picking the presented workspace retires B's failure feedback.
        controller.selectWorkspaceSession(accountA);
        QCOMPARE(switchRow(accountB).value("switchState").toInt(), 0);
        // The slot is re-usable: a later attempt on B can fail and surface again.
        controller.selectWorkspaceSession(accountB);
        QTRY_COMPARE_WITH_TIMEOUT(switchRow(accountB).value("switchState").toInt(), 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(switchRow(accountB).value("switchState").toInt(), 2, 3000);
        QCOMPARE(session.currentSavedAccountId(), accountA);
        QVERIFY(controller.authenticated());
    }

    void sessionSwitcherForwardingSeamsPersistLedgerState()
    {
        // #1070: WorkspaceSessions exposes the reauth ledger seams for the
        // detector (#1071) and the reauth form (#1072) without touching the
        // vault directly; forwarding must mark and restore in the shared vault.
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-seam.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "reauth-seam-refresh", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        QVERIFY(workspaces.markReauthRequired(a.id).isEmpty());
        bool flagged = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) flagged = row.reauthRequired;
        QVERIFY(flagged);
        QVERIFY(workspaces.restoreReauthorizedSession(a.id).isEmpty());
        bool restored = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) restored = !row.reauthRequired && row.authorizedAtMs > 0;
        QVERIFY(restored);
        // Unknown identities are rejected by the shared vault contract.
        const QString ghost(QString(QChar('0')).repeated(64));
        QVERIFY(!workspaces.markReauthRequired(ghost).isEmpty());
        QCOMPARE(secrets.values.size(), 1);
    }

    // #1071 acceptance 1: the idle guard deadline marks the CURRENT remembered
    // account reauth-required and retires the live runtime through detach.
    // Unlike logout() it forgets nothing: the other row stays unflagged, the
    // secure store keeps both refresh secrets, and both vault rows survive
    // byte-intact (docs/NATIVE_DESKTOP_REAUTH_ON_EXPIRY.md).
    void reauthGuardFireMarksOnlyCurrentAccountAndKeepsScope()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-guard.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "guard-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "guard-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("guard-refresh-a", {userId, projectId});
        transport->insert("guard-refresh-b", {userB, projectB});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Guard project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(controller.isAuthGuardActive());

        auto *guard = controller.authGuard();
        QVERIFY(guard);
        guard->setWindowsVisible(true);
        guard->setPollIntervalMs(5);
        qint64 fake = 1'000'000'000LL;
        guard->setNowProvider([&fake] { return fake; });
        guard->setTimeoutPreset(QStringLiteral("6h"));
        QVERIFY(guard->active());
        QSignalSpy signedOut(&session, &Session::signedOut);
        fake += 21600000LL + 1; // the full idle window plus one millisecond
        QTRY_VERIFY_WITH_TIMEOUT(signedOut.count() == 1, 2000);

        // The live runtime is retired...
        QVERIFY(!controller.authenticated());
        QVERIFY(!controller.isAuthGuardActive());
        // ...but nothing is forgotten: the current row carries the flag, the
        // other remembered row is untouched, and both secrets survive.
        bool flagged = false;
        bool otherFlagged = true;
        int rows = 0;
        for (const auto &row : vault.accounts()) {
            ++rows;
            if (row.id == a.id) flagged = row.reauthRequired;
            if (row.id == b.id) otherFlagged = row.reauthRequired;
        }
        QCOMPARE(rows, 2);
        QVERIFY(flagged);
        QVERIFY(!otherFlagged);
        QCOMPARE(secrets.values.size(), 2);
        // The guard never refires while no live session exists.
        fake += 7LL * 24 * 3600 * 1000;
        QTest::qWait(80);
        QCOMPARE(signedOut.count(), 1);
    }

    // #1126: the background runtime's OWN idle guard retires the runtime
    // synchronously inside its `authenticated` fan-out (aged mount baseline:
    // mark + detach) before the WorkspaceSessions slot reaches present(); the
    // headless harness cannot raise window visibility to mount-fire that guard,
    // so pin the nested-presentation contract at the state seam (precedent:
    // rowPreviewNetworkInFlightForTest). A retired runtime must never reach
    // Session::present's ready-source assert - it must be refused, leaving the
    // shell degraded-but-alive and the vault untouched.
    void agedResumeRetiredRuntimeIsNeverPresented()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://aged-resume.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        a.authorizedAtMs = 1000000;
        bool saved = false;
        vault.save(a, "aged-resume-refresh", [&](const QString &error) { QVERIFY(error.isEmpty()); saved = true; });
        QTRY_VERIFY(saved);
        QVERIFY(vault.setCurrentAccountId(a.id).isEmpty());
        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.start();
        workspaces.retireAndPresentRuntimeForTest(a.id);
        QTest::qWait(150);
        QVERIFY(!controller.authenticated());
        QVERIFY(!session.ready());
        QVERIFY(!vault.currentAccountId().isEmpty()); // no implicit sign-out
    }

    // #1135: live order of a reauth-flagged cold start - the shell already
    // presents the runtime's local identity (busy raised) while the renewal
    // runs; the idle guard's mark-and-detach then retires the source and
    // fences its in-flight introspect, so neither present() nor the
    // renewalUnavailableChanged mirror can ever run. The busy edge raised by
    // presentLocalIdentity MUST settle with the source's retirement: a
    // permanently busy controller leaves every reauth-card control disabled
    // forever (live repro on #1067, evidence ~/dev/qa/evidence/1067/).
    void retiredPresentedSourceReleasesTheShellBusyState()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        Fixture fixture;
        LoopbackKeyTls tls(fixture.server.serverPort());
        QVERIFY(tls.isListening());
        std::function<void()> releaseIntrospect;
        fixture.authentication = [&](const Request &request) -> Response {
            if (request.target.path().endsWith("/actions/introspect")) {
                Response held = sessionResponse(request);
                // Handler captures must outlive the Fixture and every deferred send.
                held.defer = [&releaseIntrospect](std::function<void()> send) { releaseIntrospect = std::move(send); };
                return held;
            }
            return sessionResponse(request);
        };
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        SavedAccount account{SessionVault::accountId(tls.origin(), projectId, userId),
            tls.origin(), projectId, userId, "synthetic", "Synthetic"};
        account.authorizedAtMs = 1000000; // aged: what mounts the guard on a stale baseline
        vault.save(account, "synthetic-refresh-token");
        const QString id = account.id;
        QTRY_COMPARE(vault.accounts().size(), 1);
        QVERIFY(vault.setCurrentAccountId(id).isEmpty());
        ApiClient api;
        Session session(&api);
        session.setVault(&vault);
        NativeController controller(&api, &session);
        RealtimeCursorStore cursors(directory.filePath("cursors"));
        WorkspaceSessions workspaces(session, controller, vault, cursors);
        workspaces.start();
        // The shell presents the local identity and raises its wait while the
        // renewal is verifiably in flight (the exact state #1135 stranded).
        QTRY_VERIFY_WITH_TIMEOUT(controller.busy(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(static_cast<bool>(releaseIntrospect), 3000);
        workspaces.retireAndPresentRuntimeForTest(id);
        releaseIntrospect(); // the fenced late reply must not resurrect anything
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        QTest::qWait(150); // and it must stay settled
        QVERIFY(!controller.busy());
        QVERIFY(session.renewalUnavailable()); // the refusal is surfaced
        QVERIFY(!controller.authenticated());
        QVERIFY(!session.ready());
        QVERIFY(!vault.currentAccountId().isEmpty()); // no implicit sign-out
    }

    // #1106 findings 1/2 (PR #1099 review): a ledger write failure at the idle
    // deadline must never leave the expired runtime live behind a one-shot
    // guard that has already fired and will not retry. The persistence error
    // is reported AND the session retires anyway; the unmarked row keeps the
    // mark retryable on the next sign-in.
    void reauthGuardFireWithLedgerFailureStillRetiresSession()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-markfail.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "markfail-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("markfail-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Markfail project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(controller.isAuthGuardActive());
        auto *guard = controller.authGuard();
        QVERIFY(guard);
        guard->setWindowsVisible(true);
        guard->setPollIntervalMs(5);
        qint64 fake = 1'000'000'000LL;
        guard->setNowProvider([&fake] { return fake; });
        guard->setTimeoutPreset(QStringLiteral("6h"));
        QVERIFY(guard->active());
        // The ledger mark now fails persistently (first rename and its retry).
        vault.setFailMetadataRenameForTest(2);
        QSignalSpy signedOut(&session, &Session::signedOut);
        fake += 21600000LL + 1; // the full idle window plus one millisecond
        QTRY_VERIFY_WITH_TIMEOUT(signedOut.count() == 1, 2000);
        // The expired runtime retires despite the mark failure...
        QVERIFY(!controller.authenticated());
        QVERIFY(!controller.isAuthGuardActive());
        // ...the persistence error surfaces, and the ledger stays byte-intact
        // with the row unmarked (the retryable state).
        QVERIFY(!controller.error().isEmpty());
        bool flagged = true;
        int rows = 0;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) { ++rows; flagged = row.reauthRequired; }
        QCOMPARE(rows, 1);
        QVERIFY(!flagged);
        QCOMPARE(secrets.values.size(), 1);
    }

    // exordy finding 4747312522 (PR #1107): a failed mark still gates the saved-token
    // resume. The requirement is in force whether it was durably recorded in the
    // ledger or is still pending because the mark write failed; a saved refresh
    // token must never silently re-authenticate the account while it stands.
    // The sign-in again flow (restoreReauthorizedSession) is that account's resume path.
    void reauthMarkFailureBlocksSavedResumeUntilRecordedAndReauthorized()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-markgate.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        const QString otherUser{"66666666-6666-4666-8666-666666666666"};
        SavedAccount b{SessionVault::accountId(server, projectId, otherUser), server, projectId, otherUser, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "markgate-refresh-a", [&](const QString &error) { QVERIFY2(error.isEmpty(), qPrintable(error)); savedA = true; });
        vault.save(b, "markgate-refresh-b", [&](const QString &error) { QVERIFY2(error.isEmpty(), qPrintable(error)); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("markgate-refresh-a", {userId, projectId});
        transport->insert("markgate-refresh-b", {otherUser, projectId});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Markgate project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        // The ledger write for the reauth-required mark fails (both renames).
        vault.setFailMetadataRenameForTest(2);
        QVERIFY(!vault.markReauthRequired(a.id).isEmpty());
        // The unrecorded requirement still refuses the saved-token resume:
        // no token exchange happens, only the reference sign-in-again error.
        QSignalSpy errors(&session, &Session::error);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(), 2000);
        QVERIFY(!controller.authenticated());
        // Once the ledger recovers, the pending requirement is durably
        // recorded with the next successful write...
        vault.setFailMetadataRenameForTest(0);
        QVERIFY(vault.setCurrentAccountId(b.id).isEmpty());
        bool marked = false;
        QTRY_VERIFY_WITH_TIMEOUT(([&] { marked = false;
            for (const auto &row : vault.accounts())
                if (row.id == a.id) marked = row.reauthRequired;
            return marked; })(), 2000);
        // Signing in again satisfies the requirement and opens the resume.
        QVERIFY(vault.restoreReauthorizedSession(a.id).isEmpty());
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 3000);
    }

    // #1106 finding 6 (PR #1099 review): when restoring the reauthorized ledger
    // row fails, the row still requires reauthorization, so the freshly
    // authenticated runtime is retired and the target stays pending for retry.
    // The resume shape keeps the seam scoped: the failing rename gates exactly
    // the restore write (a full login would consume the attempts on remember).
    void reauthTargetRestoreFailureRetiresSessionAndKeepsTarget()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-restorefails.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "restorefail-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("restorefail-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, [transport, current, &api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            if (path.endsWith("/actions/get_token/invoke")) {
                *current = transport->value(body.toObject().value("refresh_token").toString());
                data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                    body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                    {"project_id", current->second}, {"otp_verified", true},
                    {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", current->second},
                    {"name", "Restorefail project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.setReauthTarget(a.id);
        // Only the restore write below consumes the gated rename attempts.
        vault.setFailMetadataRenameForTest(2);
        QSignalSpy authenticatedSpy(&session, &Session::authenticated);
        QSignalSpy signedOutSpy(&session, &Session::signedOut);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(authenticatedSpy.count() >= 1);
        // The restore failure retires the runtime (pre-fix it stayed live)...
        QTRY_VERIFY_WITH_TIMEOUT(signedOutSpy.count() >= 1, 2000);
        QVERIFY(!controller.authenticated());
        // ...the target stays pending for a retry, and the ledger flag stands.
        QCOMPARE(controller.reauthTarget(), a.id);
        bool flagged = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) flagged = row.reauthRequired;
        QVERIFY(flagged);
        QVERIFY(!controller.error().isEmpty());
    }

    // #1071 item 3: the controller wires the reference's localStorage contract
    // `workspace-auth-last-activity-at:<ownerKey>` (layout-auth-guard.hook.ts:30)
    // to QSettings: the mount persist lands before any gesture, gestures are
    // stored at the 30000 ms interval, and a fresh controller for the same
    // owner arms its deadline from the stored value, not from the wall clock.
    void reauthGuardLastActivityPersistsPerOwnerAcrossLifetime()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-activity.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "activity-refresh", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        auto transport = std::make_shared<QHash<QString, QPair<QString, QString>>>();
        auto current = std::make_shared<QPair<QString, QString>>();
        transport->insert("activity-refresh", {userId, projectId});
        // Read through the SAME default-store resolution the controller's
        // writer uses (the harness has already redirected it hermetically;
        // QSettings locks its path at first use, so a per-test setPath would
        // never retarget the controller's instances anyway).
        const auto readStored = [](const QString &owner) {
            const QSettings settings;
            return settings.value(QStringLiteral("workspace-auth-last-activity-at:") + owner).toLongLong();
        };
        const auto makeTransport = [transport, current](ApiClient &api) {
            return [&api, transport, current](const QByteArray &, const QString &path,
                const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
                const QMap<QByteArray, QByteArray> &) {
                QJsonValue data; int status = 404; QString error{"not found"};
                if (path.endsWith("/actions/get_token/invoke")) {
                    *current = transport->value(body.toObject().value("refresh_token").toString());
                    data = QJsonObject{{"access_token", "synthetic-token"}, {"refresh_token",
                        body.toObject().value("refresh_token").toString()}, {"expires_in", 3600}};
                    status = 200; error.clear();
                } else if (path.endsWith("/actions/introspect")) {
                    data = QJsonObject{{"user_info", QJsonObject{{"uuid", current->first}}},
                        {"project_id", current->second}, {"otp_verified", true},
                        {"permissions", QJsonArray{}}};
                    status = 200; error.clear();
                } else if (path == "/api/core/v1/iam/projects/") {
                    data = QJsonArray{QJsonObject{{"uuid", current->second},
                        {"name", "Activity project"}, {"status", "ACTIVE"}}};
                    status = 200; error.clear();
                }
                const ApiResult result{data, status, {}, error};
                QTimer::singleShot(0, &api, [done, result] { done(result); });
            };
        };
        qint64 carried = 0;
        qint64 firstGesture = 0;
        QString owner;
        {
            ApiClient api;
            Session session(&api, nullptr, makeTransport(api));
            session.setVault(&vault);
            NativeController controller(&api, &session);
            controller.resumeSavedAccount(a.id);
            QTRY_VERIFY(controller.authenticated());
            QTRY_VERIFY(controller.isAuthGuardActive());
            auto *guard = controller.authGuard();
            QVERIFY(guard);
            guard->setWindowsVisible(true);
            guard->setPollIntervalMs(600'000); // no auto-fire during assertions
            owner = controller.ownerKey();
            QVERIFY(!owner.isEmpty());
            // Mount persist (hook:92): a baseline is stored before any gesture.
            QVERIFY(readStored(owner) > 0);
            qint64 fake = QDateTime::currentMSecsSinceEpoch() + 60'000;
            guard->setNowProvider([&fake] { return fake; });
            guard->noteActivity();
            QCOMPARE(readStored(owner), fake); // past the window: lands at once
            firstGesture = fake;
            fake += 10'000;
            guard->noteActivity();
            QCOMPARE(readStored(owner), firstGesture); // inside the window: throttled
            // #1106 finding 3: teardown flushes the pending delta instead of
            // letting the close roll the baseline back to the previous write.
            carried = fake;
        }
        QCOMPARE(readStored(owner), carried); // destructor flush landed
        // A fresh controller for the same owner carries the deadline: the arm
        // is max(stored, authorizedAtMs) + timeout, not now + timeout.
        ApiClient api2;
        Session session2(&api2, nullptr, makeTransport(api2));
        session2.setVault(&vault);
        NativeController controller2(&api2, &session2);
        controller2.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller2.authenticated());
        auto *guard2 = controller2.authGuard();
        QVERIFY(guard2);
        QVERIFY(guard2->active());
        QCOMPARE(guard2->expiresAtMs(), carried + 3LL * 24 * 60 * 60 * 1000);
        // No setPath reset here: the harness owns the default-store redirect
        // and restores it in cleanupTestCase.
    }

    // #1384: a fresh login without a saved-account row on an owner key whose
    // persisted last-activity value is older than the idle window (carried
    // from an earlier run) must survive the guard mount. The reference mount
    // baseline is max(persistedAt, authorizedAtMs) where authorizedAtMs always
    // describes the live session; for an unsaved session the authorization
    // that just completed IS now. A carried stale baseline must not fire the
    // deadline at mount: with no ledger row the expiry falls back to the legacy
    // full sign-out and evicts the session that just signed in
    // (native-native-e2ee-read flake family).
    void guardCarriedStaleActivitySurvivesFreshUnsavedLogin()
    {
        const QUrl server("https://stale-carried-activity.invalid");
        const QString owner = SessionVault::accountId(server, projectId, userId);
        QVERIFY(!owner.isEmpty());
        const qint64 stale = QDateTime::currentMSecsSinceEpoch() - 4LL * 24 * 60 * 60 * 1000;
        const QString key = QStringLiteral("workspace-auth-last-activity-at:") + owner;
        {
            QSettings settings;
            settings.setValue(key, stale);
            settings.sync();
        }
        ApiClient api;
        Session session(&api, nullptr, [&api](const QByteArray &, const QString &path,
            const QJsonValue &body, const QUrlQuery &, ApiClient::Callback done, bool,
            const QMap<QByteArray, QByteArray> &) {
            QJsonValue data; int status = 404; QString error{"not found"};
            const auto grant = body.toObject().value("grant_type").toString();
            if (path.endsWith("/actions/get_token/invoke")
                && (grant == "login+password" || grant == "refresh_token")) {
                data = QJsonObject{{"access_token", "synthetic-token"},
                    {"refresh_token", "synthetic-refresh"}, {"expires_in", 3600}};
                status = 200; error.clear();
            } else if (path.endsWith("/actions/introspect")) {
                data = QJsonObject{{"user_info", QJsonObject{{"uuid", userId}}},
                    {"project_id", projectId}, {"otp_verified", true}, {"permissions", QJsonArray{}}};
                status = 200; error.clear();
            } else if (path == "/api/core/v1/iam/projects/") {
                data = QJsonArray{QJsonObject{{"uuid", projectId},
                    {"name", "Stale activity project"}, {"status", "ACTIVE"}}};
                status = 200; error.clear();
            }
            const ApiResult result{data, status, {}, error};
            QTimer::singleShot(0, &api, [done, result] { done(result); });
        });
        NativeController controller(&api, &session);   // No vault: the live identity stays unsaved.
        controller.login(server.toString(), "alice", "synthetic-password", "");
        QTRY_COMPARE(controller.projects().size(), 1);
        controller.openProject(projectId);
        QTRY_VERIFY(controller.authenticated());
        QTRY_VERIFY(!controller.busy());
        QVERIFY(session.currentSavedAccountId().isEmpty());
        auto *guard = controller.authGuard();
        QVERIFY(guard);
        // The mount baseline must be the fresh authorization, not the carried
        // stale value: the deadline stays in the future and the guard stays
        // armed. Forcing visibility rules out the hidden-window pause so the
        // schedule pass genuinely re-checks the carried deadline (as the
        // headless guard does at mount). The spy brackets only this leg: a
        // pre-settle reset during the login wizard must not pollute it.
        QSignalSpy signedOutSpy(&session, &Session::signedOut);
        guard->setWindowsVisible(true);
        QVERIFY(guard->active());
        QVERIFY2(guard->expiresAtMs() > QDateTime::currentMSecsSinceEpoch(),
                 qPrintable(QStringLiteral("expiresAtMs=%1").arg(guard->expiresAtMs())));
        QCOMPARE(signedOutSpy.count(), 0);
        QVERIFY(controller.authenticated());
        // Mount persist: the fresh baseline replaced the carried stale value.
        {
            const QSettings settings;
            QVERIFY(settings.value(key).toLongLong() > stale);
        }
    }

    // #1071 design section 2: token expiry on a remembered-account session
    // routes through the reauth mark instead of the legacy sign-out error.
    // The toggle is on while the controller holds a remembered live session
    // and off for a plain session (public flows, window fixtures), where the
    // legacy "session expired" error path stays byte-identical.
    void reauthTokenExpiryToggleRoutesMarkAndLegacy()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-expiry.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "expiry-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "expiry-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("expiry-refresh-a", {userId, projectId});
        refreshes.insert("expiry-refresh-b", {userB, projectB});

        // With the controller: the remembered row arms the toggle and expiry
        // marks the ledger exactly like the idle guard (section 1).
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, {}, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.resumeSavedAccount(a.id);
        QTRY_VERIFY(controller.authenticated());
        QVERIFY(session.reauthOnExpiry());
        QSignalSpy signedOut(&session, &Session::signedOut);
        QSignalSpy errors(&session, &Session::error);
        session.expireAccessTokenForTest();
        QTRY_VERIFY_WITH_TIMEOUT(signedOut.count() == 1, 2000);
        QVERIFY(!controller.authenticated());
        bool flagged = false;
        bool otherFlagged = true;
        for (const auto &row : vault.accounts()) {
            if (row.id == a.id) flagged = row.reauthRequired;
            if (row.id == b.id) otherFlagged = row.reauthRequired;
        }
        QVERIFY(flagged);
        QVERIFY(!otherFlagged);
        QCOMPARE(secrets.values.size(), 2);
        for (const auto &args : errors)
            QVERIFY(!args.at(0).toString().contains(QLatin1String("expired")));
        // The retired session lost the toggle; nothing refires after teardown.
        QVERIFY(!session.reauthOnExpiry());
        session.expireAccessTokenForTest();
        QCOMPARE(signedOut.count(), 1);

        // Without the controller (plain session): default off, byte-identical
        // legacy behaviour - the sign-out error fires and the ledger stays put.
        ApiClient api2;
        Session session2(&api2, nullptr, reauthLoginTransport(api2, {}, refreshes));
        session2.setVault(&vault);
        session2.resumeSavedAccount(b.id);
        QTRY_VERIFY_WITH_TIMEOUT(session2.currentSavedAccountId() == b.id, 3000);
        QVERIFY(!session2.reauthOnExpiry());
        QTRY_VERIFY_WITH_TIMEOUT(session2.ready(), 3000);
        // Spies attached after resume: resume's own teardown is not the expiry.
        QSignalSpy signedOut2(&session2, &Session::signedOut);
        QSignalSpy errors2(&session2, &Session::error);
        session2.expireAccessTokenForTest();
        QCOMPARE(signedOut2.count(), 1);
        bool legacyError = false;
        for (const auto &args : errors2)
            if (args.at(0).toString().contains(QLatin1String("expired"))) legacyError = true;
        QVERIFY(legacyError);
        for (const auto &row : vault.accounts())
            if (row.id == b.id) QVERIFY(!row.reauthRequired);
    }

    // #1071 acceptance 2: with account A targeted for reauthorization, a
    // successful credential login as A itself restores the ledger row (flag
    // cleared, authorizedAtMs re-stamped) and consumes the target; the live
    // session survives with its cached scope (never deleted by the mark).
    void reauthTargetRestoredLoginClearsFlagAndReopensCachedScope()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-target.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "target-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        qint64 markedAuthorizedAt = 0;
        bool marked = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) { marked = row.reauthRequired; markedAuthorizedAt = row.authorizedAtMs; }
        QVERIFY(marked);
        QHash<QString, QPair<QString, QString>> logins;
        logins.insert("alice", {userId, projectId});
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("target-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, logins, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.setReauthTarget(a.id);
        QCOMPARE(controller.reauthTarget(), a.id);
        controller.login("https://reauth-target.invalid", "alice", "password", QString());
        QTRY_VERIFY_WITH_TIMEOUT(controller.projects().size() == 1, 4000);
        controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 4000);
        bool restored = false;
        qint64 restoredAt = -1;
        int rows = 0;
        for (const auto &row : vault.accounts()) {
            if (row.id != a.id) continue;
            ++rows;
            restored = !row.reauthRequired;
            restoredAt = row.authorizedAtMs;
        }
        QCOMPARE(rows, 1);
        QVERIFY(restored);
        QVERIFY(restoredAt >= markedAuthorizedAt);
        QVERIFY(restoredAt > 0);
        // The target is consumed exactly once and the login stays live.
        QVERIFY(controller.reauthTarget().isEmpty());
        QVERIFY(controller.authenticated());
        // Same-identity remember rewrites the one secret slot; nothing is
        // removed and no second row appears.
        QCOMPARE(secrets.values.size(), 1);
    }

    // #1071 acceptance 3: with A targeted, a credential login that verifies a
    // different identity does not authenticate: the completion carries the
    // reference reauthDifferentUser result and the ledger stays byte-intact.
    void reauthTargetRejectsDifferentUser()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-different.invalid");
        const QString userB{"66666666-6666-4666-8666-666666666666"};
        const QString projectB{"77777777-7777-4777-8777-777777777777"};
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        SavedAccount b{SessionVault::accountId(server, projectB, userB), server, projectB, userB, "bob", "Beta"};
        bool savedA = false;
        bool savedB = false;
        vault.save(a, "different-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        vault.save(b, "different-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
        QTRY_VERIFY(savedA && savedB);
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        qint64 markedAuthorizedAt = 0;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) markedAuthorizedAt = row.authorizedAtMs;
        QHash<QString, QPair<QString, QString>> logins;
        logins.insert("alice", {userId, projectId});
        logins.insert("bob", {userB, projectB});
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("different-refresh-a", {userId, projectId});
        refreshes.insert("different-refresh-b", {userB, projectB});
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, logins, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.setReauthTarget(a.id);
        controller.login("https://reauth-different.invalid", "bob", "password", QString());
        QTRY_VERIFY_WITH_TIMEOUT(controller.projects().size() == 1, 4000);
        controller.openProject(projectB);
        QTRY_VERIFY_WITH_TIMEOUT(controller.error() == QLatin1String("reauthDifferentUser"), 4000);
        QVERIFY(!controller.authenticated());
        // The target keeps its mark and stamp; no session stayed live.
        bool aFlagged = false;
        qint64 aAuthorizedAt = -1;
        bool bFlagged = true;
        for (const auto &row : vault.accounts()) {
            if (row.id == a.id) { aFlagged = row.reauthRequired; aAuthorizedAt = row.authorizedAtMs; }
            if (row.id == b.id) bFlagged = row.reauthRequired;
        }
        QVERIFY(aFlagged);
        QCOMPARE(aAuthorizedAt, markedAuthorizedAt);
        QVERIFY(!bFlagged);
        // The rejection consumes nothing: the target is still pending for a
        // matching retry (the #1072 form stays open until the right user).
        QCOMPARE(controller.reauthTarget(), a.id);
    }

    // #1142: an authenticated() emission that carries no settled identity is
    // not a commit. A present()/renewal handoff can announce authenticated()
    // while the identity round-trip is still in flight (empty saved id, empty
    // live owner); judging that emission detaches the settling credential
    // login and sticks the ledger flag with reauthDifferentUser forever. The
    // matcher must ignore such an emission and judge only the emission that
    // carries the verified identity.
    void reauthMatcherIgnoresEmissionWithoutVerifiedIdentity()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-settling.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "settling-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        QHash<QString, QPair<QString, QString>> logins;
        logins.insert("alice", {userId, projectId});
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("settling-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, logins, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.setReauthTarget(a.id);
        controller.login("https://reauth-settling.invalid", "alice", "password", QString());
        QTRY_VERIFY_WITH_TIMEOUT(controller.projects().size() == 1, 4000);
        // The card's credential leg settled: the token is installed and the
        // project list known, while the identity round-trip has not landed.
        // The handoff emission carries an empty saved id and an empty owner.
        QVERIFY(session.currentSavedAccountId().isEmpty());
        QVERIFY(session.user().isEmpty());
        emit session.authenticated();
        QVERIFY2(controller.error() != QLatin1String("reauthDifferentUser"),
                 qPrintable(controller.error()));
        QCOMPARE(controller.reauthTarget(), a.id);
        // The in-flight commit stays alive: the identity-carrying emission
        // settles the matcher exactly like the settled-login acceptance does.
        controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 4000);
        QVERIFY(controller.reauthTarget().isEmpty());
        QVERIFY(controller.reauthError().isEmpty());
        bool restored = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) restored = !row.reauthRequired;
        QVERIFY(restored);
    }

    // #1142 round 2: the reauthorization guard seam must not mark+detach a
    // session whose live identity is already a committed, verified owner
    // matching the open reauth target. Live submit-leg witness: the expiry
    // action fired after the card's password+TOTP exchange had settled the
    // full identity (saved id = flagged row) and before the matcher's
    // authenticated() handoff; the mark was a no-op and the detach wiped the
    // identity, so the matcher only ever saw the identity-less emission -
    // the flag stuck and the card stayed open (pre-#1143 code turned the same
    // detach into a sticky reauthDifferentUser). Per the #1071 section-2
    // rearm contract a same-owner settle must rearm the row instead.
    void reauthGuardRearmsSettledSameOwnerWithoutDetaching()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-race.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "race-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        QHash<QString, QPair<QString, QString>> logins;
        logins.insert("alice", {userId, projectId});
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("race-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, logins, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.login("https://reauth-race.invalid", "alice", "password", QString());
        QTRY_VERIFY_WITH_TIMEOUT(controller.projects().size() == 1, 4000);
        controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 4000);
        // The race state at the seam (observed verbatim by the live probes):
        // the row is flagged, the reauth card is open for it, and the live
        // session carries exactly that row's verified identity.
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        controller.setReauthTarget(a.id);
        QVERIFY(session.savedAccountIdMatchesVerifiedOwner(a.id));
        // The token-expiry seam delivers the reauthorization verdict.
        emit session.reauthorizationRequired();
        QVERIFY2(controller.authenticated(), "guard seam detached a settled same-owner session");
        QVERIFY(controller.reauthTarget().isEmpty());
        QVERIFY(controller.reauthError().isEmpty());
        QVERIFY(controller.error() != QLatin1String("reauthDifferentUser"));
        bool restored = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) restored = !row.reauthRequired;
        QVERIFY2(restored, "ledger flag stayed set after the same-owner rearm");
    }

    // exo-review finding 4 (PR #1107 round 14): the same-owner guard branch
    // cleared the reauth target and rearmed the activity guard even when the
    // ledger restore FAILED - the flagged row stayed flagged while a live
    // authenticated runtime walked away and nothing would retry. A failed
    // ledger write follows the findings-1/2 contract: keep the target (the
    // restore stays retryable) and retire the session.
    void reauthGuardKeepsTargetAndRetiresWhenRestoreFails()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        ControllerMemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QUrl server("https://reauth-restore-fail.invalid");
        SavedAccount a{SessionVault::accountId(server, projectId, userId), server, projectId, userId, "alice", "Alpha"};
        bool savedA = false;
        vault.save(a, "restore-fail-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
        QTRY_VERIFY(savedA);
        QHash<QString, QPair<QString, QString>> logins;
        logins.insert("alice", {userId, projectId});
        QHash<QString, QPair<QString, QString>> refreshes;
        refreshes.insert("restore-fail-refresh-a", {userId, projectId});
        ApiClient api;
        Session session(&api, nullptr, reauthLoginTransport(api, logins, refreshes));
        session.setVault(&vault);
        NativeController controller(&api, &session);
        controller.login("https://reauth-restore-fail.invalid", "alice", "password", QString());
        QTRY_VERIFY_WITH_TIMEOUT(controller.projects().size() == 1, 4000);
        controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(controller.authenticated(), 4000);
        QVERIFY(vault.markReauthRequired(a.id).isEmpty());
        controller.setReauthTarget(a.id);
        QVERIFY(session.savedAccountIdMatchesVerifiedOwner(a.id));
        // The restore's ledger write fails (the finding's exact failure
        // medium: the permission tightening behind the metadata commit).
        vault.setFailMetadataPermissionsForTest(true);
        emit session.reauthorizationRequired();
        // The runtime is retired: an authenticated session whose ledger
        // restore failed and whose target was consumed is exactly the state
        // the mark-failure contract forbids.
        QVERIFY2(!controller.authenticated(),
                 "failed restore left the runtime live behind a consumed target");
        // The target survives so the restore re-runs on the next settle;
        // the ledger row stays flagged until the restore commits.
        QCOMPARE(controller.reauthTarget(), a.id);
        bool flagged = false;
        for (const auto &row : vault.accounts())
            if (row.id == a.id) flagged = row.reauthRequired;
        QVERIFY2(flagged, "ledger flag was reported intact while the restore had failed");
    }

};

QTEST_MAIN(ControllerSessionsTest)
#include "native-controller-sessions-test.moc"
