#include "session.h"
#include "gui-phase-trace.h"

#include <QJsonArray>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <climits>
#include <utility>

namespace workspace {

static const QString tokenPath = "/api/core/v1/iam/clients/default/actions/get_token/invoke";

static QVariantMap publicIdentityProfile(const QJsonObject &userInfo, const QString &uuid,
                                         const QString &login)
{
    // Copy only Core's public user fields, never the complete introspection or
    // credential envelope. Keep Unicode names intact; the view elides them.
    const auto text = [&userInfo](const QString &key) {
        return userInfo.value(key).toString().trimmed();
    };
    const auto first = text("first_name");
    const auto last = text("last_name");
    const auto email = text("email");
    auto username = text("username");
    if (username.isEmpty()) username = text("name"); // Deprecated Core alias.
    if (username.isEmpty()) username = login.trimmed();
    auto displayName = (first + ' ' + last).trimmed();
    if (displayName.isEmpty()) displayName = username;
    if (displayName.isEmpty()) displayName = email;
    if (displayName.isEmpty()) displayName = uuid;
    return {{"uuid", uuid}, {"displayName", displayName}, {"username", username},
            {"firstName", first}, {"lastName", last}, {"email", email}};
}

Session::Session(ApiClient *api, QObject *parent, RequestExecutor executor)
    : QObject(parent), m_api(api), m_request(std::move(executor))
{
    if (!m_request) {
        m_request = [api](const QByteArray &method, const QString &path, const QJsonValue &body,
                          const QUrlQuery &query, ApiClient::Callback callback, bool isPublic,
                          const QMap<QByteArray, QByteArray> &headers) {
            api->request(method, path, body, query, std::move(callback), isPublic, headers);
        };
    }
    m_clock.start();
    connect(api, &ApiClient::sessionChanged, this, [this](quint64 generation) {
        if ((!m_otpBody.isEmpty() || m_otpInFlight)
            && (generation != m_otpGeneration || m_api->server() != m_otpServer))
            invalidateOtpContext();
    });
    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setTimerType(Qt::PreciseTimer);
    m_expiryTimer.setSingleShot(true);
    m_expiryTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_refreshTimer, &QTimer::timeout, this, &Session::refreshProject);
    connect(&m_expiryTimer, &QTimer::timeout, this, &Session::handleTokenExpired);
}

void Session::handleTokenExpired()
{
    if (m_accessExpiresAt <= 0 || m_clock.elapsed() < m_accessExpiresAt)
        return;
    // #1071 section 2: a remembered-account session marks the ledger through
    // the reauth path (the controller wires the signal to the same handler as
    // the idle guard); with the toggle off the legacy sign-out error stays
    // byte-identical (public sessions, window fixtures).
    if (m_reauthOnExpiry) {
        emit reauthorizationRequired();
        return;
    }
    fail(tr("Your session has expired. Sign in again."));
}

void Session::setVault(SessionVault *vault)
{
    if (m_vault == vault) return;
    disconnect(m_vaultConnection);
    m_vault = vault;
    m_savedAccountId.clear();
    if (vault)
        m_vaultConnection = connect(vault, &SessionVault::accountsChanged,
                                    this, &Session::savedAccountsChanged);
    emit savedAccountsChanged();
}

QVector<SavedAccount> Session::savedAccounts() const
{
    return m_vault ? m_vault->accounts() : QVector<SavedAccount>{};
}

void Session::resumeCurrentAccount()
{
    // Startup is the only automatic choice. A manual login, account selection
    // or sign-out has already advanced the attempt and must win the race.
    if (!m_vault || m_attempt != 0) return;
    const auto id = m_vault->currentAccountId();
    if (!id.isEmpty()) resumeSavedAccount(id);
}

