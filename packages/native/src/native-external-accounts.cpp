#include "native-external-accounts.h"
#include "domain.h"
#include "native_mail_presets_json.h"
#include "session.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace workspace
{
namespace
{
    const QString collection = QStringLiteral("/api/workspace/v1/messenger/external_accounts/");
    QByteArray revision(const QJsonObject& account)
    {
        const auto value = account.value("revision").toInteger(-1);
        return value < 0 ? QByteArray { } : '"' + QByteArray::number(value) + '"';
    }
}

NativeExternalAccounts::NativeExternalAccounts(ApiClient* api, Session* session, QObject* parent)
    : QObject(parent)
    , m_api(api)
    , m_session(session)
{
    // #1442: presets arrive through the compiled-in build channel
    // (WORKSPACE_NATIVE_MAIL_PRESETS_JSON, the reference VITE_MAIL_PRESETS
    // analogue); empty or malformed input leaves the list empty, which is the
    // reference custom-only fallback.
    m_mailPresets = parseMailPresets(QString::fromUtf8(WORKSPACE_NATIVE_MAIL_PRESETS_JSON));
    const auto invalidate = [this] {
        if (m_owner.isEmpty())
            return;
        reset();
        emit contextLost();
    };
    connect(api, &ApiClient::sessionChanged, this, invalidate);
    connect(session, &Session::signedOut, this, invalidate);
}

NativeExternalAccounts::~NativeExternalAccounts() { cancel(); }

QString NativeExternalAccounts::owner() const
{
    if (!m_session->ready() || !isUuid(m_session->project()) || !isUuid(m_session->user()))
        return { };
    return m_api->server().toString() + '/' + m_session->project() + '/' + m_session->user();
}

bool NativeExternalAccounts::current(quint64 ticket) const
{
    return ticket == m_ticket && !m_owner.isEmpty() && m_owner == owner()
        && m_generation == m_api->generation();
}

QVariantList NativeExternalAccounts::rows() const { return m_listOpen && current(m_ticket) ? m_rows : QVariantList { }; }

bool NativeExternalAccounts::listOpen() const
{
    return m_listOpen && current(m_ticket);
}

bool NativeExternalAccounts::hasZulip() const
{
    return m_listOpen && current(m_ticket)
        && std::any_of(m_rows.cbegin(), m_rows.cend(), [](const QVariant& row) {
            return row.toMap().value("provider") == "zulip";
        });
}

void NativeExternalAccounts::refreshIfOpen()
{
    if (!m_listOpen || !current(m_ticket))
        return;
    if (!m_rows.isEmpty()) {
        // #1257 FIX R3: the groupware-add completion flow (the only caller)
        // polls the loading flag to know the refresh reply landed. The plain
        // in-place open() keeps m_loading false by design, so that poll
        // returned immediately and the caller observed a stale catalog under
        // co-run scheduling (groupware recover row: the open list already
        // carries the read-back row, so rows() != 0 here). Swap in place AND
        // flag the load: rows stay visible (no reset), loading announces the
        // in-flight reply to completion pollers.
        cancel(true);
        m_pendingRows.clear();
        m_seenRows.clear();
        m_markers.clear();
        // Same write-flag retirement contract as the in-place branch in
        // open(): a settling write may arm this refresh with busy still set.
        m_busy = false;
        m_saveFailed = false;
        m_attemptId.clear();
        m_attemptServer.clear();
        m_attemptEmail.clear();
        const bool hadFailure = m_loadFailed;
        m_loadFailed = false;
        m_loading = true;
        emit changed();
        page(m_ticket);
        return;
    }
    open();
}

void NativeExternalAccounts::cancel(bool reconcileConnectAbort)
{
    ++m_ticket;
    const auto request = std::exchange(m_request, { });
    if (request.isValid())
        m_api->cancelRequest(request);
    // #1569 round 2 (coderabbit architecture finding): a same-owner catalog
    // refresh (realtime reconnect) lands here while a connect POST is still
    // tracked; cancelRequest drops that reply, so the attempt must get its
    // terminal verdict at the drop point - otherwise the connect dialog stays
    // pending (closePolicy NoAutoClose) forever for an outcome the store has
    // already abandoned.
    abortConnectAttempt(reconcileConnectAbort);
}

void NativeExternalAccounts::abortConnectAttempt(bool reconcilable)
{
    if (!m_connectInFlight)
        return;
    m_connectInFlight = false;
    m_request = { };
    m_busy = false;
    // #1569 round 4 (exordy finding 4904093260): a refresh-driven drop is not
    // a proven decline - the server may commit the mailbox after the client
    // aborts the POST, and a plain "failed" then tells the user to retry a
    // submission that succeeded (duplicate mailbox). The re-fetching cancel
    // paths mark the abort reconcilable: the verdict defers to the catalog
    // settle that always follows (settleConnectReconciliation), which reports
    // "created" when the committed row landed. reset() closes the store with a
    // pending reconcile, so no drop can stay permanently unresolved.
    // #1569 round 6: the reconcile flag is set BEFORE the announce so the
    // connectVerificationPending binding the dialog gates its retry affordance
    // on never reads a stale false through this changed().
    if (reconcilable && !m_connectDispatchEmail.isEmpty()) {
        // #1569 round 15 (exordy finding 4910443038): push THIS attempt onto
        // the ledger - every interrupted attempt is tracked separately with
        // its own dispatch-time snapshot and retires only on its own
        // evidence in settleConnectReconciliation.
        m_connectLedger.append(PendingConnectAttempt {
            m_connectDispatchEmail, m_connectDispatchPreexisting });
        emit changed();
        return;
    }
    // #1569 round 10 (exordy finding 4909632156): reaching this line means a
    // dispatched POST was dropped without the server EVER ANSWERING (the
    // answered path runs in the callback) - the same unobservable outcome the
    // reconcilable drop defers. The direct-close path (reset -> cancel(false),
    // e.g. the folders disappearing mid-connect) used to verdict "failed"
    // here, telling the still-open dialog to "check the settings and try
    // again" for a write that may still commit server-side. No answer was
    // observed, so the honest verdict is the non-advisory "unresolved"
    // (round 9); "failed" stays reserved for DECLINES the client observed.
    emit changed();
    emit mailboxConnectFinished(QStringLiteral("unresolved"));
}

void NativeExternalAccounts::settleConnectReconciliation(bool finalEvidence)
{
    if (m_connectLedger.isEmpty())
        return;
    // #1569 round 5 (exordy finding 4904223534): correlate the settle with
    // THIS operation, not only its address. A row whose id was already in the
    // catalog when the attempt's POST was dispatched proves nothing about it -
    // resubmitting an existing address with different settings that got
    // rejected must not close the dialog as saved. Only a row the attempt
    // could have created (id absent from its dispatch snapshot) retires it.
    // #1569 round 15 (exordy finding 4910443038): each ledger entry retires
    // on ITS OWN evidence - a candidate row is matched to at most one attempt
    // (oldest first), so one observed late commit can never clear the
    // tracking of a second interrupted same-address POST that may still
    // commit afterwards. Round 13's accounted ids stay excluded: a row echoed
    // by an ANSWERED resubmission belongs to that dispatch, not to any
    // carried attempt.
    QStringList consumed = m_connectAccountedIds;
    QVector<PendingConnectAttempt> unproven;
    for (const auto& attempt : std::as_const(m_connectLedger)) {
        QString witness;
        for (const auto& value : std::as_const(m_rows)) {
            const auto row = value.toMap();
            if (row.value("provider").toString() != QLatin1String("imap_smtp")
                || row.value("email").toString().compare(
                       attempt.email, Qt::CaseInsensitive) != 0)
                continue;
            const auto id = row.value("id").toString();
            if (!attempt.preexisting.contains(id) && !consumed.contains(id)) {
                witness = id;
                break;
            }
        }
        if (witness.isEmpty())
            unproven.append(attempt);
        else
            consumed.append(witness);
    }
    const bool retiredAny = unproven.size() < m_connectLedger.size();
    m_connectLedger = unproven;
    // #1569 round 8 (exordy residual claim 4904093260 on 72060b6c): a catalog
    // read can COMPLETE before the interrupted POST commits on the server, so
    // a successful read that lists no row is still NOT proof of non-commit -
    // verdicting "failed" there invites the duplicate submission the ledger
    // exists to prevent. Absence settles nothing: unproven attempts stay
    // pending (the dialog keeps its round-6 recheck affordance) until later
    // reads list witness rows, or the store itself retires the remainder -
    // reset() passes finalEvidence=true, and only THAT terminal point issues a
    // verdict for a still-unproven attempt.
    // #1569 round 9 (exordy finding 4909444394): "failed" is an ADVISORY
    // verdict - the dialog answers it with "check the settings and try
    // again". That advice is only honest for a DECLINE the client actually
    // observed; a retired attempt whose POST was aborted without an answer is
    // an UNKNOWN outcome (the commit may still land), so the retirement
    // reports "unresolved": the dialog states the outcome could not be
    // confirmed and offers no retry.
    if (!m_connectLedger.isEmpty() && !finalEvidence) {
        // Round 15 partial proof: some attempts retired on their own rows,
        // at least one interrupted attempt remains unknown - the unresolved
        // notice and the recheck affordance must stay, and no verdict advice
        // is honest while the outcome is still unknown.
        // #1569 round 16 (exordy finding 4911124396): persist the witness ids
        // THIS settle consumed. They were local to one call, so a repeated
        // catalog read re-matched the same late-commit row to the next
        // remaining attempt and one observed commit retired two interrupted
        // POSTs. A consumed witness stays accounted until the ledger retires
        // (the full-settle and reset paths clear it together with the ledger).
        if (retiredAny) {
            m_connectAccountedIds = consumed;
            emit changed();
        }
        return;
    }
    const bool allProven = m_connectLedger.isEmpty();
    m_connectLedger.clear();
    m_connectAccountedIds.clear();
    // #1569 round 6: announce the retired pending flag before the verdict so
    // the dialog's retry affordance can never linger one event behind.
    emit changed();
    emit mailboxConnectFinished(allProven ? QStringLiteral("created")
                                          : QStringLiteral("unresolved"));
}

void NativeExternalAccounts::retryCatalogVerification()
{
    // #1569 round 6 (exordy medium): the connect dialog's catalog-retry
    // action. With a verdict pending, re-run the catalog read NOW - open()
    // preserves the reconcile across this same-owner reload and its
    // completion settles the verdict from real evidence ("created" when the
    // row landed; round 8 - absence keeps it pending, a read can complete
    // before the server commits, so the recheck stays offered). Without a
    // pending reconcile the action is a no-op: the button disappears with the
    // verdict, so no stray catalog traffic is possible.
    if (m_connectLedger.isEmpty())
        return;
    open();
}

void NativeExternalAccounts::close()
{
    m_listOpen = false;
    if (m_writeSent && current(m_ticket)) {
        m_refreshAfterWrite = true;
        emit changed();
        return;
    }
    reset();
}

void NativeExternalAccounts::reset(bool preserveReconcile, bool reconcileConnectAbort)
{
    cancel(reconcileConnectAbort);
    // #1569 round 4 (exordy finding 4904093260) backstop: a pending reconcile
    // must never survive the store closing - the dialog would stay pending
    // forever (the exact wedge the round-2 drop-point verdict prevented). The
    // rows still held settle it on the last-known evidence; absent row -> failed.
    // Round 6 narrows this to true closes: a same-owner reload passes
    // preserveReconcile and lets its OWN read deliver the verdict. Round 8:
    // this is the FINAL retirement - no later read can prove a commit here,
    // so only this path issues a verdict for an unproven attempt. Round 9:
    // that verdict is "unresolved" (unknown outcome, no retry advice), never
    // the advisory "failed".
    if (!preserveReconcile)
        settleConnectReconciliation(true);
    m_listOpen = false;
    m_owner.clear();
    if (!preserveReconcile) {
        m_connectLedger.clear();
        m_connectAccountedIds.clear();
        m_connectDispatchEmail.clear();
        m_connectDispatchPreexisting.clear();
    }
    m_attemptId.clear();
    m_attemptServer.clear();
    m_attemptEmail.clear();
    m_rows.clear();
    m_pendingRows.clear();
    m_seenRows.clear();
    m_markers.clear();
    m_busy = m_loading = m_saveFailed = m_loadFailed = false;
    m_writeSent = m_refreshAfterWrite = false;
    emit changed();
}

void NativeExternalAccounts::open()
{
    if (m_writeSent && current(m_ticket)) {
        m_listOpen = true;
        m_refreshAfterWrite = true;
        m_loading = true;
        emit changed();
        return;
    }
    if (m_listOpen && current(m_ticket) && !m_rows.isEmpty()) {
        // #1257 FIX R2: a refresh of the already-open, non-empty list must
        // not blank the visible rows. The full reset() path cleared m_rows
        // for the whole in-flight window of the refetch, so every immediate
        // rows() read between a write ACK and the refresh reply observed an
        // empty catalog (residual solo flake of
        // mailboxConnectAndRemoveUseWorkspaceScope at the disable-phase
        // assert). The reference catalog keeps its rows visible and swaps
        // them only when the reply lands, so the refresh re-pages in place:
        // no clear, and m_loading stays false because a background swap
        // must not disable the UI that triggered it. An empty list has
        // nothing to preserve, so it keeps the loading-flagged reload that
        // the after-write flows (groupware add) poll for completion.
        cancel(true);
        m_pendingRows.clear();
        m_seenRows.clear();
        m_markers.clear();
        // A refresh requested by a settling write (finishWrite's
        // m_refreshAfterWrite path returns before clearing the write flags)
        // must still retire them here: the full-reset reload this branch
        // replaced used to clear busy/saveFailed/attempt state, so leaving
        // them set kept directory.busy true forever after an edit whose
        // cancel armed the refresh, disabling every write-gated control
        // (master's externalAccountEditRetains... case pinned exactly this).
        m_busy = false;
        m_saveFailed = false;
        m_attemptId.clear();
        m_attemptServer.clear();
        m_attemptEmail.clear();
        const bool hadFailure = m_loadFailed;
        m_loadFailed = false;
        if (hadFailure)
            emit changed();
        page(m_ticket);
        return;
    }
    // #1569 round 6 (coderabbit finding): a failed read clears the rows, so a
    // same-owner reload lands in this full-reload path. A reload is NOT a
    // store close: a pending reconcile survives it and the reload's own read
    // settles the verdict - settling against the cleared rows here would
    // report an unproven "failed" before the new reply could prove anything.
    // An owner change or dead ticket IS a context loss, and the round-4 close
    // backstop still settles there.
    // #1569 round 7 (exordy residual claim 4904093260): round 6 only covered a
    // reconcile that was ALREADY armed. An EMPTY catalog never takes the
    // in-place swap branch above, so this full-reload path is the NORMAL
    // reload for the connect rail - the rail row is offered exactly when no
    // mailbox is connected - and the old reset() -> cancel(false) dropped an
    // in-flight POST there SYNCHRONOUSLY, verdicting "failed" before the read
    // dispatched below could prove the server committed the mailbox (the
    // duplicate-mailbox hazard rounds 4-6 removed on every other path). The
    // reload owns the verdict: arm the reconcile at the drop point and preserve
    // it across this reset, exactly like the in-place branch's cancel(true).
    const bool reloadReconciles = (!m_connectLedger.isEmpty() || m_connectInFlight)
        && current(m_ticket) && !m_connectDispatchEmail.isEmpty();
    reset(reloadReconciles, reloadReconciles);
    m_listOpen = true;
    m_owner = owner();
    m_generation = m_api->generation();
    if (m_owner.isEmpty())
        return;
    const auto ticket = m_ticket;
    m_loading = true;
    emit changed();
    if (current(ticket))
        page(ticket);
}

QVariantMap NativeExternalAccounts::project(const QJsonObject& row) const
{
    const auto id = row.value("uuid").toString();
    const auto settings = row.value("settings").toObject();
    const auto provider = row.value("provider").toString(settings.value("kind").toString());
    const auto status = row.value("status").toString();
    if (!isUuid(id) || status.isEmpty()
        || (row.contains("project_id") && row.value("project_id") != m_session->project())
        || (row.contains("user_uuid") && row.value("user_uuid") != m_session->user())
        || (row.contains("owner_user_uuid") && row.value("owner_user_uuid") != m_session->user()))
        return { };
    if (provider == "imap_smtp" || provider == "caldav") {
        QString address = settings.value("email").toString();
        if (provider == "caldav") {
            const auto hostname = QUrl(settings.value("url").toString(), QUrl::StrictMode).host();
            const auto username = settings.value("username").toString();
            address = username.isEmpty() || hostname.isEmpty()
                ? username + hostname : username + QStringLiteral(" · ") + hostname;
        }
        const auto label = settings.value("label").toString();
        // #1224: the mail sidebar titles its connection status line with the
        // account's connection error (reference mail-sidebar.ui.tsx:256-264),
        // so imap_smtp rows carry safeError like zulip rows already do.
        // #1253: the compose From rows need the raw address next to the
        // label, so imap_smtp rows also carry email.
        return { { "id", id }, { "provider", provider }, { "displayName", label.isEmpty() ? address : label },
                { "email", provider == "imap_smtp" ? address : QString() },
                { "label", label }, { "status", status }, { "disabled", row.value("disabled").toBool() },
                { "safeError", row.value("safe_error").toString(row.value("error_description").toString()) } };
    }
    if (provider != "zulip")
        return { };
    return { { "id", id }, { "provider", provider }, { "server", settings.value("server_url").toString() },
        { "email", settings.value("email").toString() }, { "status", row.value("status").toString() },
        { "live", row.value("live_ready").toBool() },
        { "safeError", row.value("safe_error").toString(row.value("error_description").toString()) },
        { "etag", revision(row) } };
}

void NativeExternalAccounts::page(quint64 ticket, const QByteArray& marker)
{
    QUrlQuery query;
    query.addQueryItem("page_limit", "100");
    if (!marker.isEmpty())
        query.addQueryItem("page_marker", QString::fromUtf8(marker));
    m_request = m_api->request("GET", collection, { }, query, [this, ticket](const ApiResult& result) {
        if (!current(ticket))
            return;
        bool valid = result.ok() && result.data.isArray();
        for (const auto& value : result.data.toArray()) {
            const auto row = project(value.toObject());
            const auto id = row.value("id").toString();
            if (id.isEmpty() || m_seenRows.contains(id) || m_seenRows.size() >= 10000) {
                valid = false;
                break;
            }
            m_seenRows.insert(id);
            m_pendingRows.append(row);
        }
        if (valid && !result.nextMarker.isEmpty() && m_markers.size() < 100
            && !m_markers.contains(result.nextMarker)) {
            m_markers.insert(result.nextMarker);
            page(ticket, result.nextMarker);
            return;
        }
        m_loadFailed = !valid || !result.nextMarker.isEmpty();
        m_rows = m_loadFailed ? QVariantList { } : std::move(m_pendingRows);
        m_pendingRows.clear();
        m_seenRows.clear();
        m_markers.clear();
        m_loading = false;
        m_request = { };
        emit changed();
        // #1569 round 4 (exordy finding 4904093260): the catalog settle that
        // re-fetching cancels promised to an interrupted connect attempt.
        // #1569 round 5 (coderabbit finding 4904257101): only a SUCCESSFUL
        // read is evidence. A failed or paging-truncated load cleared the
        // rows, so settling it would falsely verdict "failed" while the POST
        // may have committed - the verdict stays unresolved until a later
        // successful read, or the reset() backstop at store close.
        // #1569 round 8 (exordy residual claim): even a SUCCESSFUL read that
        // lists no row proves nothing - it can complete before the server
        // commits the aborted POST - so the settle only ever announces
        // "created" here; absence keeps the attempt pending.
        if (!m_loadFailed)
            settleConnectReconciliation();
    });
}

void NativeExternalAccounts::cancelForm()
{
    if (m_writeSent) {
        // The server may already be committing. The transport callback will
        // refresh the list once it observes the outcome.
        m_refreshAfterWrite = true;
        return;
    }
    if (m_busy) {
        open();
        return;
    }
    m_saveFailed = false;
    m_attemptId.clear();
    m_attemptServer.clear();
    m_attemptEmail.clear();
    emit changed();
}

void NativeExternalAccounts::finishWrite(
    quint64 ticket, const QString& id, const QVariantMap& row, bool removing, bool success)
{
    if (!current(ticket))
        return;
    m_request = { };
    m_writeSent = false;
    if (m_refreshAfterWrite) {
        if (m_listOpen)
            open();
        else
            reset();
        return;
    }
    m_busy = false;
    m_saveFailed = !success;
    if (success) {
        m_attemptId.clear();
        m_attemptEmail.clear();
        m_attemptServer.clear();
        auto existing = std::find_if(m_rows.begin(), m_rows.end(),
            [&](const QVariant& value) { return value.toMap().value("id") == id; });
        if (removing) {
            if (existing != m_rows.end())
                m_rows.erase(existing);
        } else if (existing == m_rows.end()) {
            m_rows.append(row);
        } else {
            *existing = row;
        }
    }
    emit changed();
    if (success && current(ticket))
        emit saved();
}

void NativeExternalAccounts::write(quint64 ticket, const QString& id, const QByteArray& method,
    const QString& path, const QJsonObject& body, const Headers& headers,
    const QString& provider, bool disconnectOnRejection)
{
    m_writeSent = true;
    const bool creating = method == "POST" && path == collection;
    const bool removing = method == "DELETE";
    m_request = m_api->request(
        method, path, body, { },
        [this, ticket, id, path, provider, creating, removing, disconnectOnRejection](const ApiResult& result) {
            if (!current(ticket))
                return;
            // Groupware accounts owning imported data may only be disconnected.
            if (disconnectOnRejection && result.status == 400) {
                write(ticket, id, "PUT", path, {{"disabled", true}}, {}, provider);
                return;
            }
            auto row = project(result.data.toObject());
            const auto returnedId = row.value("provider") == provider ? row.value("id").toString() : QString();
            if (creating && result.ok() && !returnedId.isEmpty() && returnedId != id) {
                // Binding an imported Zulip account keeps its original canonical UUID.
                // Read it in the current actor's scope before presenting it as theirs.
                m_request = m_api->request("GET", collection + returnedId, { }, { },
                    [this, ticket, returnedId](const ApiResult& read) {
                        if (!current(ticket))
                            return;
                        auto canonical = project(read.data.toObject());
                        const auto server
                            = QUrl(canonical.value("server").toString()).adjusted(QUrl::StripTrailingSlash);
                        const bool matches = read.ok() && canonical.value("provider") == "zulip"
                            && canonical.value("id") == returnedId
                            && server == QUrl(m_attemptServer)
                            && canonical.value("email").toString().compare(m_attemptEmail, Qt::CaseInsensitive)
                                == 0;
                        if (!read.etag.isEmpty())
                            canonical["etag"] = read.etag;
                        finishWrite(ticket, returnedId, canonical, false, matches);
                    });
                return;
            }
            if (!result.etag.isEmpty())
                row["etag"] = result.etag;
            finishWrite(ticket, id, row, removing, result.ok() && (removing || returnedId == id));
        },
        false, headers);
}

void NativeExternalAccounts::save(const QString& mode, const QString& id, const QString& server,
    const QString& email, const QString& credential)
{
    if (!current(m_ticket) || m_busy || m_loading || m_loadFailed)
        return;
    const auto url = QUrl(server.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || url.scheme() != "https" || !url.userInfo().isEmpty()
        || url.hasFragment() || url.hasQuery() || email.trimmed().isEmpty()
        || (mode != "edit" && credential.trimmed().isEmpty())) {
        m_saveFailed = true;
        emit changed();
        return;
    }
    const auto existing = std::find_if(
        m_rows.cbegin(), m_rows.cend(), [&](const QVariant& v) { return v.toMap().value("id") == id; });
    if (mode == "create" ? hasZulip()
        : existing == m_rows.cend() || existing->toMap().value("provider") != "zulip")
        return;
    if (mode != "create" && mode != "edit" && mode != "reconnect")
        return;
    const auto old = existing == m_rows.cend() ? QVariantMap { } : existing->toMap();
    if (mode == "reconnect" && old.value("status") != "auth_required" && old.value("status") != "degraded")
        return;
    const auto origin = url.adjusted(QUrl::StripTrailingSlash).toString();
    const auto address = email.trimmed();
    QJsonObject settings { { "kind", "zulip" }, { "server_url", origin }, { "email", address } };
    if (!credential.trimmed().isEmpty())
        settings["api_key"] = credential.trimmed();
    const auto ticket = ++m_ticket;
    m_busy = true;
    m_saveFailed = false;
    emit changed();
    if (!current(ticket))
        return;
    if (mode == "create") {
        if (m_attemptId.isEmpty() || m_attemptServer != origin || m_attemptEmail != address) {
            m_attemptId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            m_attemptServer = origin;
            m_attemptEmail = address;
        }
        settings["selection_mode"] = "all";
        settings["history_depth"] = "all";
        settings["default_project_id"] = m_session->project();
        write(ticket, m_attemptId, "POST", collection,
            { { "uuid", m_attemptId }, { "provider", "zulip" }, { "settings", settings } }, { });
        return;
    }
    if (mode == "reconnect") {
        Headers headers;
        const auto etag = old.value("etag").toByteArray();
        if (!etag.isEmpty())
            headers.insert("If-Match", etag);
        write(ticket, id, "POST", collection + id + "/actions/reconnect/invoke", { { "settings", settings } },
            headers);
        return;
    }
    m_request = m_api->request(
        "GET", collection + id, { }, { }, [this, ticket, id, settings, old](const ApiResult& result) {
            if (!current(ticket))
                return;
            const auto raw = result.data.toObject();
            const auto canonical = project(raw);
            if (!result.ok() || canonical.value("provider") != "zulip" || canonical.value("id") != id) {
                m_request = { };
                m_busy = false;
                m_saveFailed = true;
                emit changed();
                return;
            }
            auto replacement = raw.value("settings").toObject();
            replacement.remove("api_key");
            if (settings.value("server_url").toString() != old.value("server").toString())
                replacement["server_url"] = settings.value("server_url");
            if (settings.value("email").toString() != old.value("email").toString())
                replacement["email"] = settings.value("email");
            if (settings.contains("api_key"))
                replacement["api_key"] = settings.value("api_key");
            Headers headers;
            const auto etag = result.etag.isEmpty() ? revision(raw) : result.etag;
            if (!etag.isEmpty())
                headers.insert("If-Match", etag);
            write(ticket, id, "PUT", collection + id, { { "settings", replacement } }, headers);
        });
}

void NativeExternalAccounts::saveGroupware(const QString& id, const QString& label, const QString& password)
{
    if (!current(m_ticket) || m_busy || m_loading || m_loadFailed || !isUuid(id))
        return;
    const auto existing = std::find_if(m_rows.cbegin(), m_rows.cend(),
        [&](const QVariant& row) { return row.toMap().value("id") == id; });
    if (existing == m_rows.cend())
        return;
    const auto account = existing->toMap();
    const auto provider = account.value("provider").toString();
    if (provider != "imap_smtp" && provider != "caldav")
        return;

    const auto name = label.trimmed();
    QJsonObject settings;
    if (name != account.value("label").toString()) {
        if (name.isEmpty() || name.size() > 256)
            return;
        settings.insert("label", name);
    }
    if (!password.isEmpty())
        settings.insert("password", password);
    if (settings.isEmpty() || password.size() > 1024)
        return;

    QJsonObject body{{"settings", settings}};
    if (!password.isEmpty() && account.value("disabled").toBool())
        body.insert("disabled", false);
    const auto ticket = ++m_ticket;
    m_busy = true;
    m_saveFailed = false;
    emit changed();
    if (current(ticket))
        write(ticket, id, "PUT", collection + id, body, {}, provider);
}

void NativeExternalAccounts::remove(const QString& id)
{
    if (!current(m_ticket) || m_busy || m_loading || m_loadFailed || !isUuid(id))
        return;
    const auto existing = std::find_if(m_rows.cbegin(), m_rows.cend(),
        [&](const QVariant& row) { return row.toMap().value("id") == id; });
    if (existing == m_rows.cend())
        return;
    const auto account = existing->toMap();
    const auto provider = account.value("provider").toString();
    const bool allowDisconnect = provider != "zulip" && !account.value("disabled").toBool();
    const auto ticket = ++m_ticket;
    m_busy = true;
    m_saveFailed = false;
    emit changed();
    if (current(ticket))
        write(ticket, id, "DELETE", collection + id, {}, {}, provider, allowDisconnect);
}

void NativeExternalAccounts::connectMailbox(const QVariantMap& form)
{
    if (!current(m_ticket)) {
        // #1569 round 2 (exordy finding 4903692071): Main.qml closes the store
        // on pages whose folders are all local (needsMailAccounts), so the
        // owner/ticket is not established - an invalid context. The old silent
        // return left the open dialog pending (closePolicy NoAutoClose) with no
        // verdict ever arriving; the seam answers with one instead.
        emit mailboxConnectFinished(QStringLiteral("failed"));
        return;
    }
    // #1569 fix round (exordy finding 4903406458): a dispatch the guard
    // rejects must still deliver a verdict. The connect dialog keeps
    // pending=true - and closePolicy NoAutoClose with it - until
    // mailboxConnectFinished, so the old silent rejection wedged the dialog
    // open whenever the catalog was loading or had failed while the
    // folder-derived rail action stayed available.
    if (m_busy || m_loading || m_loadFailed) {
        // #1569 round 15 (exordy finding 4910443049): while an interrupted
        // attempt is unresolved, a guard rejection must NOT hand out the
        // advisory "failed" ("check the settings and try again") - the
        // carried POST may still commit, so the honest answer stays the
        // round-9 non-advisory "unresolved". Only with an empty ledger is
        // the plain rejection advice honest.
        emit mailboxConnectFinished(m_connectLedger.isEmpty()
            ? QStringLiteral("failed") : QStringLiteral("unresolved"));
        return;
    }
    // Reference mail-connect-dialog.ui.tsx:45-63: every value is trimmed, a
    // blank username falls back to the email address server-side and is sent
    // as absent. Ports and TLS enums carry the dialog defaults (993 / 465,
    // implicit) so a seam caller cannot post an out-of-contract envelope.
    static const QRegularExpression addressPattern(
        QStringLiteral(R"(^[^\s@]+@[^\s@]+$)"));
    const auto email = form.value("email").toString().trimmed();
    const auto password = form.value("password").toString();
    const auto username = form.value("username").toString().trimmed();
    const auto endpoint = [&form](const QString& key, int defaultPort) {
        const auto raw = form.value(key).toMap();
        bool validPort = false;
        auto port = raw.value("port").toInt(&validPort);
        if (!validPort || port < 1 || port > 65535)
            port = defaultPort;
        const auto tls = raw.value("tls").toString();
        return QJsonObject { {"host", raw.value("host").toString().trimmed()}, {"port", port},
            {"tls", tls == QLatin1String("starttls") ? QStringLiteral("starttls")
                                                     : QStringLiteral("implicit")} };
    };
    const auto imap = endpoint(QStringLiteral("imap"), 993);
    const auto smtp = endpoint(QStringLiteral("smtp"), 465);
    if (email.isEmpty() || !addressPattern.match(email).hasMatch() || password.isEmpty()
        || email.size() > 320 || password.size() > 1024 || username.size() > 512
        || imap.value("host").toString().isEmpty() || smtp.value("host").toString().isEmpty()) {
        // #1569 round 16 (exordy finding 4911124385): like the catalog guard
        // above, an invalid submit dispatches nothing - so while an
        // interrupted attempt is unresolved its unknown outcome owns the
        // verdict: the advisory "failed" would answer "check the settings and
        // try again" while the carried POST may still commit, inviting the
        // duplicate the ledger exists to prevent.
        emit mailboxConnectFinished(m_connectLedger.isEmpty()
            ? QStringLiteral("failed") : QStringLiteral("unresolved"));
        return;
    }
    // #1569 round 10 (exordy finding 4909632147): while an interrupted attempt
    // is unresolved, its reconciliation owns the verdict slot - the round-9
    // dismissible dialog lets the user reopen and submit again, and a fresh
    // dispatch used to clear that reconciliation, so the earlier attempt's
    // possible late commit could no longer be tracked. A submission for a
    // DIFFERENT address is therefore refused until the pending attempt
    // resolves: no POST leaves the client (neither write races the one whose
    // outcome is unknown) and the answer carries the non-advisory
    // "unresolved" verdict (the dialog clears pending with the same "could
    // not confirm" message; retrying is pointless until it settles). A
    // resubmit of the SAME address stays allowed - the round-4 fresh-intent
    // contract the #4904041692 stale-reply witness pins: the new dispatch
    // re-arms the reconcile on that address with a later pre-existing-id
    // snapshot, so the earlier attempt's late commit still settles "created".
    const bool carriesAttempt = std::any_of(
        m_connectLedger.cbegin(), m_connectLedger.cend(),
        [&](const PendingConnectAttempt& attempt) {
            return attempt.email.compare(email, Qt::CaseInsensitive) == 0;
        });
    if (!m_connectLedger.isEmpty() && !carriesAttempt) {
        emit mailboxConnectFinished(QStringLiteral("unresolved"));
        return;
    }
    QJsonObject settings { {"email", email}, {"password", password},
        {"imap", imap}, {"smtp", smtp} };
    if (!username.isEmpty())
        settings.insert("username", username);
    const auto ticket = ++m_ticket;
    m_busy = true;
    emit changed();
    if (!current(ticket))
        return;
    const QString path = QStringLiteral("/api/workspace/v1/external_accounts/");
    const QJsonObject connectBody { {"provider", "imap_smtp"}, {"settings", settings} };
    m_connectInFlight = true;
    // #1569 round 4 (exordy finding 4904093260): record the attempt address so
    // an interrupted connect POST can be reconciled against the catalog.
    // #1569 round 11 (exordy residual claim 4909632147 on c5ef960a): the
    // same-address exception must PRESERVE the unresolved attempt, not merely
    // re-arm on a later interruption - clearing the reconcile when the second
    // POST starts loses the first attempt if that dispatch gets answered, so
    // its late commit is never tracked again. The pending reconcile therefore
    // carries across this dispatch (a different-address submission was refused
    // above, so reaching here pending means SAME address). Round 15: the
    // ledger carries each interrupted attempt with ITS OWN dispatch-time
    // snapshot, so the snapshot recomputed below belongs to this dispatch's
    // own future arm and the earlier attempts' evidence is untouched.
    m_connectDispatchEmail = email;
    // #1569 round 5 (coderabbit finding 4904041692): this dispatch owns the
    // in-flight state - a cancelled earlier attempt's queued completion can
    // no longer abort through it.
    m_connectTicket = ticket;
    // #1569 round 5 (exordy finding 4904223534): snapshot the rows already
    // listing this address. The guard above proved the catalog valid here, so
    // the settle can tell a row THIS attempt created from a pre-existing one.
    m_connectDispatchPreexisting.clear();
    for (const auto& value : std::as_const(m_rows)) {
        const auto row = value.toMap();
        if (row.value("provider").toString() == QLatin1String("imap_smtp")
            && row.value("email").toString().compare(email, Qt::CaseInsensitive) == 0)
            m_connectDispatchPreexisting.append(row.value("id").toString());
    }
    m_request = m_api->request("POST", path, connectBody, { },
        [this, ticket](const ApiResult& result) {
            if (!current(ticket)) {
                // #1569 round 5 (coderabbit finding 4904041692): a cancelled
                // attempt's late completion may only retire its OWN in-flight
                // state - if a newer attempt owns it now, this callback is
                // stale and must leave the newer attempt untouched.
                if (ticket == m_connectTicket)
                    abortConnectAttempt();
                return;
            }
            m_request = { };
            m_connectInFlight = false;
            m_busy = false;
            if (!result.ok()) {
                emit changed();
                // #1569 round 13 (exordy claim B on c71b14f2, thread
                // 4909632147): when this dispatch carried an unresolved
                // attempt of the SAME address, this decline speaks only to
                // the carried dispatch - the earlier attempt may still
                // commit server-side, so the address' overall outcome is
                // still unknown. The advisory "failed" ("check the settings
                // and try again") would invite exactly the duplicate the
                // ledger exists to prevent, so while a reconcile is armed
                // the honest answer is the round-9 non-advisory
                // "unresolved"; the ledger stays armed and the catalog
                // recheck remains the way to settle it. A plain decline of a
                // fresh (un-carried) attempt keeps the observed-decline
                // verdicts below.
                if (!m_connectLedger.isEmpty() && result.status != 403) {
                    emit mailboxConnectFinished(QStringLiteral("unresolved"));
                    return;
                }
                // mail-connect-dialog.ui.tsx:64-68: 403 maps forbidden,
                // everything else the generic failed alert.
                emit mailboxConnectFinished(
                    result.status == 403 ? QStringLiteral("forbidden") : QStringLiteral("failed"));
                return;
            }
            const auto row = project(result.data.toObject());
            const bool accepted = row.value("provider").toString() == QLatin1String("imap_smtp")
                && !row.value("id").toString().isEmpty();
            if (accepted) {
                const auto id = row.value("id").toString();
                const auto existing = std::find_if(m_rows.begin(), m_rows.end(),
                    [&](const QVariant& value) { return value.toMap().value("id") == id; });
                if (existing == m_rows.end())
                    m_rows.append(row);
                else
                    *existing = row;
                // #1569 round 13 (exordy claim A on c71b14f2, thread
                // 4909632147 - supersedes the round-11 retirement): this
                // acceptance answers the dispatch ("created" below), but it
                // is NOT proof about the carried interrupted attempt - that
                // attempt's late commit would surface as a SECOND, distinct
                // row for the address. So the ledger is PRESERVED, not
                // discarded: the echoed id is accounted into the proven set
                // (it belongs to this answered dispatch, so the settle must
                // not re-answer it), and the reconcile stays armed on the
                // attempt address. A's late commit later surfaces as a row
                // whose id is in neither set and settles "created" exactly
                // like a plain interrupted attempt; the store-close final
                // retirement still closes an unproven carry. With no carry
                // (the common fresh-connect flow) there is nothing to
                // preserve and the state is cleared as before.
                if (!m_connectLedger.isEmpty() && !m_connectAccountedIds.contains(id))
                    m_connectAccountedIds.append(id);
                emit changed();
            }
            emit mailboxConnectFinished(
                accepted ? QStringLiteral("created") : QStringLiteral("failed"));
            // The acknowledged DTO is appended before the catalog refresh,
            // mirroring the reference model's connect flow.
            if (accepted)
                refreshIfOpen();
        });
}

void NativeExternalAccounts::removeMailbox(const QString& uuid, const QString& action)
{
    if (!current(m_ticket) || m_busy || m_loading || m_loadFailed || !isUuid(uuid))
        return;
    const bool disable = action == QLatin1String("disable");
    if (!disable && action != QLatin1String("delete"))
        return;
    const auto existing = std::find_if(m_rows.cbegin(), m_rows.cend(),
        [&](const QVariant& row) { return row.toMap().value("id") == uuid; });
    if (existing == m_rows.cend() || existing->toMap().value("provider").toString() != "imap_smtp")
        return;
    const auto path = QStringLiteral("/api/workspace/v1/external_accounts/") + uuid;
    const auto ticket = ++m_ticket;
    m_busy = true;
    emit changed();
    if (!current(ticket))
        return;
    // mail-catalog.api.ts:124-133: delete is a DELETE, disable a PUT
    // {"disabled": true} on the workspace-scoped account path.
    m_request = m_api->request(disable ? "PUT" : "DELETE", path,
        disable ? QJsonObject { {"disabled", true} } : QJsonObject { }, { },
        [this, ticket, uuid, disable](const ApiResult& result) {
            if (!current(ticket))
                return;
            m_request = { };
            m_busy = false;
            if (!result.ok()) {
                emit changed();
                emit mailboxRemoveFinished(
                    result.status == 403 ? QStringLiteral("forbidden") : QStringLiteral("failed"));
                return;
            }
            const auto found = std::find_if(m_rows.begin(), m_rows.end(),
                [&](const QVariant& row) { return row.toMap().value("id") == uuid; });
            if (found != m_rows.end()) {
                if (disable) {
                    auto row = found->toMap();
                    const auto updated = project(result.data.toObject());
                    if (updated.value("id").toString() == uuid)
                        *found = updated;
                    else {
                        row["disabled"] = true;
                        *found = row;
                    }
                } else
                    m_rows.erase(found);
            }
            emit changed();
            emit mailboxRemoveFinished(QStringLiteral("removed"));
            refreshIfOpen();
        });
}

QVariantList NativeExternalAccounts::parseMailPresets(const QString& rawJson)
{
    // Direct port of mail-presets.lib.ts parseMailPresets (workspace_ui
    // a0f5a195): malformed JSON and non-array roots yield the empty list and
    // every invalid item is filtered out (custom-only fallback).
    if (rawJson.trimmed().isEmpty())
        return { };
    QJsonParseError parseError { };
    const auto document = QJsonDocument::fromJson(rawJson.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return { };
    const auto endpointValid = [](const QJsonValue& value) {
        if (!value.isObject())
            return false;
        const auto endpoint = value.toObject();
        const auto host = endpoint.value(QLatin1String("host"));
        const auto port = endpoint.value(QLatin1String("port"));
        const auto tls = endpoint.value(QLatin1String("tls"));
        // #1474 (upstream PR #474): host is optional - an endpoint may omit
        // it entirely (the dialog merges the organization serverHost at
        // submit time); when present it must be a non-blank string.
        const auto hostOk = host.isUndefined()
            || (host.isString() && !host.toString().trimmed().isEmpty());
        return hostOk
            && port.isDouble() && port.toDouble() == double(port.toInt())
            && port.toInt() >= 1 && port.toInt() <= 65535
            && (tls.toString() == QLatin1String("implicit")
                || tls.toString() == QLatin1String("starttls"));
    };
    const auto endpointOf = [](const QJsonValue& value) {
        const auto endpoint = value.toObject();
        QVariantMap mapped {
            {QStringLiteral("port"), endpoint.value(QLatin1String("port")).toInt()},
            {QStringLiteral("tls"), endpoint.value(QLatin1String("tls")).toString()} };
        const auto host = endpoint.value(QLatin1String("host"));
        if (host.isString())
            mapped.insert(QStringLiteral("host"), host.toString());
        return mapped;
    };
    QVariantList presets;
    const auto array = document.array();
    for (const auto& value : array) {
        if (!value.isObject())
            continue;
        const auto preset = value.toObject();
        const auto id = preset.value(QLatin1String("id"));
        const auto name = preset.value(QLatin1String("name"));
        if (!id.isString() || id.toString().trimmed().isEmpty()
            || !name.isString() || name.toString().trimmed().isEmpty())
            continue;
        const auto imap = preset.value(QLatin1String("imap"));
        const auto smtp = preset.value(QLatin1String("smtp"));
        if (!endpointValid(imap) || !endpointValid(smtp))
            continue;
        // #1474: serverHost is accepted only when absent or a string
        // (reference isPreset at mail-presets.lib.ts:27) and passes through
        // verbatim; trimming happens at dialog submit time.
        const auto serverHost = preset.value(QLatin1String("serverHost"));
        if (!serverHost.isUndefined() && !serverHost.isString())
            continue;
        QVariantMap row {
            {QStringLiteral("id"), id.toString()},
            {QStringLiteral("name"), name.toString()},
            {QStringLiteral("imap"), endpointOf(imap)},
            {QStringLiteral("smtp"), endpointOf(smtp)} };
        if (serverHost.isString())
            row.insert(QStringLiteral("serverHost"), serverHost.toString());
        presets.append(row);
    }
    return presets;
}
} // namespace workspace
