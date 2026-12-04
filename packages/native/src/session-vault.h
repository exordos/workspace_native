#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QFileDevice>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QVector>
#include <deque>
#include <functional>
#include <memory>

namespace QKeychain { class Job; }

namespace workspace {

struct SavedAccount {
    QString id;
    QUrl server;
    QString project;
    QString user;
    QString login;
    QString projectName;
    // #1070 reauth ledger (reference workspace-auth.model.ts): a remembered
    // account marked reauth-required keeps its credential and scope intact;
    // only this flag plus the expiry stamps change.
    bool reauthRequired = false;
    qint64 expiresAtMs = 0;
    qint64 authorizedAtMs = 0;
    // #1107 round 7 (exordy findings 1/3/5): durable authorization ordering.
    // Wall-clock stamps cannot prove ordering (a clock can move backward and
    // millisecond stamps can tie), so every durable commit that proves an
    // authorization completed also stamps this strictly-increasing sequence.
    // The intent journal records the sequence the ledger carried when the
    // requirement appeared; startup retires an intent only when the row's
    // durable sequence has passed it - an ordering no clock change can fake.
    qint64 authSeq = 0;
};

class SessionSecretStore : public QObject {
public:
    enum class Error { None, NotFound, Unavailable, Denied, Failed, Locked };
    using Completion = std::function<void(Error)>;
    using Loaded = std::function<void(QByteArray, Error)>;

    explicit SessionSecretStore(QObject *parent = nullptr) : QObject(parent) {}
    virtual void write(const QString &key, const QByteArray &secret, Completion done) = 0;
    virtual void read(const QString &key, Loaded done) = 0;
    virtual void remove(const QString &key, Completion done) = 0;
};

class KeychainSessionSecretStore final : public SessionSecretStore {
public:
    using JobStarter = std::function<void(QKeychain::Job *)>;
    explicit KeychainSessionSecretStore(QObject *parent = nullptr, JobStarter starter = {});
    void write(const QString &key, const QByteArray &secret, Completion done) override;
    void read(const QString &key, Loaded done) override;
    void remove(const QString &key, Completion done) override;

private:
    void afterKeyringProbe(Completion done);
    JobStarter m_start;
};

class SessionVault final : public QObject {
    Q_OBJECT
public:
    using Completion = std::function<void(QString)>;
    using Loaded = std::function<void(SavedAccount, QByteArray, QString)>;