void Session::resumeSavedAccount(const QString &id)
{
    if (m_resumeWorkspace) {
        m_resumeWorkspace(id);
        return;
    }
    clearMemory();
    if (!m_vault) {
        emit error(tr("Saved sessions are unavailable."));
        return;
    }
    // Bind sign-out to this identity even while its secure-store read is pending.
    m_savedAccountId = id;
    emit busyChanged(true);
    const auto attempt = m_attempt;
    const QPointer<Session> guard(this);
    m_vault->load(id, [guard, attempt, id](SavedAccount account, QByteArray token, QString error) {
        GuiPhaseSpan guiPhaseSpan("startup.saved-session-restore");
        if (!guard || attempt != guard->m_attempt) return;
        if (!error.isEmpty()) {
            guard->fail(error);
            return;
        }
        QString serverError;
        if (account.id != id || id != SessionVault::accountId(account.server, account.project, account.user)
            || !guard->m_api->setServer(account.server, &serverError)) {
            guard->fail(tr("The saved account identity is invalid."));
            return;
        }
        guard->m_project = account.project;
        guard->m_user = account.user;
        guard->m_login = account.login;
        guard->m_projects = {{account.project, account.projectName}};
        guard->m_projectsFetched = true;
        guard->m_refreshToken = token;
        // Issue #789: the identity is verified-local here; announce it before
        // the token/introspect chain so the controller can paint from cache.
        emit guard->startupIdentityResolved();
        guard->refreshProject();
    });
}

void Session::copyVerifiedIdentity(const Session &source)
{
    m_savedAccountId = source.m_savedAccountId;
    m_login = source.m_login;
    m_publicProfile = source.m_publicProfile;
    m_summaryServiceAllowed = source.m_summaryServiceAllowed;
    m_summaryGatesAllowed = source.m_summaryGatesAllowed;
    m_summaryEndpointsAllowed = source.m_summaryEndpointsAllowed;
    m_stickerCatalogManage = source.m_stickerCatalogManage;
    m_projects = source.m_projects;
    m_projectsFetched = source.m_projectsFetched;
    m_project = source.m_project;
    m_user = source.m_user;
}

void Session::assumeRenewalFrom(Session &source)
{
    Q_ASSERT(source.ready() && !source.m_refreshInFlight && !source.m_renewalSource);
    clearMemory();
    m_api->setServer(source.m_api->server());
    copyVerifiedIdentity(source);
    const auto expiry = source.accessRemainingMs();
    const auto refresh = source.m_refreshTimer.remainingTime();
    source.m_refreshTimer.stop();
    source.m_expiryTimer.stop();
    m_refreshToken = std::exchange(source.m_refreshToken, QByteArray{});
    source.m_renewalSource = this;
    m_accessExpiresAt = m_clock.elapsed() + qMax<qint64>(0, expiry);
    m_expiryTimer.start(int(std::clamp(expiry, qint64(0), qint64(INT_MAX))));
    m_refreshTimer.start(qMax(0, refresh));
    m_api->setAccessToken(source.m_api->m_accessToken);
    m_ready = true;
    emit authenticated();
}

void Session::presentLocalIdentity(Session &source)
{
    Q_ASSERT(!source.m_savedAccountId.isEmpty());
    clearMemory();
    m_api->setServer(source.m_api->server());
    copyVerifiedIdentity(source);
    m_renewalSource = &source;
    // #1135 companion: a source that was already retired when the shell
    // presents it (its credential gone with the retirement) can neither
    // present nor degrade - raise no wait for a verdict that cannot arrive.
    emit busyChanged(!source.m_renewalUnavailable && !source.m_refreshToken.isEmpty());
    emit startupIdentityResolved();
}

void Session::present(Session &source)
{
    Q_ASSERT(source.ready() && !source.m_renewalSource);
    const bool sameSource = m_renewalSource == &source;
    const bool sameOwner = sameSource && m_ready;
    if (!sameSource) {
        clearMemory();
        m_api->setServer(source.m_api->server());
        m_renewalSource = &source;
    }
    copyVerifiedIdentity(source);
    m_api->setAccessToken(source.m_api->m_accessToken, sameOwner);
    m_ready = true;
    const auto unavailable = std::exchange(m_renewalUnavailable, false);
    if (unavailable) emit renewalUnavailableChanged();
    if (!sameOwner) emit busyChanged(false);
    emit authenticated();
}

