#pragma once

#include "api-client.h"
#include "domain.h"
#include "session-vault.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QVariantMap>

namespace workspace {

class WorkspaceSessions;

class Session final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool otpRequired READ otpRequired NOTIFY otpChallengeChanged)
    Q_PROPERTY(bool otpRejected READ otpRejected NOTIFY otpChallengeChanged)
    // Issue #836: a transient renewal failure during a saved-account resume
    // keeps the cache-first shell instead of dropping to sign-in; the flag
    // exposes the degraded state and gates the manual retry.
    Q_PROPERTY(bool renewalUnavailable READ renewalUnavailable NOTIFY renewalUnavailableChanged)
public:
    using RequestExecutor = std::function<void(const QByteArray &, const QString &,
        const QJsonValue &, const QUrlQuery &, ApiClient::Callback, bool,
        const QMap<QByteArray, QByteArray> &)>;
    explicit Session(ApiClient *api, QObject *parent = nullptr, RequestExecutor executor = {});
    void setVault(SessionVault *vault);
    QVector<SavedAccount> savedAccounts() const;
    // The saved identity backing the live session, empty while anonymous.
    QString currentSavedAccountId() const { return m_savedAccountId; }
    // #1071 (docs/NATIVE_DESKTOP_REAUTH_ON_EXPIRY.md): ledger seam forwarding
    // to the vault's mark used when an expiry declares reauthorization
    // required. Empty error on success; a vault-less session reports the same
    // "no longer available" error the vault answers for unknown rows.
    QString markSavedAccountReauthRequired(const QString &id) const
    {
        return m_vault ? m_vault->markReauthRequired(id)
                       : tr("The saved account is no longer available.");
    }
    // #1071 design section 4: forward the vault's restore through the same
    // seam family as the mark - clears the reauth-required flag and stamps a
    // fresh authorizedAtMs, touching no secret.
    QString restoreReauthorizedSavedAccount(const QString &id) const
    {
        return m_vault ? m_vault->restoreReauthorizedSession(id)
                       : tr("The saved account is no longer available.");
    }
    // True when the ledger row `id` describes exactly this live session's
    // verified identity (server + project + user), used to resolve a reauth
    // target against the owner a credential login just verified.
    bool savedAccountIdMatchesVerifiedOwner(const QString &id) const
    {
        if (!m_vault || id.isEmpty()) return false;
        for (const auto &row : m_vault->accounts())
            if (row.id == id)
                return row.user == m_user && row.project == m_project
                    && row.server == m_api->server();
        return false;
    }
    // #1071 design section 2: with the toggle on, token expiry on this session
    // routes through reauthorizationRequired (the ledger mark path) instead of
    // dropping the session with an error. The controller turns it on for a
    // live session backed by a remembered row; with it off the legacy fail()
    // path stays byte-identical (public sessions, window fixtures).
    void setReauthOnExpiry(bool on) { m_reauthOnExpiry = on; }
    bool reauthOnExpiry() const { return m_reauthOnExpiry; }
    // Test seam (#1071): runs the token-expiry decision exactly as the expiry
    // timer does (marking the token as spent first), so both toggle branches
    // pin without racing wall-clock refresh backoffs.
    void expireAccessTokenForTest()
    {
        if (m_accessExpiresAt > 0)
            m_accessExpiresAt = m_clock.elapsed() - 1;
        handleTokenExpired();
    }
    // The verified login of the live session, empty before sign-in.
    QString loginName() const { return m_login; }
    // Drops the live in-memory session like sign-out but keeps the saved
    // identity and its secure-store entry: the reference switcher retains
    // remembered sessions when the active one changes or the sign-in route
    // reopens for "Add server".
    void detach();
    void resumeSavedAccount(const QString &id);
    bool hasWorkspaceManager() const { return bool(m_resumeWorkspace); }
    void abandonStartupResume();
    void resumeCurrentAccount();
    // Removing a saved identity is asynchronous. The optional completion is
    // invoked with the secure-store error (empty on success) once the vault
    // answers, independent of any newer session attempt, so callers can wait
    // for the removal result before they start the next session.
    void forgetSavedAccount(const QString &id, std::function<void(QString error)> done = {});
    void login(const QUrl &server, const QString &login, const QString &password,
               const QString &otp = {});
    bool otpRequired() const { return !m_otpBody.isEmpty(); }
    bool otpRejected() const { return m_otpRejected; }
    quint64 otpRevision() const { return m_attempt; }
    Q_INVOKABLE void submitOtp(const QString &otp);
    void cancelOtp();
    // Public organization discovery for the login wizard (no bearer auth). The
    // callback receives the parsed realm fields or a user-facing failure note.
    void fetchOrganizationSettings(const QUrl &origin,
        std::function<void(bool ok, QVariantMap settings, QString error)> done);
    void selectProject(const QString &uuid);
    void requestRefresh();
    // Signs out the live identity and removes its saved credential. The
    // optional completion receives the secure-store error (empty on success)
    // regardless of any session attempt advanced afterwards.
    void logout(std::function<void(QString error)> done = {});
    QString project() const { return m_project; }
    QString user() const { return m_user; }
    bool ready() const { return m_ready; }
    // Issue #836: transient renewal failure on a saved-account resume; see
    // the renewalUnavailable property.
    bool renewalUnavailable() const { return m_renewalUnavailable; }
    // Remaining access-credential lifetime in ms, -1 when nothing is verified
    // (issue #50 diagnostics session-remaining sub-line; same monotonic clock
    // as the refresh guard in session.cpp).
    qint64 accessRemainingMs() const;
    const QVector<Project> &projects() const { return m_projects; }
    // #1072: distinguishes a completed (possibly empty) project discovery
    // from a pending one, so the reauth card can settle its outcome.
    bool projectsFetched() const { return m_projectsFetched; }
    bool canConfigureSummaryService() const { return m_ready && m_summaryServiceAllowed; }
    // Issue #635 split of the combined flag: the gates and endpoints tabs of the
    // topic-summary settings dialog are gated by two distinct capabilities
    // (workspace_ui entities/messenger/messenger-topic-summary-permissions.lib.ts).
    bool canManageSummaryGates() const { return m_ready && m_summaryGatesAllowed; }
    bool canManageSummaryEndpoints() const { return m_ready && m_summaryEndpointsAllowed; }
    // Issue #1180 (docs/NATIVE_DESKTOP_STICKER_ADMIN_HOST.md): the sticker
    // catalog admin launcher gate, mirroring the reference
    // workspace.sticker_catalog.manage IAM permission (sticker-admin.ui.tsx).
    bool canManageStickerCatalog() const { return m_ready && m_stickerCatalogManage; }
    QVariantMap publicProfile() const { return m_ready ? m_publicProfile : QVariantMap{}; }

