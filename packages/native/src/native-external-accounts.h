#pragma once

#include "api-client.h"
#include <QJsonObject>
#include <QSet>
#include <QVector>
#include <QVariantList>

namespace workspace
{
class Session;

class NativeExternalAccounts final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    Q_PROPERTY(bool hasZulip READ hasZulip NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool loadFailed READ loadFailed NOTIFY changed)
    Q_PROPERTY(bool saveFailed READ saveFailed NOTIFY changed)
    // #1569 round 2 (exordy finding 4903692071): offer gating for the mail
    // rail Connect action - true only while the catalog is open for the
    // current owner/generation. Main.qml closes the store on local-folder-only
    // pages, and a closed store cannot accept a connect.
    Q_PROPERTY(bool listOpen READ listOpen NOTIFY changed)
    // #1569 round 6 (exordy medium (round 6)): the connect dialog shows its
    // own catalog-retry action while an interrupted attempt's verdict waits
    // for a catalog settle. True exactly while that reconcile is pending -
    // the dialog gates its retry affordance on this flag plus !loading.
    Q_PROPERTY(bool connectVerificationPending READ connectVerificationPending NOTIFY changed)
    // #1442: mail provider presets (docs/NATIVE_DESKTOP_MAIL_PROVIDER_PRESETS.md).
    // Immutable after construction: the list is parsed once from the compiled-in
    // WORKSPACE_NATIVE_MAIL_PRESETS_JSON input, mirroring the reference
    // build-time VITE_MAIL_PRESETS channel.
    Q_PROPERTY(QVariantList mailPresets READ mailPresets CONSTANT)
public:
    NativeExternalAccounts(ApiClient* api, Session* session, QObject* parent);
    ~NativeExternalAccounts() override;
    QVariantList rows() const;
    bool hasZulip() const;
    QVariantList mailPresets() const { return m_mailPresets; }
    // #1442: port of mail-presets.lib.ts parseMailPresets (workspace_ui
    // a0f5a195): JSON array of {id,name,imap{host,port,tls},smtp{host,port,tls}};
    // invalid items are filtered out and malformed JSON yields an empty list
    // (the custom-only fallback). Hosts/port range/TLS enums are validated
    // with the same predicates as the reference.
    static QVariantList parseMailPresets(const QString& rawJson);
    void refreshIfOpen();
    bool loading() const { return m_loading; }
    bool busy() const { return m_busy; }
    bool loadFailed() const { return m_loadFailed; }
    bool saveFailed() const { return m_saveFailed; }
    bool listOpen() const;
    bool connectVerificationPending() const { return !m_connectLedger.isEmpty(); }
    Q_INVOKABLE void open();
    Q_INVOKABLE void close();
    Q_INVOKABLE void cancelForm();
    Q_INVOKABLE void save(const QString& mode, const QString& id, const QString& server, const QString& email,
        const QString& credential);
    Q_INVOKABLE void saveGroupware(const QString& id, const QString& label, const QString& password);
    Q_INVOKABLE void remove(const QString& id);
    // #1257: mail reference mail-connect-dialog.ui.tsx / mail-account-actions.ui.tsx.
    // connectMailbox posts the workspace-scoped connect envelope
    // {provider:"imap_smtp",settings:{email,password,username?,imap{host,port,tls},
    // smtp{host,port,tls}}} and maps the outcome to
    // mailboxConnectFinished("created"|"forbidden"|"failed"|"unresolved").
    // "unresolved" (#1569 round 9) is the UNKNOWN outcome: the connect was
    // interrupted without an observed decline and retired with the store, so
    // no retry advice may be shown (the server may still commit).
    // removeMailbox issues DELETE (action "delete") or PUT {"disabled":true}
    // (action "disable") per mail-catalog.api.ts:124-133 and maps the outcome
    // to mailboxRemoveFinished("removed"|"forbidden"|"failed").
    Q_INVOKABLE void connectMailbox(const QVariantMap& form);
    Q_INVOKABLE void removeMailbox(const QString& uuid, const QString& action);
    // #1569 round 6 (exordy medium (round 6)): in-modal catalog retry. While
    // a connect verdict is unresolved (the catalog settle promised to an
    // interrupted attempt has not produced evidence yet), the dialog offers a
    // retry that re-runs the catalog read NOW instead of waiting for an
    // external refresh. Round 8: each recheck settles "created" only when it
    // lists the row - absence keeps the verification pending, so the retry
    // stays offered for as long as the attempt is unresolved. A no-op when
    // nothing is pending - no stray traffic.
    Q_INVOKABLE void retryCatalogVerification();
signals:
    void changed();
    void saved();
    void contextLost();
    void mailboxConnectFinished(const QString& result);
    void mailboxRemoveFinished(const QString& result);

private:
    using Headers = QMap<QByteArray, QByteArray>;
    QString owner() const;
    bool current(quint64 ticket) const;
    // #1569 round 4 (exordy finding 4904093260): refresh-driven cancels pass
    // reconcileConnectAbort=true - an interrupted connect POST is not a proven
    // decline (the server may have committed before the abort), and a catalog
    // re-fetch follows, so the attempt's verdict defers to that settle instead
    // of falsely telling the dialog to retry.
    void cancel(bool reconcileConnectAbort = false);
    void abortConnectAttempt(bool reconcilable = false);
    // #1569 round 8 (exordy residual claim 4904093260): a successful catalog
    // read may COMPLETE before the interrupted POST commits server-side, so an
    // absent attempt row is never proof of non-commit - the catalog-settle
    // call (finalEvidence=false) only ever settles "created" and otherwise
    // leaves the attempt pending. finalEvidence=true is the store-retirement
    // path (reset) where no later read can come: there an unproven attempt
    // retires as "unresolved" (round 9) - an unknown outcome, not the
    // advisory "failed" that tells the user to retry.
    void settleConnectReconciliation(bool finalEvidence = false);
    // #1569 round 6 (coderabbit finding): preserveReconcile=true marks a
    // same-owner RELOAD (not a store close) - the pending reconcile survives
    // and the reload's own read settles it, instead of an unproven "failed"
    // verdict fired against the rows the failed read cleared.
    void reset(bool preserveReconcile = false, bool reconcileConnectAbort = false);
    void page(quint64 ticket, const QByteArray& marker = { });
    void write(quint64 ticket, const QString& id, const QByteArray& method, const QString& path,
        const QJsonObject& body, const Headers& headers, const QString& provider = QStringLiteral("zulip"),
        bool disconnectOnRejection = false);
    void finishWrite(quint64 ticket, const QString& id, const QVariantMap& row, bool removing, bool success);
    QVariantMap project(const QJsonObject& row) const;
    ApiClient* m_api;
    Session* m_session;
    QString m_owner, m_attemptId, m_attemptServer, m_attemptEmail;
    quint64 m_generation = 0, m_ticket = 0;
    bool m_loading = false, m_busy = false, m_loadFailed = false, m_saveFailed = false;
    bool m_listOpen = false, m_writeSent = false, m_refreshAfterWrite = false;
    bool m_connectInFlight = false;
    // #1569 round 15 (exordy finding 4910443038): a per-attempt ledger
    // replaces the round-4 single slot. Each interrupted POST is tracked with
    // its OWN dispatch-time snapshot, and each retires only on evidence for
    // that attempt: a catalog row for its address whose id is in neither its
    // snapshot nor the accounted set (see settleConnectReconciliation). One
    // observed row can therefore never clear the tracking of a second
    // interrupted same-address POST that may still commit. The round-8 rule
    // stands: absence never settles, and only the reset() retirement verdicts
    // an unproven attempt, as "unresolved" (round 9). While the ledger is
    // non-empty, connectMailbox refuses submissions for a DIFFERENT address
    // (round 10) and the catalog guards answer with the non-advisory
    // "unresolved" (round 15, exordy finding 4910443049).
    struct PendingConnectAttempt
    {
        QString email;            // the address this attempt dispatched
        QStringList preexisting;  // imap_smtp row ids listing it at dispatch
    };
    QVector<PendingConnectAttempt> m_connectLedger;
    // #1569 round 13 (exordy claim A on c71b14f2): ids echoed by an ACCEPTED
    // same-address resubmission - they answer that dispatch and must not be
    // re-answered as a carried attempt's late commit.
    QStringList m_connectAccountedIds;
    // The in-flight dispatch's own arm data (at most one POST is in flight:
    // the guards reject a submission while busy). A reconcilable abort pushes
    // these onto the ledger as the attempt's own snapshot; the dispatch guard
    // proves the catalog valid there (round 5, exordy finding 4904223534), so
    // a settle match whose id is in the snapshot proves nothing about THAT
    // attempt - a pre-existing account must never close the dialog "created".
    QString m_connectDispatchEmail;
    QStringList m_connectDispatchPreexisting;
    // #1569 round 5 (coderabbit finding 4904041692): the ticket of the dispatch
    // that owns m_connectInFlight. A cancelled attempt's completion still lands
    // through a queued call one loop turn later and can arrive after a newer
    // attempt already owns the in-flight state; that stale callback may only
    // ever retire its OWN attempt, never the newer one.
    quint64 m_connectTicket = 0;
    ApiClient::RequestId m_request;
    QVariantList m_rows, m_pendingRows;
    QVariantList m_mailPresets;
    QSet<QString> m_seenRows;
    QSet<QByteArray> m_markers;
};
} // namespace workspace