void Session::abandonStartupResume()
{
    // Issue #886: leaving a degraded saved-account resume (Add server / choose
    // another account escape) drops the prepared attempt: the seeded project,
    // the held credential context and the degraded flag must not survive into
    // a fresh sign-in flow. Only the degraded state may be abandoned this way.
    if (!m_renewalUnavailable) return;
    clearMemory();
}

void Session::forgetSavedAccount(const QString &id, std::function<void(QString error)> done)
{
    if (!m_vault) {
        const auto message = tr("Saved sessions are unavailable.");
        if (done) done(message);
        else emit error(message);
        return;
    }
    if (id == m_savedAccountId) {
        // Signing out the live identity also removes its credential; route
        // through logout so one removal answers exactly once.
        logout(std::move(done));
        return;
    }
    const QPointer<Session> guard(this);
    m_vault->forget(id, [guard, done = std::move(done)](QString error) {
        if (!guard) return;
        if (done) { done(error); return; }
        if (!error.isEmpty())
            emit guard->error(tr("The saved credential could not be removed. %1").arg(error));
    });
}

void Session::request(const QByteArray &method, const QString &path, const QJsonValue &body,
                      const QUrlQuery &query, ApiClient::Callback callback, bool isPublic,
                      const QMap<QByteArray, QByteArray> &headers)
{
    const QPointer<Session> guard(this);
    m_request(method, path, body, query, [guard, callback = std::move(callback)](const ApiResult &result) {
        if (guard) callback(result);
    }, isPublic, headers);
}

void Session::clearMemory()
{
    ++m_attempt;
    m_renewalSource = nullptr;
    m_otpBody = {};
    m_otpServer = QUrl{};
    m_otpRejected = m_otpInFlight = false;
    m_refreshTimer.stop();
    m_expiryTimer.stop();
    m_accessExpiresAt = 0;
    m_reauthOnExpiry = false;
    m_refreshFailures = 0;
    m_refreshInFlight = false;
    m_ready = false;
    // Issue #836: the degraded-renewal flag belongs to the cleared session.
    const bool hadRenewalFlag = m_renewalUnavailable;
    m_renewalUnavailable = false;
    m_refreshToken.fill('\0');
    m_refreshToken.clear();
    m_savedAccountId.clear();
    m_login.clear();
    m_publicProfile.clear();
    m_summaryServiceAllowed = false;
    m_summaryGatesAllowed = false;
    m_summaryEndpointsAllowed = false;
    m_stickerCatalogManage = false;
    m_project.clear();
    m_user.clear();
    m_projects.clear();
    m_projectsFetched = false;
    m_api->clearSession();
    emit busyChanged(false);
    if (hadRenewalFlag)
        emit renewalUnavailableChanged();
    emit signedOut();
}

void Session::logout(std::function<void(QString error)> done)
{
    const auto id = m_savedAccountId;
    const auto vault = m_vault;
    clearMemory();
    if (!vault || id.isEmpty()) {
        if (done) done({});
        return;
    }
    const QPointer<Session> guard(this);
    vault->forget(id, [guard, done = std::move(done)](QString error) mutable {
        if (!guard) return;
        // The removal belongs to this sign-out, not to whatever session
        // attempt follows: a successor resume must never suppress it, so no
        // attempt guard sits in front of the report or the completion.
        if (done) { done(error); return; }
        if (!error.isEmpty())
            emit guard->error(tr("Signed out, but the saved credential could not be removed. %1").arg(error));
    });
}

void Session::detach()
{
    // The switcher keeps every remembered identity: only the live in-memory
    // credentials go away, and the signedOut signal drives the controller's
    // normal teardown/reset just like sign-out would.
    clearMemory();
}

void Session::fail(const QString &message)
{
    clearMemory();
    emit error(message);
}