    explicit SessionVault(QString metadataFile = {}, SessionSecretStore *backend = nullptr,
                          QObject *parent = nullptr);
    static QString accountId(const QUrl &server, const QString &project, const QString &user);
    QVector<SavedAccount> accounts() const;
    QString currentAccountId() const;
    QString setCurrentAccountId(const QString &id);
    void save(SavedAccount account, QByteArray refreshToken, Completion done = {});
    void load(const QString &id, Loaded done);
    void forget(const QString &id, Completion done = {});
    // #1070 reauth ledger. Ledger-only metadata writes: no secret store
    // operation, no scope removal - that is the contract difference from
    // logout(). Both persist and emit accountsChanged on success.
    QString markReauthRequired(const QString &id);
    QString restoreReauthorizedSession(const QString &id);
    // Test seam (#1070 finding 3): simulate the QFile::setPermissions failure
    // that can hit after the metadata content sync already succeeded.
    void setFailMetadataPermissionsForTest(bool fail) { m_failPermissionsForTest = fail; }
    // Test seam (#1070 round-2 findings 1/2): fail the N-th rename attempt of
    // the publish step (1 = initial replace, 2 = the retry that Windows needs
    // because its rename refuses an existing target).
    void setFailMetadataRenameForTest(int attempt) { m_failRenameForTest = attempt; }
    // Test seam (#1070 round-3 finding): fail the startup backup promotion,
    // simulating the transient lock that can block the recovery rename.
    static void setFailRecoveryRenameForTest(bool fail) { s_failRecoveryRename = fail; }
    // Test seam (PR #1107 round 5): fail the intent-journal write, simulating
    // the storage rejection that can hit the durable reauth ledger while the
    // ledger itself stays healthy.
    void setFailReauthIntentWriteForTest(bool fail) { m_failIntentWriteForTest = fail; }
    // Test seam (PR #1107 round 15, exordy 4747312522 residual): fail the raw
    // tombstone channel - the independent durable medium the failed mark
    // falls back to when the QSettings journal write is refused. Refusing
    // both channels is the total-write-failure shape.
    void setFailTombstoneWriteForTest(bool fail) { m_failTombstoneWriteForTest = fail; }
    // Test seam (PR #1107 round 16, exordy 4777341816/4777341831): fail the
    // tombstone publish AFTER its bytes were staged and before the atomic
    // swap - the mid-write failure window the previous file must survive.
    void setFailTombstoneCommitForTest(bool fail) { m_failTombstoneCommitForTest = fail; }
    // Test seam (PR #1107 round 6, exordy 4749826205/4749826213): simulate the
    // process dying mid-restore - immediately after the restore's first
    // durable write has landed and before the second one begins - so the
    // crash window between the two durable writes becomes observable.
    void setCrashReauthRestoreForTest(bool crash) { m_crashReauthRestoreForTest = crash; }
    // Test seam (PR #1107 round 7, findings 1/3/5): pin the wall clock used by
    // the failed mark's requirement stamp and the restore's authorization
    // stamp, so the millisecond-tie and clock-rollback shapes are observable
    // without adjusting the system clock. Zero (default) = the real clock.
    void setReauthClockForTest(qint64 ms) { m_reauthClockForTest = ms; }
    // Test seam (#1070 round-2 finding 3): permissions the staging file
    // actually had while its content already existed on disk, taken just
    // before the owner-only tightening step ran.
    QFileDevice::Permissions stagingPermissionsWithContentForTest() const
    {
        return m_stagingWithContentPermsForTest;
    }
    // #1070 round-2 finding 5: explicit ledger expiry update. save() owns
    // identity and credential and inherits the ledger fields of an existing
    // row, so this is the seam that renews expiresAtMs while preserving every
    // other ledger state (including a persisted reauth mark).
    QString updateAccountExpiry(const QString &id, qint64 expiresAtMs);

signals:
    void accountsChanged();

private:
    QString writeMetadata(const QMap<QString, SavedAccount> &accounts, const QString &current);
    // exordy 4747312522 (PR #1107): marks whose ledger write failed stay
    // pending here; load() gates the saved-token resume while a requirement
    // stands, and each healthy ledger write re-arms one recording attempt.
    void schedulePendingReauthRecord();
    // exordy 4747312522 (PR #1107 round 4): restart durability for a mark
    // whose ledger write failed. The intent journal beside the ledger records
    // which accounts carry an unrecorded requirement, so a fresh vault seeds
    // the pending gate from disk instead of letting the saved token resume.
    // It stores nothing but account ids (SHA-256 hashes) inside the already
    // owner-only profile directory. Round 5 (exordy 4749671541/4749671545):
    // the journal mirrors m_reauthIntentIds verbatim - a requirement is only
    // ever dropped from the ledger after the state that makes it unresumable
    // has committed - and persistReauthIntents reports whether the journal
    // content is confirmed on disk.
    void loadReauthIntents();
    bool persistReauthIntents(const QSet<QString> &ids);
    // Round 15 (exordy 4747312522 residual): a failed credential void can
    // leave NO QSettings-based medium carrying the requirement. The
    // tombstone beside the ledger is an independent raw channel - a direct
    // write verified by reopening the exact bytes - recorded before the
    // destroy escalation ever runs. Startup reconciles it with the same
    // round-7 sequence rule as the journal; retirements mirror the journal
    // (a shadow file only exists after a journal fallback).
    void loadReauthTombstones();
    bool persistReauthTombstones(const QSet<QString> &ids);
    bool forcePersistReauthTombstones(const QSet<QString> &ids);
    bool writeReauthTombstones(const QSet<QString> &ids, bool force);
    enum class ReauthIntentVerdict { Survives, Retired, Malformed };
    // Shared parse + reconciliation of one "<id>:<stamp>:<seq>" entry for
    // both durable readers (journal and tombstone). Survives inserts the
    // requirement into the in-memory gate; *idOut receives the account id.
    ReauthIntentVerdict reconcileReauthIntentEntry(const QString &entry, QString *idOut);
    // Wall clock as used by the reauth ledger stamps; the test seam can pin
    // it to model clock adjustments (round 7).
    qint64 reauthNow() const
    {
        return m_reauthClockForTest > 0 ? m_reauthClockForTest : QDateTime::currentMSecsSinceEpoch();
    }
    // Round 7 (exordy findings 1/3/5): the highest durable authorization
    // sequence currently committed in the ledger. Each durable proof of a
    // completed authorization stamps this + 1, so the sequence increases
    // strictly in commit order regardless of any wall-clock adjustment.
    // Round 8 (exordy 4750596916): the value also carries the persisted
    // high-water mark, so removing the highest-sequence row can never let
    // a later restore reuse a sequence an older journal entry recorded.
    qint64 durableAuthSeq() const
    {
        qint64 highest = m_authSeqHighWater;
        for (const auto &row : m_accounts)
            if (row.authSeq > highest) highest = row.authSeq;
        return highest;
    }
    void enqueue(std::function<void()> operation);
    // exordy findings 3/5: the re-entrant save operation lives in ONE shared
    // object owned by the queue (or, while parked, by its fence waiter), so
    // the operation's own closure only needs a weak handle - a strong
    // self-capture forms a cycle that pins the token and callback forever.
    void enqueueOperation(std::shared_ptr<std::function<void()>> operation);
    void startNext();
    void complete(Completion done, const QString &error);
    // Round 9 split: the credential write half of a queued save, extracted so
    // a save parked behind a fallback-removal fence can dispatch it later.
    void performSaveWrite(const SavedAccount &account, const QByteArray &refreshToken,
                          Completion done, quint64 revision, quint64 startSeq);
    // Round 9 (exordy 4751835728/4751835744): drops one of the two in-flight
    // fallback-removal shares an id owns; returns true when the last share
    // completed and the save fence for that id lifted.
    bool releaseDestroyFence(const QString &id);
    // Round 10 (exordy 4747312522 residual): a fallback credential removal
    // that FAILED leaves the requirement neither recorded nor neutralized,
    // and the healthy-write re-arm cannot help while the ledger itself
    // rejects every write. Re-attempt the whole record path on an
    // escalating ladder until one durable outcome lands.
    void scheduleReauthReRecord(const QString &id);
    // Round 20 (exordy 4747312522 residual): last durable action when both
    // store verbs failed AND no durable channel could record the requirement.
    bool burnLedgerForUnrecordableRequirement(const QString &id);
    QSet<QString> m_reauthReRecordArmed;
    // Round 20 (exordy 4747312522 residual): accounts whose durable ledger
    // row was burned as the last-ditch close of the unrecordable-requirement
    // hole. While such a requirement is still pending, writeMetadata refuses
    // to publish an unmarked row for the id (resurrection would reopen the
    // hole); the filter stops applying once the requirement retires.
    QSet<QString> m_ledgerBurned;
    QMap<QString, int> m_reauthReRecordAttempts;