signals:
    void otpChallengeChanged();
    void otpChallengeInvalidated();
    void projectsAvailable();
    void authenticated();
    // #1071: token expiry on a remembered-account session (reauthOnExpiry)
    // retires through the reauth ledger; the controller wires this to
    // requireCurrentSessionReauthorization.
    void reauthorizationRequired();
    // Issue #789: a saved account's identity (server/project/user) is fully
    // resolved from the vault without any network round; the cache may start
    // painting from it while the refresh chain is still in flight.
    void startupIdentityResolved();
    void signedOut();
    void error(const QString &message);
    void busyChanged(bool busy);
    void savedAccountsChanged();
    // Issue #836: the degraded-renewal flag changed.
    void renewalUnavailableChanged();

private:
    friend class WorkspaceSessions;
    void assumeRenewalFrom(Session &source);
    void presentLocalIdentity(Session &source);
    void present(Session &source);
    void copyVerifiedIdentity(const Session &source);
    void invalidateOtpContext();
    void requestLoginToken(const QJsonObject &body, const QString &otp);
    bool acceptToken(const ApiResult &result, qint64 requestStarted, bool sameOwnerRenewal = false);
    void discoverProjects();
    void failProjectDiscovery(const QString &message);
    void refreshProject();
    void fail(const QString &message);
    void handleTokenExpired();
    void clearMemory();
    void rememberVerifiedSession();
    void invalidateSavedAccount();
    void request(const QByteArray &method, const QString &path, const QJsonValue &body,
                 const QUrlQuery &query, ApiClient::Callback callback, bool isPublic = false,
                 const QMap<QByteArray, QByteArray> &headers = {});

    ApiClient *m_api;
    RequestExecutor m_request;
    QPointer<SessionVault> m_vault;
    QMetaObject::Connection m_vaultConnection;
    std::function<void(const QString &)> m_resumeWorkspace;
    QPointer<Session> m_renewalSource;
    QString m_savedAccountId;
    QString m_login;
    QVariantMap m_publicProfile;
    bool m_summaryServiceAllowed = false;
    bool m_summaryGatesAllowed = false;
    bool m_summaryEndpointsAllowed = false;
    bool m_stickerCatalogManage = false;
    QElapsedTimer m_clock;
    QTimer m_refreshTimer;
    QTimer m_expiryTimer;
    QJsonObject m_otpBody; // transient, only while a login challenge is active
    QUrl m_otpServer;
    quint64 m_otpGeneration = 0;
    bool m_otpRejected = false;
    bool m_otpInFlight = false;
    QByteArray m_refreshToken;
    QVector<Project> m_projects;
    bool m_projectsFetched = false;
    QString m_project;
    QString m_user;
    quint64 m_attempt = 0;
    qint64 m_accessExpiresAt = 0;
    unsigned int m_refreshFailures = 0;
    bool m_refreshInFlight = false;
    bool m_ready = false;
    bool m_renewalUnavailable = false;
    bool m_reauthOnExpiry = false;
    bool m_selectRememberedAccount = true;
};

}