void Session::rememberVerifiedSession()
{
    if (!m_vault || !m_ready || m_refreshToken.isEmpty()) return;
    QString projectName;
    for (const auto &project : m_projects)
        if (project.uuid == m_project) { projectName = project.name; break; }
    SavedAccount account{{}, m_api->server(), m_project, m_user, m_login, projectName};
    account.id = SessionVault::accountId(account.server, account.project, account.user);
    // HTTP is limited to the existing transport test seam and is never persisted.
    if (account.id.isEmpty()) return;
    m_savedAccountId = account.id;
    const auto attempt = m_attempt;
    const QPointer<Session> guard(this);
    m_vault->save(account, m_refreshToken, [guard, attempt, id = account.id](QString error) {
        if (!guard || attempt != guard->m_attempt || id != guard->m_savedAccountId) return;
        // A late save of another account may keep that account available, but
        // only this still-current, verified session selects the startup identity.
        if (error.isEmpty() && guard->m_vault && guard->m_selectRememberedAccount)
            error = guard->m_vault->setCurrentAccountId(id);
        if (!error.isEmpty())
            emit guard->error(tr("Signed in, but this session could not be remembered. %1").arg(error));
    });
}

void Session::invalidateSavedAccount()
{
    if (m_vault && !m_savedAccountId.isEmpty()) m_vault->forget(m_savedAccountId);
    m_savedAccountId.clear();
}

void Session::login(const QUrl &server, const QString &login, const QString &password,
                    const QString &otp)
{
    clearMemory();
    QString serverError;
    if (!m_api->setServer(server, &serverError)) {
        emit error(serverError);
        return;
    }
    m_login = login.trimmed();
    if (login.trimmed().isEmpty() || password.isEmpty()
        || (!otp.isEmpty() && (otp.size() != 6 || !std::all_of(otp.begin(), otp.end(),
            [](QChar c) { return c >= u'0' && c <= u'9'; })))) {
        emit error(tr("Enter your username, password and, if required, a six-digit code."));
        return;
    }
    const QJsonObject body{{"grant_type", "login+password"}, {"login", login.trimmed()},
        {"password", password}, {"scope", "openid email profile"},
        {"ttl", 3600}, {"refresh_ttl", 172800}};
    requestLoginToken(body, otp);
}

void Session::submitOtp(const QString &otp)
{
    if (m_otpBody.isEmpty() || m_otpInFlight || otp.size() != 6
        || !std::all_of(otp.begin(), otp.end(), [](QChar c) { return c >= u'0' && c <= u'9'; }))
        return;
    if (m_api->generation() != m_otpGeneration || m_api->server() != m_otpServer) {
        invalidateOtpContext();
        return;
    }
    ++m_attempt;
    requestLoginToken(m_otpBody, otp);
}

void Session::cancelOtp()
{
    if (m_otpInFlight || m_otpBody.isEmpty()) return;
    ++m_attempt;
    m_otpBody = {};
    m_otpServer = QUrl{};
    m_otpRejected = false;
    emit otpChallengeChanged();
}

void Session::invalidateOtpContext()
{
    if (m_otpBody.isEmpty() && !m_otpInFlight) return;
    const auto attempt = ++m_attempt;
    m_otpBody = {};
    m_otpServer = QUrl{};
    m_otpRejected = m_otpInFlight = false;
    const QPointer<Session> guard(this);
    emit busyChanged(false);
    if (!guard || m_attempt != attempt) return;
    emit otpChallengeInvalidated();
}