    QString m_metadataFile;
    QString m_intentFile;
    // Round 15 (exordy 4747312522 residual): raw fallback channel for the
    // reauth requirement, assigned beside the intent journal in the ctor.
    QString m_tombstoneFile;
    QString m_storageError;
    QPointer<SessionSecretStore> m_backend;
    QMap<QString, SavedAccount> m_accounts;
    QString m_currentAccountId;
    QMap<QString, quint64> m_revisions;
    // Round 8 (exordy 4750596916): the highest authorization sequence ever
    // committed to this ledger, persisted with every write. Rows come and
    // go; the sequence only moves forward, so a journal entry's proof can
    // never be undercut by removing the account that set the maximum.
    qint64 m_authSeqHighWater = 0;
    QSet<QString> m_forgetting;
    // exordy 4747312522 (PR #1107): account ids whose reauth-required mark
    // could not be persisted yet (see schedulePendingReauthRecord).
    QSet<QString> m_pendingReauthMarks;
    // exordy 4749671541/4749671545 (PR #1107 round 5): the exact contents of
    // the intent journal. Kept separate from m_pendingReauthMarks because a
    // requirement may stand in the journal while its in-memory gate is
    // already retired (a forget whose removals are still queued), and because
    // retirement must be verifiable before a completed reauthorization is
    // reported.
    QSet<QString> m_reauthIntentIds;
    // exordy 4749826213 (PR #1107 round 6): wall-clock stamp of when each
    // journaled requirement appeared. Round 7 (findings 1/3/5): the stamp is
    // audit information only - the ordering proof is the durable sequence
    // below, because wall-clock comparisons break under clock adjustments
    // and millisecond ties.
    QMap<QString, qint64> m_reauthIntentStamps;
    // Round 7 (exordy findings 1/3/5): the durable authorization sequence
    // the ledger carried when each journaled requirement appeared. Startup
    // reconciliation retires an entry exactly when the row's own durable
    // sequence has passed this value, proving a later authorization committed.
    QMap<QString, qint64> m_reauthIntentSeqs;
    // exordy 4747707384/4747707389 (PR #1107 round 3): monotonic operation
    // stamp; a pending mark records the stamp it failed at, and a credential
    // save may clear that mark only when the save began after that point -
    // a save that started before the mark carries pre-mark credentials and
    // must never erase the requirement it crosses.
    quint64 m_opSeq = 0;
    QMap<QString, quint64> m_pendingReauthMarkSeq;
    // Round 9 (exordy 4751835728/4751835744): per-id count of fallback
    // removals still in flight (the direct copy plus the queued copy). A
    // credential save may not dispatch its backend write while its id is
    // fenced: the direct removal re-checks its guards at dispatch time but
    // deletes asynchronously, so a save released by the queued copy alone
    // can commit and then be destroyed by the still-in-flight direct copy.
    // When the last share completes, a save parked behind the fence resumes.
    QHash<QString, int> m_destroyFences;
    // Round 11 (exordy 4754038867): the waiters are keyed by account - the
    // last removal share of one account must never release a save fenced
    // behind another account's fence. Saves parked for the same id resume
    // together, in arrival order, when its fence clears.
    QHash<QString, QList<std::function<void()>>> m_fenceWaiters;
    bool m_pendingReauthRetryArmed = false;
    std::deque<std::shared_ptr<std::function<void()>>> m_queue;
    bool m_running = false;
    bool m_failPermissionsForTest = false;
    int m_failRenameForTest = 0;
    bool m_failIntentWriteForTest = false;
    bool m_failTombstoneWriteForTest = false;
    bool m_failTombstoneCommitForTest = false;
    bool m_crashReauthRestoreForTest = false;
    qint64 m_reauthClockForTest = 0;
    static inline bool s_failRecoveryRename = false;
    QFileDevice::Permissions m_stagingWithContentPermsForTest = QFileDevice::Permissions();
};

} // namespace workspace