void Session::requestLoginToken(const QJsonObject &body, const QString &otp)
{
    // Copy before emitting signals: a reentrant logout can clear m_otpBody.
    const QJsonObject requestBody = body;
    const auto attempt = m_attempt;
    const auto generation = m_api->generation();
    const auto server = m_api->server();
    m_otpGeneration = generation;
    m_otpServer = server;
    m_otpInFlight = true;
    const QPointer<Session> guard(this);
    emit busyChanged(true);
    if (!guard || attempt != m_attempt || generation != m_api->generation() || server != m_api->server())
        return;
    const auto requestStarted = m_clock.elapsed();
    QMap<QByteArray, QByteArray> headers;
    if (!otp.isEmpty())
        headers.insert("X-OTP", otp.toUtf8());
    request("POST", tokenPath, requestBody, {}, [this, attempt, generation, server, requestStarted, requestBody, otp](const ApiResult &result) {
        if (attempt != m_attempt)
            return;
        if (generation != m_api->generation() || server != m_api->server()) {
            invalidateOtpContext();
            return;
        }
        m_otpInFlight = false;
        const QPointer<Session> guard(this);
        if (!result.ok()) {
            if (result.status == 401) {
                m_otpBody = requestBody;
                m_otpRejected = !otp.isEmpty();
                emit busyChanged(false);
                if (!guard || attempt != m_attempt || generation != m_api->generation() || server != m_api->server()) return;
                emit otpChallengeChanged();
            } else if (!otp.isEmpty() && !m_otpBody.isEmpty()) {
                emit busyChanged(false);
                if (!guard || attempt != m_attempt || generation != m_api->generation() || server != m_api->server()) return;
                emit error(tr("Login failed"));
            } else {
                fail(tr("Sign-in failed. %1").arg(result.error));
            }
            return;
        }
        // Keep the challenge only through project discovery. Installing the
        // token advances the transport generation, so remove it temporarily
        // and rebind it after the token was accepted for the same attempt.
        const QJsonObject challenge = m_otpBody;
        m_otpBody = {};
        m_otpServer = QUrl{};
        m_otpRejected = false;
        if (acceptToken(result, requestStarted)) {
            if (!guard || attempt != m_attempt) return;
            // Installing this token advances the generation exactly once. A
            // reentrant transport change must not adopt the old challenge.
            if (server != m_api->server() || m_api->generation() != generation + 1) {
                m_refreshTimer.stop();
                m_expiryTimer.stop();
                m_accessExpiresAt = 0;
                m_refreshToken.fill('\0');
                m_refreshToken.clear();
                const auto currentGeneration = m_api->generation();
                emit busyChanged(false);
                if (guard && attempt == m_attempt && currentGeneration == m_api->generation())
                    emit otpChallengeInvalidated();
                return;
            }
            if (!challenge.isEmpty()) {
                m_otpBody = challenge;
                m_otpServer = server;
                m_otpGeneration = m_api->generation();
                m_otpInFlight = true;
            }
            discoverProjects();
        }
    }, true, headers);
}

// Reference normalizeLoginRegistrationUrl (login-registration-url.lib.ts at
// 61dacef7): keep the advertised value only when it parses and its protocol is
// exactly https:; empty, http, javascript and garbage collapse to null and the
// registration entry stays hidden (issue #61). The strict QUrl parse is
// deliberately fail-closed where the WHATWG parser recovers a missing
// authority ("https:/host", "https:///x"): the native client hides the block
// instead of opening a URL the server did not cleanly advertise. The kept
// value is the trimmed advertised string; see
// docs/NATIVE_DESKTOP_LOGIN_REGISTRATION.md.
QString normalizeLoginRegistrationUrl(const QString &value)
{
    const auto trimmed = value.trimmed();
    if (trimmed.isEmpty())
        return {};
    const QUrl url(trimmed, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty()
        || url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) != 0)
        return {};
    return trimmed;
}

void Session::fetchOrganizationSettings(const QUrl &origin,
    std::function<void(bool ok, QVariantMap settings, QString error)> done)
{
    QString serverError;
    if (!m_api->setServer(origin, &serverError)) {
        done(false, {}, serverError);
        return;
    }
    request("GET", QStringLiteral("/api/workspace/v1/messenger/server_settings"), {}, {},
        [done = std::move(done)](const ApiResult &result) {
        // The native login surface renders realm name, icon and registration
        // entry only, so a 2xx JSON object with any subset of these strings is
        // an acceptable discovery result (docs/NATIVE_DESKTOP_LOGIN.md).
        if (!result.ok() || !result.data.isObject()) {
            done(false, {}, tr("Could not load organization settings. Check the server address and try again."));
            return;
        }
        const auto json = result.data.toObject();
        QVariantMap settings;
        for (auto it = json.begin(); it != json.end(); ++it)
            if (it.key() == QLatin1String("realm_name") || it.key() == QLatin1String("realm_icon")
                || it.key() == QLatin1String("registration_url")) {
                const auto value = it.value().isString() ? it.value().toString() : QString{};
                settings.insert(it.key(), it.key() == QLatin1String("registration_url")
                    ? normalizeLoginRegistrationUrl(value) : value);
            }
        done(true, settings, QString{});
    }, true);
}

bool Session::acceptToken(const ApiResult &result, qint64 requestStarted, bool sameOwnerRenewal)
{
    const auto json = result.data.toObject();
    const auto token = json.value("access_token").toString().toUtf8();
    const auto refresh = json.value("refresh_token").toString().toUtf8();
    const auto expires = json.value("expires_in");
    const int seconds = expires.isUndefined() ? 3600 : expires.toInt(0);
    // Count TTL from dispatch using a monotonic clock. Time spent waiting for
    // the token response must not extend the credential's actual lifetime.
    const auto expiresAt = requestStarted + qint64(std::min(seconds, 86400)) * 1000;
    const auto remaining = expiresAt - m_clock.elapsed();
    if (token.isEmpty() || (refresh.isEmpty() && m_refreshToken.isEmpty()) || seconds <= 0
        || (!expires.isUndefined() && (!expires.isDouble() || expires.toDouble() != seconds))
        || remaining <= 0) {
        fail(tr("The server returned an invalid token response."));
        return false;
    }
    if (!refresh.isEmpty())
        m_refreshToken = refresh;
    m_accessExpiresAt = expiresAt;
    m_refreshFailures = 0;
    m_api->setAccessToken(token, sameOwnerRenewal);
    m_expiryTimer.start(int(remaining));
    m_refreshTimer.start(int(std::max(qint64(1), remaining - std::min(qint64(60000), remaining / 4))));
    return true;
}

void Session::failProjectDiscovery(const QString &message)
{
    if (m_otpBody.isEmpty()) {
        fail(message);
        return;
    }
    // Discard the temporary token, but keep the owned OTP attempt so the
    // original form and code can be retried as in the reference client.
    const auto attempt = m_attempt;
    const auto server = m_otpServer;
    const auto generation = m_api->generation() + 1;
    m_otpGeneration = generation;
    m_otpInFlight = false;
    m_refreshTimer.stop();
    m_expiryTimer.stop();
    m_accessExpiresAt = 0;
    m_refreshToken.fill('\0');
    m_refreshToken.clear();
    const QPointer<Session> guard(this);
    m_api->clearSession();
    if (!guard || attempt != m_attempt || generation != m_api->generation() || server != m_api->server()) return;
    emit busyChanged(false);
    if (!guard || attempt != m_attempt || generation != m_api->generation() || server != m_api->server()) return;
    emit error(tr("Login failed"));
}

void Session::discoverProjects()
{
    const auto attempt = m_attempt;
    request("GET", "/api/core/v1/iam/projects/", {}, {},
        [this, attempt](const ApiResult &result) {
        if (attempt != m_attempt)
            return;
        if (!result.ok()) {
            failProjectDiscovery(tr("Could not load your projects. %1").arg(result.error));
            return;
        }
        auto collection = result.data;
        if (collection.isObject()) {
            for (const auto &key : {"items", "data", "results", "objects"}) {
                if (collection.toObject().value(key).isArray()) {
                    collection = collection.toObject().value(key);
                    break;
                }
            }
        }
        if (!collection.isArray()) {
            failProjectDiscovery(tr("The server returned an invalid project list."));
            return;
        }
        QSet<QString> seen;
        for (const auto &value : collection.toArray()) {
            const auto json = value.toObject();
            const auto id = json.value("uuid").toString().toLower();
            const auto name = json.value("name").toString();
            // Reference workspaceProjectFromIamDto: the option's organization
            // label is the trimmed organization.name; blank names stay unset.
            const auto organizationName =
                json.value("organization").toObject().value("name").toString().trimmed();
            if (isUuid(id) && !name.isEmpty() && !seen.contains(id)) {
                seen.insert(id);
                m_projects.append({id, name, organizationName});
            }
        }
        if (m_projects.isEmpty()) {
            // Issue #60 (reference lines 23-37 and test 581): an empty
            // accessible list is a settled result the wizard renders as the
            // blocking notice; only transport/parse failures fail the login.
            const bool hadChallenge = !m_otpBody.isEmpty();
            m_otpBody = {};
            m_otpServer = QUrl{};
            m_otpInFlight = false;
            const QPointer<Session> emptyGuard(this);
            if (hadChallenge) emit otpChallengeChanged();
            if (!emptyGuard || attempt != m_attempt) return;
            emit busyChanged(false);
            if (!emptyGuard || attempt != m_attempt) return;
            m_projectsFetched = true;
            emit projectsAvailable();
            return;
        }
        const bool hadChallenge = !m_otpBody.isEmpty();
        m_otpBody = {};
        m_otpServer = QUrl{};
        m_otpInFlight = false;
        const QPointer<Session> guard(this);
        if (hadChallenge) emit otpChallengeChanged();
        if (!guard || attempt != m_attempt) return;
        emit busyChanged(false);
        if (!guard || attempt != m_attempt) return;
        m_projectsFetched = true;
        emit projectsAvailable();
    });
}

void Session::selectProject(const QString &uuid)
{
    if (m_refreshToken.isEmpty() || std::none_of(m_projects.begin(), m_projects.end(),
            [&uuid](const Project &project) { return project.uuid == uuid; })) {
        emit error(tr("Select an accessible project from the list."));
        return;
    }
    m_project = uuid;
    m_savedAccountId.clear();
    m_publicProfile.clear();
    m_ready = false;
    m_refreshInFlight = false;
    m_refreshFailures = 0;
    ++m_attempt;
    refreshProject();
}

void Session::refreshProject()
{
    if (m_project.isEmpty() || m_refreshToken.isEmpty() || m_refreshInFlight)
        return;
    if (m_ready && m_clock.elapsed() >= m_accessExpiresAt) {
        // Same contract as the expiry timer (#1071 section 2): the toggle
        // decides between the reauth mark and the legacy expiry error.
        handleTokenExpired();
        return;
    }
    m_refreshTimer.stop();
    m_refreshInFlight = true;
    emit busyChanged(true);
    const auto attempt = m_attempt;
    const auto requestStarted = m_clock.elapsed();
    const QJsonObject body{{"grant_type", "refresh_token"},
        {"refresh_token", QString::fromUtf8(m_refreshToken)},
        {"scope", "openid email profile project:" + m_project}};
    request("POST", tokenPath, body, {}, [this, attempt, requestStarted](const ApiResult &result) {
        if (attempt != m_attempt)
            return;
        if (!result.ok()) {
            m_refreshInFlight = false;
            const auto remaining = m_accessExpiresAt - m_clock.elapsed();
            const bool transient = result.status == 0 || result.status == 408
                || result.status == 429 || result.status >= 500;
            if (m_ready && transient && remaining > 0) {
                const auto delay = std::min(qint64(30000), qint64(1000) << std::min(m_refreshFailures, 5U));
                ++m_refreshFailures;
                m_refreshTimer.start(int(std::min(delay, remaining)));
                emit busyChanged(false);
                emit error(tr("The connection was interrupted while renewing your session. Retrying shortly."));
                return;
            }
            // Issue #836: a temporary outage during a saved-account resume
            // must not drop the cache-first shell to the sign-in screen.
            // Only an invalid or mismatched identity may clear the session;
            // here the credential is kept for an explicit retry and the
            // degraded state is exposed through renewalUnavailable.
            if (!m_ready && transient && !m_savedAccountId.isEmpty()) {
                // Review finding (#836 round 1): the resume waits for a manual
                // retry, so no timer may keep the credential lifecycle alive -
                // a scheduled renewal or the expiry timer would drop the shell.
                m_refreshTimer.stop();
                m_expiryTimer.stop();
                m_accessExpiresAt = 0;
                if (!m_renewalUnavailable) {
                    m_renewalUnavailable = true;
                    emit renewalUnavailableChanged();
                }
                emit busyChanged(false);
                return;
            }
            const auto error = result.data.toObject().value("error").toString();
            if (result.status == 401 || result.status == 403 || error == "invalid_grant")
                invalidateSavedAccount();
            fail(tr("Your session could not be renewed. Sign in again."));
            return;
        }
        if (!acceptToken(result, requestStarted, m_ready))
            return;
        request("GET", "/api/core/v1/iam/clients/default/actions/introspect", {}, {},
            [this, attempt](const ApiResult &identity) {
            if (attempt != m_attempt)
                return;
            const auto json = identity.data.toObject();
            const auto user = json.value("user_info").toObject().value("uuid").toString().toLower();
            if (!identity.ok() || !isUuid(user)
                || json.value("project_id").toString().toLower() != m_project
                || (!m_user.isEmpty() && m_user != user)) {
                // Issue #836: the same transient rule as the token leg - a
                // temporary introspect outage during a saved-account resume
                // keeps the cache-first shell and allows an explicit retry.
                // Review findings (#836 round 1): only a NOT-ready resume may
                // degrade - a renewal that fails after the session was ready
                // keeps its pre-existing fail() contract; and the unverified
                // replacement token must not keep its timers running.
                const bool identityTransient = identity.status == 0 || identity.status == 408
                    || identity.status == 429 || identity.status >= 500;
                if (!m_ready && !identity.ok() && identityTransient && !m_savedAccountId.isEmpty()) {
                    m_refreshInFlight = false;
                    m_refreshTimer.stop();
                    m_expiryTimer.stop();
                    m_accessExpiresAt = 0;
                    if (!m_renewalUnavailable) {
                        m_renewalUnavailable = true;
                        emit renewalUnavailableChanged();
                    }
                    emit busyChanged(false);
                    return;
                }
                if (identity.ok() || identity.status == 401 || identity.status == 403)
                    invalidateSavedAccount();
                fail(tr("The server did not confirm the selected user and project."));
                return;
            }
            m_user = user;
            const auto permissions = json.value("permissions").toArray();
            m_summaryGatesAllowed =
                permissions.contains(QStringLiteral("workspace.topic_summary_settings.manage"));
            m_summaryEndpointsAllowed =
                permissions.contains(QStringLiteral("workspace.topic_summary_endpoint.manage"));
            m_summaryServiceAllowed = m_summaryGatesAllowed || m_summaryEndpointsAllowed;
            m_stickerCatalogManage =
                permissions.contains(QStringLiteral("workspace.sticker_catalog.manage"));
            m_publicProfile = publicIdentityProfile(json.value("user_info").toObject(), user, m_login);
            m_ready = true;
            m_refreshInFlight = false;
            // Issue #836: the renewal completed - leave the degraded state.
            if (m_renewalUnavailable) {
                m_renewalUnavailable = false;
                emit renewalUnavailableChanged();
            }
            rememberVerifiedSession();
            emit busyChanged(false);
            emit authenticated();
        });
    }, true);
}

void Session::requestRefresh()
{
    if (m_renewalSource) m_renewalSource->requestRefresh();
    else refreshProject();
}

qint64 Session::accessRemainingMs() const
{
    if (m_renewalSource) return m_renewalSource->accessRemainingMs();
    if (m_accessExpiresAt <= 0)
        return -1;
    const auto remaining = m_accessExpiresAt - m_clock.elapsed();
    return remaining > 0 ? remaining : -1;
}

}
