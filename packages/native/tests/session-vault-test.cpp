#include "session-vault.h"
#include "mock-server.h"

#include <qt6keychain/keychain.h>
#include <QDateTime>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <memory>
#include <sys/stat.h>

using namespace workspace;
using namespace workspace::test;

class MemorySecrets final : public SessionSecretStore {
public:
    QMap<QString, QByteArray> secrets;
    QStringList operations;
    std::deque<std::function<void()>> pending;
    bool hold = false;
    Error failure = Error::None;
    void dispatch(std::function<void()> operation) {
        if (hold || holdOther) pending.push_back(std::move(operation));
        else QTimer::singleShot(0, this, std::move(operation));
    }
    void finish() {
        QVERIFY(!pending.empty());
        auto next = std::move(pending.front());
        pending.pop_front();
        next();
    }
    // Round 9 (findings 1/3 witness): releases a specific held operation,
    // so a test can order the two fallback removals independently - the
    // direct copy completing AFTER the queued one is the race shape.
    void finishAt(size_t index) {
        QVERIFY(index < pending.size());
        auto next = std::move(pending.at(index));
        pending.erase(pending.begin() + index);
        next();
    }
    void write(const QString &key, const QByteArray &secret, Completion done) override {
        operations.append("write");
        dispatch([this, key, secret, done] {
            if (failWrites) { done(Error::Unavailable); return; }
            if (failure == Error::None) secrets.insert(key, secret);
            done(failure);
        });
    }
    void read(const QString &key, Loaded done) override {
        operations.append("read");
        dispatch([this, key, done] {
            done(failure == Error::None ? secrets.value(key) : QByteArray{},
                 failure != Error::None ? failure : secrets.contains(key) ? Error::None : Error::NotFound);
        });
    }
    void remove(const QString &key, Completion done) override {
        operations.append("remove");
        // Round 7 (finding 4 witness): removals may stall independently of
        // writes, so the test can hold just the removal in flight.
        if (hold || holdRemove) {
            pending.push_back([this, key, done] {
                if (failRemovals) { done(Error::Unavailable); return; }
                if (failure == Error::None) secrets.remove(key);
                done(failure);
            });
            return;
        }
        QTimer::singleShot(0, this, [this, key, done] {
            if (failRemovals) { done(Error::Unavailable); return; }
            if (failure == Error::None) secrets.remove(key);
            done(failure);
        });
    }

    bool holdRemove = false;
    // Round 10 (exordy 4747312522 residual witness): removals fail while
    // reads and writes keep working - the secret store rejecting a delete
    // is independent of the ledger's health.
    bool failRemovals = false;
    // Round 15 (exordy 4747312522 residual witness): writes fail while
    // reads and removals keep working - the secret store refusing the
    // escalating credential overwrite is an independent verb from the delete.
    bool failWrites = false;
    // Round 8 (finding 1 witness): stalls only the writes/reads, so the
    // test models a backend that serves an independent removal while an
    // earlier read hangs - the shape of concurrent D-Bus calls.
    bool holdOther = false;
};

static SavedAccount account(const QString &origin = "https://workspace.example")
{
    SavedAccount saved;
    saved.server = QUrl(origin);
    saved.project = projectId;
    saved.user = userId;
    saved.login = "synthetic-user";
    saved.projectName = "Synthetic project";
    return saved;
}

class SessionVaultTest final : public QObject {
    Q_OBJECT
private slots:
    void keyBindsCanonicalOriginProjectAndUser() {
        const auto key = SessionVault::accountId(QUrl("https://WORKSPACE.example:443/"), projectId, userId);
        QVERIFY(!key.isEmpty());
        QCOMPARE(key, SessionVault::accountId(QUrl("https://workspace.example"), projectId.toUpper(), userId));
        QVERIFY(key != SessionVault::accountId(QUrl("https://other.example"), projectId, userId));
        QVERIFY(key != SessionVault::accountId(QUrl("https://workspace.example:8443"), projectId, userId));
        QVERIFY(key != SessionVault::accountId(QUrl("https://workspace.example"), streamId, userId));
        QVERIFY(key != SessionVault::accountId(QUrl("https://workspace.example"), projectId, streamId));
        for (const auto &origin : {"http://workspace.example", "https://user:pass@workspace.example",
                                  "https://workspace.example/path", "https://workspace.example/?query=1"})
            QVERIFY(SessionVault::accountId(QUrl(origin), projectId, userId).isEmpty());
    }

    void savesOnlyMetadataToPrivateSettings() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        bool saved = false;
        QString failure;
        vault.save(account(), "synthetic-refresh-only-in-keychain", [&](QString error) { failure = error; saved = true; });
        QTRY_VERIFY(saved);
        QVERIFY2(failure.isEmpty(), qPrintable(failure));
        QCOMPARE(vault.accounts().size(), 1);
        QFile metadata(path);
        QVERIFY(metadata.open(QIODevice::ReadOnly));
        const auto data = metadata.readAll();
        QVERIFY(data.contains("synthetic-user"));
        QVERIFY(!data.contains("synthetic-refresh-only-in-keychain"));
        QVERIFY(!data.contains("refresh_token"));
        QVERIFY(!(metadata.permissions() & (QFileDevice::ReadGroup | QFileDevice::WriteGroup
            | QFileDevice::ReadOther | QFileDevice::WriteOther)));
        bool loaded = false;
        vault.load(vault.accounts().first().id, [&](SavedAccount value, QByteArray token, QString error) {
            QVERIFY(error.isEmpty());
            QCOMPARE(value.server, QUrl("https://workspace.example"));
            QCOMPARE(value.user, userId);
            QCOMPARE(token, QByteArray("synthetic-refresh-only-in-keychain"));
            loaded = true;
        });
        QTRY_VERIFY(loaded);
    }

    void keychainJobsNeverEnablePlaintextFallback() {
        QTemporaryDir directory;
        int jobs = 0;
        KeychainSessionSecretStore backend(nullptr, [&](QKeychain::Job *job) {
            ++jobs;
            QVERIFY(!job->insecureFallback());
            QTimer::singleShot(0, job, [job] {
                job->emitFinishedWithError(QKeychain::NoBackendAvailable, "Synthetic unavailable backend");
            });
        });
        SessionVault vault(directory.filePath("accounts.ini"), &backend);
        bool saved = false;
        vault.save(account(), "synthetic-refresh-never-plaintext", [&](QString error) {
            QVERIFY(!error.isEmpty()); saved = true;
        });
        QTRY_VERIFY(saved);
        QVERIFY(vault.accounts().isEmpty());
        bool read = false;
        backend.read("synthetic-key", [&](QByteArray token, SessionSecretStore::Error error) {
            QVERIFY(token.isEmpty());
            QCOMPARE(error, SessionSecretStore::Error::Unavailable);
            read = true;
        });
        QTRY_VERIFY(read);
        bool removed = false;
        backend.remove("synthetic-key", [&](SessionSecretStore::Error error) {
            QCOMPARE(error, SessionSecretStore::Error::Unavailable); removed = true;
        });
        QTRY_VERIFY(removed);
        QCOMPARE(jobs, 3);
        QFile metadata(directory.filePath("accounts.ini"));
        if (metadata.open(QIODevice::ReadOnly))
            QVERIFY(!metadata.readAll().contains("synthetic-refresh-never-plaintext"));
    }

    void startupAccountIsExplicitAndSurvivesMetadataReopen() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        int stored = 0;
        const auto first = account();
        const auto second = account("https://other.example");
        const auto id = SessionVault::accountId(first.server, first.project, first.user);
        vault.save(first, "synthetic-first", [&](QString error) { QVERIFY(error.isEmpty()); ++stored; });
        QTRY_COMPARE(stored, 1);
        QVERIFY(vault.currentAccountId().isEmpty());
        QVERIFY(vault.setCurrentAccountId(id).isEmpty());
        vault.save(second, "synthetic-second", [&](QString error) { QVERIFY(error.isEmpty()); ++stored; });
        QTRY_COMPARE(stored, 2);
        // Background credential persistence cannot select another startup owner.
        QCOMPARE(vault.currentAccountId(), id);
        const auto operations = backend.operations;
        SessionVault reopened(path, &backend);
        QCOMPARE(reopened.currentAccountId(), id);
        QCOMPARE(reopened.accounts().size(), 2);
        QCOMPARE(backend.operations, operations); // Metadata inspection reads no credential.
        QVERIFY(!reopened.setCurrentAccountId(QString(64, u'f')).isEmpty());
        QCOMPARE(reopened.currentAccountId(), id);
    }

    void invalidOrMissingStartupMarkerDoesNotChooseAnotherAccount() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        bool stored = false;
        vault.save(account(), "synthetic-token", [&](QString error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        for (const auto &invalid : {QString{}, QString(64, u'f'), QString("../accounts"), QString("not-an-id")}) {
            { QSettings metadata(path, QSettings::IniFormat); metadata.setValue("currentAccountId", invalid); metadata.sync(); }
            SessionVault reopened(path, &backend);
            QCOMPARE(reopened.accounts().size(), 1);
            QVERIFY(reopened.currentAccountId().isEmpty());
        }
    }

    void forgettingStartupAccountNeverFallsBackToAnotherIdentity() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        int stored = 0;
        vault.save(account(), "synthetic-first", [&](QString error) { QVERIFY(error.isEmpty()); ++stored; });
        vault.save(account("https://other.example"), "synthetic-second", [&](QString error) { QVERIFY(error.isEmpty()); ++stored; });
        QTRY_COMPARE(stored, 2);
        const auto id = SessionVault::accountId(account().server, projectId, userId);
        QVERIFY(vault.setCurrentAccountId(id).isEmpty());
        backend.hold = true;
        bool forgotten = false;
        vault.forget(id, [&](QString error) { QVERIFY(error.isEmpty()); forgotten = true; });
        QVERIFY(vault.currentAccountId().isEmpty());
        QVERIFY(!vault.setCurrentAccountId(id).isEmpty());
        QTRY_COMPARE(backend.pending.size(), size_t(1));
        backend.finish();
        QTRY_VERIFY(forgotten);
        SessionVault reopened(path, &backend);
        QCOMPARE(reopened.accounts().size(), 1);
        QVERIFY(reopened.currentAccountId().isEmpty());
    }

    void missingStartupCredentialClearsOnlyItsMarker() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        bool stored = false;
        vault.save(account(), "synthetic-token", [&](QString error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        const auto id = vault.accounts().first().id;
        QVERIFY(vault.setCurrentAccountId(id).isEmpty());
        backend.secrets.remove(id);
        bool loaded = false;
        vault.load(id, [&](SavedAccount, QByteArray secret, QString error) {
            QVERIFY(secret.isEmpty()); QVERIFY(!error.isEmpty()); loaded = true;
        });
        QTRY_VERIFY(loaded);
        QVERIFY(vault.currentAccountId().isEmpty());
        SessionVault reopened(path, &backend);
        QVERIFY(reopened.accounts().isEmpty());
        QVERIFY(reopened.currentAccountId().isEmpty());
    }

    void forgetFencesInFlightSaveAndSerializesDelete() {
        QTemporaryDir directory;
        MemorySecrets backend;
        backend.hold = true;
        SessionVault vault(directory.filePath("accounts.ini"), &backend);
        auto saved = account();
        saved.id = SessionVault::accountId(saved.server, saved.project, saved.user);
        bool writeDone = false, forgetDone = false;
        vault.save(saved, "synthetic-late-token", [&](QString) { writeDone = true; });
        QCOMPARE(backend.operations, QStringList{"write"});
        vault.forget(saved.id, [&](QString error) { QVERIFY(error.isEmpty()); forgetDone = true; });
        QCOMPARE(backend.operations.size(), 1);
        backend.finish();
        QTRY_VERIFY(writeDone);
        QTRY_COMPARE(backend.operations, (QStringList{"write", "remove"}));
        backend.finish();
        QTRY_VERIFY(forgetDone);
        QVERIFY(vault.accounts().isEmpty());
        QVERIFY(backend.secrets.isEmpty());
        SessionVault restarted(directory.filePath("accounts.ini"), &backend);
        QVERIFY(restarted.accounts().isEmpty());
    }

    void rejectsForgedOrTamperedMetadataOwnership() {
        QTemporaryDir directory;
        MemorySecrets backend;
        const auto path = directory.filePath("accounts.ini");
        SessionVault vault(path, &backend);
        auto forged = account();
        forged.id = SessionVault::accountId(QUrl("https://other.example"), projectId, userId);
        bool rejected = false;
        vault.save(forged, "synthetic-token", [&](QString error) { rejected = !error.isEmpty(); });
        QTRY_VERIFY(rejected);
        QVERIFY(backend.operations.isEmpty());
        bool saved = false;
        vault.save(account(), "synthetic-token", [&](QString error) { QVERIFY(error.isEmpty()); saved = true; });
        QTRY_VERIFY(saved);
        const auto id = vault.accounts().first().id;
        QVERIFY(vault.setCurrentAccountId(id).isEmpty());
        QSettings metadata(path, QSettings::IniFormat);
        metadata.beginWriteArray("accounts", 1);
        metadata.setArrayIndex(0);
        metadata.setValue("id", id);
        metadata.setValue("server", "https://other.example");
        metadata.setValue("project", projectId);
        metadata.setValue("user", userId);
        metadata.endArray();
        metadata.sync();
        SessionVault restarted(path, &backend);
        QVERIFY(restarted.accounts().isEmpty());
        QVERIFY(restarted.currentAccountId().isEmpty());
        const auto calls = backend.operations.size();
        bool loadRejected = false;
        restarted.load(id, [&](SavedAccount, QByteArray token, QString error) {
            QVERIFY(token.isEmpty()); loadRejected = !error.isEmpty();
        });
        QTRY_VERIFY(loadRejected);
        QCOMPARE(backend.operations.size(), calls);
    }

    void sequentialRotationKeepsNewestSecret() {
        QTemporaryDir directory;
        MemorySecrets backend;
        backend.hold = true;
        SessionVault vault(directory.filePath("accounts.ini"), &backend);
        int saves = 0;
        vault.save(account(), "synthetic-old-refresh", [&](QString error) { QVERIFY(error.isEmpty()); ++saves; });
        vault.save(account(), "synthetic-rotated-refresh", [&](QString error) { QVERIFY(error.isEmpty()); ++saves; });
        QCOMPARE(backend.operations.size(), 1);
        backend.finish();
        QTRY_COMPARE(backend.operations.size(), 2);
        backend.finish();
        QTRY_COMPARE(saves, 2);
        backend.hold = false;
        bool loaded = false;
        vault.load(vault.accounts().first().id, [&](SavedAccount, QByteArray token, QString error) {
            QVERIFY(error.isEmpty()); QCOMPARE(token, QByteArray("synthetic-rotated-refresh")); loaded = true;
        });
        QTRY_VERIFY(loaded);
    }
    void markReauthRequiredPersistsFlagAndLeavesEveryOtherAccountIntact() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        const auto idOf = [](const QString &origin) {
            return SessionVault::accountId(QUrl(origin), projectId, userId);
        };
        SavedAccount a = account("https://reauth-a.example");
        a.id = idOf("https://reauth-a.example");
        SavedAccount b = account("https://reauth-b.example");
        b.id = idOf("https://reauth-b.example");
        {
            SessionVault vault(metadata, &secrets);
            bool savedA = false;
            bool savedB = false;
            vault.save(a, "reauth-refresh-a", [&](const QString &error) { QVERIFY(error.isEmpty()); savedA = true; });
            vault.save(b, "reauth-refresh-b", [&](const QString &error) { QVERIFY(error.isEmpty()); savedB = true; });
            QTRY_VERIFY(savedA && savedB);
            const int writesAfterSaves = secrets.operations.size();
            QVERIFY(vault.markReauthRequired(a.id).isEmpty());
            // Flag on A only; B and the current marker stay addressable.
            bool sawA = false;
            bool sawB = false;
            for (const auto &row : vault.accounts()) {
                if (row.id == a.id) { QCOMPARE(row.reauthRequired, true); sawA = true; }
                if (row.id == b.id) { QCOMPARE(row.reauthRequired, false); sawB = true; }
            }
            QVERIFY(sawA && sawB);
            // The mark is ledger-only: no secret write, remove or wipe happened.
            QCOMPARE(secrets.operations.size(), writesAfterSaves);
            QCOMPARE(secrets.secrets.size(), 2);
        }
        // Survives an app restart (fresh vault over the same private file).
        SessionVault reopened(metadata, &secrets);
        QCOMPARE(reopened.accounts().size(), 2);
        bool sawA = false;
        bool sawB = false;
        for (const auto &row : reopened.accounts()) {
            if (row.id == a.id) { QCOMPARE(row.reauthRequired, true); sawA = true; }
            if (row.id == b.id) { QCOMPARE(row.reauthRequired, false); sawB = true; }
        }
        QVERIFY(sawA && sawB);
        QCOMPARE(secrets.secrets.size(), 2);
        QVERIFY(secrets.secrets.contains(a.id) && secrets.secrets.contains(b.id));
    }

    void restoreReauthorizedSessionClearsFlagAndStampsAuthorizedAt() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-restore.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        saved.authorizedAtMs = 1000;
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "reauth-refresh-restore", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        bool sawFlag = false;
        for (const auto &row : vault.accounts())
            if (row.id == saved.id) sawFlag = row.reauthRequired;
        QVERIFY(sawFlag);
        const auto before = QDateTime::currentMSecsSinceEpoch();
        QVERIFY(vault.restoreReauthorizedSession(saved.id).isEmpty());
        qint64 stamped = 0;
        bool cleared = false;
        for (const auto &row : vault.accounts()) {
            if (row.id != saved.id) continue;
            cleared = !row.reauthRequired;
            stamped = row.authorizedAtMs;
        }
        QVERIFY(cleared);
        QVERIFY(stamped > 1000);
        QVERIFY(stamped >= before && stamped <= QDateTime::currentMSecsSinceEpoch());
        SessionVault reopened(metadata, &secrets);
        bool persistedClear = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) persistedClear = !row.reauthRequired && row.authorizedAtMs == stamped;
        QVERIFY(persistedClear);
    }

    void reauthLedgerMetadataSurvivesRoundTrip() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-roundtrip.example");
        saved.expiresAtMs = Q_INT64_C(1893456000123);
        saved.authorizedAtMs = Q_INT64_C(1893000000456);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "reauth-refresh-roundtrip", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
        }
        SessionVault reopened(metadata, &secrets);
        QCOMPARE(reopened.accounts().size(), 1);
        const auto row = reopened.accounts().first();
        QCOMPARE(row.expiresAtMs, Q_INT64_C(1893456000123));
        QCOMPARE(row.authorizedAtMs, Q_INT64_C(1893000000456));
        QCOMPARE(row.reauthRequired, false);
    }

    void reauthLedgerOperationsRejectUnknownAccounts() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        MemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        const QString ghost(QString(QChar('f')).repeated(64));
        QVERIFY(!vault.markReauthRequired(ghost).isEmpty());
        QVERIFY(!vault.restoreReauthorizedSession(ghost).isEmpty());
        QVERIFY(vault.accounts().isEmpty());
        QVERIFY(secrets.operations.isEmpty());
    }

    void savingAnExistingAccountPreservesPersistedReauthLedger() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-save.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        saved.expiresAtMs = Q_INT64_C(1893456000123);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-first", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        // A later save built from identity fields only (fresh default ledger
        // values) must never erase the persisted reauth state.
        SavedAccount identityOnly = account("https://reauth-save.example");
        identityOnly.id = saved.id;
        bool resaved = false;
        vault.save(identityOnly, "refresh-second", [&](const QString &error) { QVERIFY(error.isEmpty()); resaved = true; });
        QTRY_VERIFY(resaved);
        bool marked = false;
        qint64 expiry = 0;
        for (const auto &row : vault.accounts())
            if (row.id == saved.id) { marked = row.reauthRequired; expiry = row.expiresAtMs; }
        QVERIFY2(marked, "save cleared the in-memory reauth mark");
        QCOMPARE(expiry, Q_INT64_C(1893456000123));
        SessionVault reopened(metadata, &secrets);
        bool persisted = false;
        qint64 persistedExpiry = 0;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) { persisted = row.reauthRequired; persistedExpiry = row.expiresAtMs; }
        QVERIFY2(persisted, "save cleared the persisted reauth mark");
        QCOMPARE(persistedExpiry, Q_INT64_C(1893456000123));
    }

    void inFlightSaveAndReauthMarkBothCommitWithoutSupersede() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-race.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-first", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        secrets.hold = true;
        QString saveError("not-called");
        vault.save(saved, "refresh-race", [&](const QString &error) { saveError = error; });
        QTRY_VERIFY(!secrets.pending.empty());
        // The mark lands while the secret write is still in flight.
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        secrets.finish();
        // Both operations commit: the save is not falsely reported as
        // superseded after its credential write already happened, and the
        // ledger mark survives the save's commit.
        QVERIFY2(saveError.isEmpty(), qPrintable(saveError.isEmpty() ? QString() : saveError));
        QCOMPARE(secrets.secrets.value(saved.id), QByteArray("refresh-race"));
        bool marked = false;
        for (const auto &row : vault.accounts())
            if (row.id == saved.id) marked = row.reauthRequired;
        QVERIFY(marked);
        secrets.hold = false;
        SessionVault reopened(metadata, &secrets);
        bool persistedMark = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) persistedMark = row.reauthRequired;
        QVERIFY(persistedMark);
    }

    void metadataWriteFailureKeepsPreviousLedgerFileIntact() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-transaction.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-transaction", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        QFile before(metadata);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray pristine = before.readAll();
        before.close();
        // Simulate the finding's window: the content sync succeeded but the
        // owner-only permission tightening failed afterwards.
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        QFile after(metadata);
        QVERIFY(after.open(QIODevice::ReadOnly));
        QCOMPARE(after.readAll(), pristine);
        after.close();
        bool marked = false;
        for (const auto &row : vault.accounts())
            if (row.id == saved.id) marked = row.reauthRequired;
        QVERIFY(!marked);
        vault.setFailMetadataPermissionsForTest(false);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        SessionVault reopened(metadata, &secrets);
        bool persisted = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) persisted = row.reauthRequired;
        QVERIFY(persisted);
    }

    void failedReplacementKeepsLedgerOnDisk() {
        // Round-2 findings 1/2: the Windows replace fallback used to remove the
        // live ledger before retrying; a failed retry then left no accounts.ini
        // at all. A failed publish must always leave the previous file.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-rename.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-rename", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        QFile before(metadata);
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray pristine = before.readAll();
        before.close();
        // Shape 2 first (with the pristine file still current): the first
        // rename fails and the retry fails too. The old fallback had already
        // deleted the live file here, losing every saved account; the
        // publish must instead leave the previous file intact.
        vault.setFailMetadataRenameForTest(2);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        QFile after(metadata);
        QVERIFY2(after.open(QIODevice::ReadOnly),
                 "failed replacement deleted the persisted account ledger");
        QCOMPARE(after.readAll(), pristine);
        after.close();
        bool marked = false;
        for (const auto &row : vault.accounts())
            if (row.id == saved.id) marked = row.reauthRequired;
        QVERIFY(!marked);
        // Crash shape: the process died between moving the live file aside
        // and promoting the staged one; the next startup must promote the
        // backup back instead of reporting an empty ledger.
        QVERIFY(QFile::rename(metadata, metadata + QStringLiteral(".bak")));
        QVERIFY(!QFile::exists(metadata));
        SessionVault recovered(metadata, &secrets);
        bool survived = false;
        for (const auto &row : recovered.accounts())
            if (row.id == saved.id) survived = true;
        QVERIFY2(survived, "startup did not recover the ledger from the move-aside backup");
        // Shape 1: the first rename fails but the fallback promotion succeeds
        // (Windows replace-existing-target path) - the new ledger publishes.
        vault.setFailMetadataRenameForTest(1);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataRenameForTest(0);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        SessionVault reopened(metadata, &secrets);
        bool persisted = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) persisted = row.reauthRequired;
        QVERIFY(persisted);
    }

    void failedRecoveryRenameKeepsBackupUntilNextStart() {
        // Round-3 finding: startup recovery ignored a failed backup
        // promotion, then opened (creating) an empty live ledger; a later
        // successful publish deleted the only backup and every saved account
        // was silently lost. Recovery must fail closed and preserve the
        // backup until a later startup can promote it.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-recovery.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-recovery", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // Crash shape: the process died between moving the live file aside
        // and promoting the staged one, so only the backup holds the ledger.
        QVERIFY(QFile::rename(metadata, metadata + QStringLiteral(".bak")));
        QVERIFY(!QFile::exists(metadata));
        // A transient lock blocks the recovery rename on this startup.
        SessionVault::setFailRecoveryRenameForTest(true);
        SessionVault blocked(metadata, &secrets);
        SessionVault::setFailRecoveryRenameForTest(false);
        // Fail closed: no empty live ledger may be created while the backup
        // holds the only complete copy - an empty live file is exactly what
        // the next successful publish would then delete the backup over.
        QVERIFY2(!QFile::exists(metadata),
                 "failed backup recovery opened an empty live ledger instead of failing closed");
        QVERIFY(QFile::exists(metadata + QStringLiteral(".bak")));
        QVERIFY(blocked.accounts().isEmpty());
        // The storage-error state refuses writes, so nothing can publish over
        // the unpromoted backup for the lifetime of this vault.
        QVERIFY(!blocked.markReauthRequired(saved.id).isEmpty());
        QVERIFY(QFile::exists(metadata + QStringLiteral(".bak")));
        // The next startup retries the promotion and recovers every account.
        SessionVault recovered(metadata, &secrets);
        bool survived = false;
        for (const auto &row : recovered.accounts())
            if (row.id == saved.id) survived = true;
        QVERIFY2(survived, "backup was not preserved for the next startup's recovery");
        QVERIFY(QFile::exists(metadata));
        QVERIFY(!QFile::exists(metadata + QStringLiteral(".bak")));
    }

    void stagedLedgerContentIsPrivateBeforeTightening() {
        // Round-2 finding 3: the staging file used to be rendered with the
        // umask's default permissions before the owner-only tightening ran.
        // The exposure is closed when neither the staging inode nor its
        // containing directory lets anyone beyond the owner reach the fresh
        // ledger mid-write - so use a directory-shaped profile dir and
        // verify no readable path exists at the moment content lands.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QDir profile = QDir(directory.path());
        QVERIFY(profile.mkdir(QStringLiteral("ledger")));
        // World-readable profile directory (POSIX 0755) - Qt6's Permission
        // enum is not laid out as POSIX mode bits, so this spells the intent
        // in Qt names: owner rwx, group r-x, other r-x.
        QVERIFY(QFile::setPermissions(profile.filePath(QStringLiteral("ledger")),
            QFileDevice::Permission(0x7000 | 0x0400 | 0x0100 | 0x0040 | 0x0010)));
        const auto metadata = profile.filePath(QStringLiteral("ledger/accounts.ini"));
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-staging.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-staging", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // The vault must have tightened its own private directory back.
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        const auto perms = vault.stagingPermissionsWithContentForTest();
        const bool filePrivate =
            (uint(perms) & ~uint(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) == 0;
        // The kernel's mode bits (not Qt's flag read-back) decide traversal.
        struct stat st {};
        QVERIFY(::stat(profile.filePath(QStringLiteral("ledger")).toLocal8Bit().constData(), &st) == 0);
        const bool dirPrivate = (uint(st.st_mode) & 0077u) == 0;
        QVERIFY2(filePrivate || dirPrivate,
                 qPrintable(QStringLiteral("staging ledger mode %1 inside directory mode %2 was readable beyond the owner")
                     .arg(uint(perms), 0, 8).arg(uint(st.st_mode & 0777u), 0, 8)));
    }

    void inFlightLoadReturnsLedgerCommittedMidRead() {
        // Round-2 findings 4/6: load() captured its account snapshot before
        // the secret read and returned it verbatim, so a mark or restore that
        // committed while the read was in flight stayed invisible. The load
        // must observe the ledger state as of read completion.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-loadrace.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-loadrace", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // Mark commits while the load's secret read is still in flight.
        secrets.hold = true;
        SavedAccount loadedMark;
        vault.load(saved.id, [&](const SavedAccount &row, const QByteArray &, const QString &) { loadedMark = row; });
        QTRY_VERIFY(!secrets.pending.empty());
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        secrets.finish();
        secrets.hold = false;
        QTRY_VERIFY(loadedMark.reauthRequired);
        // Restore commits while a later load's read is in flight.
        secrets.hold = true;
        SavedAccount loadedRestore;
        vault.load(saved.id, [&](const SavedAccount &row, const QByteArray &, const QString &) { loadedRestore = row; });
        QTRY_VERIFY(!secrets.pending.empty());
        QVERIFY(vault.restoreReauthorizedSession(saved.id).isEmpty());
        secrets.finish();
        secrets.hold = false;
        QTRY_VERIFY(!loadedRestore.reauthRequired);
        QVERIFY(loadedRestore.authorizedAtMs > 0);
    }

    void expiryUpdatePersistsAndSurvivesCredentialSave() {
        // Round-2 finding 5: save() inherits the ledger of an existing row, so
        // without an explicit seam an account's expiry could never be renewed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-expiry.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        saved.expiresAtMs = Q_INT64_C(1893456000123);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-expiry", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        QVERIFY(vault.markReauthRequired(saved.id).isEmpty());
        QVERIFY(vault.updateAccountExpiry(saved.id, Q_INT64_C(1900000000456)).isEmpty());
        QVERIFY(vault.updateAccountExpiry(QStringLiteral("00000000-0000-4000-8000-000000000000"), 1)
                    == tr("The saved account is no longer available."));
        auto rowOf = [&saved](const SessionVault &v) {
            for (const auto &row : v.accounts())
                if (row.id == saved.id) return row;
            return SavedAccount{};
        };
        // A later credential save must keep the renewed expiry and the mark.
        SavedAccount identityOnly = account("https://reauth-expiry.example");
        identityOnly.id = saved.id;
        bool resaved = false;
        vault.save(identityOnly, "refresh-expiry-2", [&](const QString &error) { QVERIFY(error.isEmpty()); resaved = true; });
        QTRY_VERIFY(resaved);
        QCOMPARE(rowOf(vault).expiresAtMs, Q_INT64_C(1900000000456));
        QVERIFY(rowOf(vault).reauthRequired);
        SessionVault reopened(metadata, &secrets);
        bool found = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) {
                found = true;
                QCOMPARE(row.expiresAtMs, Q_INT64_C(1900000000456));
                QVERIFY(row.reauthRequired);
            }
        QVERIFY(found);
    }

    void inFlightSaveCommitKeepsFailedExpiryMarkPending() {
        // exordy 4747707384/4747707389 (PR #1107 round 3): a credential save
        // that began before a failed reauth mark must not erase that mark
        // when it commits after it. The save carries pre-mark credentials,
        // so the requirement stays in force and gets durably recorded by the
        // recovery retry the save's healthy write already armed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-inflight-mark.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-before-mark", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // The save starts and its secret write is still in flight.
        secrets.hold = true;
        QString saveError("not-called");
        vault.save(saved, "refresh-crossing-mark", [&](const QString &error) { saveError = error; });
        QTRY_VERIFY(!secrets.pending.empty());
        // The expiry marking fails to persist while that save is in flight.
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // The save commits after the mark failed. Its healthy write may clear
        // a pending mark only when the save provably follows the requirement,
        // which this one does not: the mark must survive and be recorded.
        secrets.finish();
        QVERIFY2(saveError.isEmpty(), qPrintable(saveError));
        bool marked = false;
        QTRY_VERIFY_WITH_TIMEOUT(([&] { marked = false;
            for (const auto &row : vault.accounts())
                if (row.id == saved.id) marked = row.reauthRequired;
            return marked; })(), 2000);
        SessionVault reopened(metadata, &secrets);
        bool persisted = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) persisted = row.reauthRequired;
        QVERIFY2(persisted, "an in-flight save erased an unrecorded reauth requirement");
    }

    void failedExpiryMarkStillBlocksSavedTokenResumeAfterRestart() {
        // exordy 4747312522 (PR #1107 round 4): the pending gate for an
        // expiry mark whose ledger write failed lived only in memory, so a
        // vault restart silently let the saved refresh token resume an
        // account that was never reauthorized. The requirement must be
        // recorded durably; until it is, no saved-token resume may proceed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-restart.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-restart", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // The live vault already refuses the resume while the mark is pending.
        QString liveState("pending");
        bool liveResumable = false;
        vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            liveState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            liveResumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(liveState != QLatin1String("pending"), 2000);
        QVERIFY2(liveState == QLatin1String("refused") && !liveResumable,
                 "the live vault handed out the saved token despite the pending mark");
        // Restart: a fresh vault over the same directory must not let a saved
        // token resume an account whose requirement was never recorded.
        // Either the requirement is (re)recorded and the reported row carries
        // the flag, or the resume is refused outright.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        bool reopenMarked = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty();
            reopenMarked = row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!(reopenState == QLatin1String("clean") && reopenResumable && !reopenMarked),
                 "a restart lost the unrecorded reauth requirement: the saved token resumed silently");
        // The requirement ends up durably recorded without any extra push.
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (const auto &row : reopened.accounts())
                if (row.id == saved.id) return row.reauthRequired;
            return false;
        })(), 2000);
    }

    void failedExpiryIntentJournalIsDurableAndPrunedOnCompletion() {
        // Companion witness: the durable intent record is the restart bridge.
        // It appears when the ledger mark fails, it blocks load() even if the
        // retry never got a healthy write, and completing the reauthorization
        // retires it for good.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto intents = directory.filePath("accounts-reauth-intents.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-intent.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-intent", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            vault.setFailMetadataPermissionsForTest(false);
        }
        QVERIFY2(QFileInfo::exists(intents), "a failed mark recorded no durable intent");
        {
            SessionVault reopened(metadata, &secrets);
            QString state("pending");
            bool resumable = false;
            reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
                state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumable = !token.isEmpty() && !row.reauthRequired;
            });
            QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
            QVERIFY2(!resumable, "the durable intent did not gate the restarted resume");
            // Completing the reauthorization clears the ledger mark, the
            // pending state and the intent journal together.
            QVERIFY(reopened.restoreReauthorizedSession(saved.id).isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(intents) == false, 2000);
            SessionVault finalVault(metadata, &secrets);
            QString state2("pending");
            bool marked = true;
            finalVault.load(saved.id, [&](SavedAccount row, QByteArray, QString error) {
                state2 = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                marked = row.reauthRequired;
            });
            QTRY_VERIFY_WITH_TIMEOUT(state2 != QLatin1String("pending"), 2000);
            QCOMPARE(state2, QStringLiteral("clean"));
            QVERIFY(!marked);
        }
    }

    void pendingMarkRetrySurvivesVaultDestroyedByAccountsChanged() {
        // exordy 4747707393 (PR #1107 round 3): a successful pending-mark
        // retry emits accountsChanged, whose receiver can destroy the vault.
        // The retry loop must recheck its guarded pointer before touching
        // the next pending id instead of dereferencing the cleared QPointer.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount first = account("https://pending-destroy-a.example");
        first.id = SessionVault::accountId(first.server, projectId, userId);
        SavedAccount second = account("https://pending-destroy-b.example");
        second.id = SessionVault::accountId(second.server, projectId, userId);
        auto *vault = new SessionVault(metadata, &secrets);
        bool stored = false;
        vault->save(first, "refresh-destroy-a", [&](const QString &error) { QVERIFY(error.isEmpty()); });
        vault->save(second, "refresh-destroy-b", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // Two accounts carry failed marks, so the retry loop still has a
        // next iteration while the first success is announced.
        vault->setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault->markReauthRequired(first.id).isEmpty());
        QVERIFY(!vault->markReauthRequired(second.id).isEmpty());
        vault->setFailMetadataPermissionsForTest(false);
        // The consumer destroys the vault from the first successful mark's
        // announcement, exactly inside the retry loop.
        bool destroyed = false;
        QObject::connect(vault, &SessionVault::accountsChanged, this, [vault, &destroyed] {
            if (destroyed) return;
            destroyed = true;
            delete vault;
        });
        // setCurrentAccountId is a healthy write that re-arms the recording
        // attempt without emitting accountsChanged itself.
        QVERIFY(vault->setCurrentAccountId(second.id).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(destroyed, 2000);
        // The recorded mark was committed before its announcement, so the
        // ledger on disk kept it although the vault died inside the retry
        // loop. Which account the loop records first is QSet iteration order
        // (process-randomized); exactly one mark survives and the other
        // simply stays pending for a later process.
        SessionVault reopened(metadata, &secrets);
        bool persistedFirst = false;
        bool persistedSecond = false;
        for (const auto &row : reopened.accounts()) {
            if (row.id == first.id) persistedFirst = row.reauthRequired;
            if (row.id == second.id) persistedSecond = row.reauthRequired;
        }
        QVERIFY2(persistedFirst != persistedSecond,
                 "the retry loop lost or duplicated the recorded mark");
    }

    void symlinkedIntentJournalBlocksSavedTokenResume() {
        // exordy 4749671536 (PR #1107 round 5): the symlink branch set the
        // storage error but left the loaded accounts in place, and load()
        // never consulted that error - a planted journal link blocked
        // nothing, a restarted vault resumed the saved token as usual.
        // An unreadable journal must fail closed exactly like a corrupt
        // ledger: no row may resume while its storage state is suspect.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto intents = directory.filePath("accounts-reauth-intents.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-symlink.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-symlink", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            vault.setFailMetadataPermissionsForTest(false);
        }
        QVERIFY(QFileInfo::exists(intents));
        const auto decoy = directory.filePath("intent-decoy.ini");
        QVERIFY(QFile::copy(intents, decoy));
        QVERIFY(QFile::remove(intents));
        QVERIFY(QFile::link(decoy, intents));
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(state == QLatin1String("refused") && !resumable,
                 "a symlinked intent journal let the saved token resume without reauthorization");
    }

    void failedForgetKeepsReauthIntentDurable() {
        // exordy 4749671541 (PR #1107 round 5): forget() retired the durable
        // intent before the queued ledger row and secret removals ran, so a
        // failed removal (or a crash between the two) left the unmarked row
        // and its credential on disk with no journal behind - a restart then
        // resumed it silently. The intent survives until the account and its
        // credential can no longer be resumed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto intents = directory.filePath("accounts-reauth-intents.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-forget.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-forget", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            // The forget fails on BOTH halves: the ledger write keeps the row
            // on disk and the secret store stays Unavailable, so the account
            // is fully resumable again after this vault dies.
            secrets.failure = SessionSecretStore::Error::Unavailable;
            QString forgetState("pending");
            vault.forget(saved.id, [&](const QString &error) {
                forgetState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            });
            QTRY_VERIFY_WITH_TIMEOUT(forgetState != QLatin1String("pending"), 2000);
            QVERIFY2(forgetState == QLatin1String("refused"),
                     "the forget reported success although both removals failed");
            QVERIFY2(QFileInfo::exists(intents),
                     "a failed forget retired the durable intent before the row was removed");
            // The credential survived the failed removal, so a restarted
            // vault CAN read it again - the only thing that may stop the
            // resume is the durable intent itself.
            secrets.failure = SessionSecretStore::Error::None;
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "a restart resumed an unmarked row whose forget had failed");
    }

    void restoreFailureKeepsReauthRequirementIntact() {
        // exordy 4749671545 (PR #1107 round 5): retirement is part of the
        // restore - a journal that refuses the write surfaces as an error,
        // never a silent success. Round 6 (exordy 4749826205/4749826213)
        // inverted the two durable writes so no crash state can erase the
        // gate: the ledger restoration commits FIRST, so when the retirement
        // fails the reauthorization is already durable. The error still
        // surfaces (this test's core contract), but the completed restoration
        // is never rolled back - the journal residue resolves at the next
        // startup (reauthRestoreRetirementFailureResolvesOnNextStartup), and a
        // retry while the journal recovers cleans it immediately.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto intents = directory.filePath("accounts-reauth-intents.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-restore.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-restore", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            vault.setFailMetadataPermissionsForTest(false);
            QVERIFY(QFileInfo::exists(intents));
            QTest::qWait(5); // keep the restore's authorization stamp strictly after the requirement
            vault.setFailReauthIntentWriteForTest(true);
            QVERIFY2(!vault.restoreReauthorizedSession(saved.id).isEmpty(),
                     "restore reported success although it could not retire the durable intent");
            // The restoration committed, so the account is legitimately
            // resumable - the failed retirement leaves residue, not a revoked
            // reauthorization (round-6 ordering; the residue cannot re-gate).
            QString resumedState("pending");
            bool resumedOk = false;
            vault.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
                resumedState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumedOk = !token.isEmpty() && !row.reauthRequired;
            });
            QTRY_VERIFY_WITH_TIMEOUT(resumedState != QLatin1String("pending"), 2000);
            QVERIFY2(resumedState == QLatin1String("clean") && resumedOk,
                     "a failed journal retirement rolled back a durably committed reauthorization");
            // Retrying the restore once the journal accepts writes again
            // retires the residue for good: journal gone, restart resumes
            // cleanly with no mark on the row.
            vault.setFailReauthIntentWriteForTest(false);
            QVERIFY(vault.restoreReauthorizedSession(saved.id).isEmpty());
            QVERIFY(!QFileInfo::exists(intents));
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool marked = true;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            marked = row.reauthRequired || token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QCOMPARE(state, QStringLiteral("clean"));
        QVERIFY2(!marked, "a completed restore left a reauth requirement behind");
    }

    void reauthRestoreCrashMidCommitKeepsDurableGate() {
        // exordy 4749826205/4749826213 (PR #1107 round 6): the restore retired
        // the durable intent BEFORE committing the ledger. A process crash in
        // that window left neither record behind - the row unmarked, the
        // journal empty - so a restart silently handed the saved token back
        // although no reauthorization ever completed. The durable gate must
        // stand until the ledger restoration itself is durable.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-crash.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-crash", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        QTest::qWait(5);
        const auto requirementStamp = QDateTime::currentMSecsSinceEpoch();
        QTest::qWait(5); // the restore's authorization stamp must be strictly after the requirement's
        vault.setCrashReauthRestoreForTest(true);
        vault.restoreReauthorizedSession(saved.id); // dies mid-restore, after its first durable step
        vault.setCrashReauthRestoreForTest(false);
        // A restarted vault may only hand the saved token back when the
        // durable row itself proves the restore completed (its authorization
        // stamp moved past the moment the requirement appeared). An unmarked
        // row at the pre-restore stamp means the requirement was erased.
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        qint64 authorizedAtMs = -1;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
            authorizedAtMs = row.authorizedAtMs;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable || authorizedAtMs > requirementStamp,
                 "a crash mid-restore erased the durable reauth requirement: the saved token resumed anyway");
    }

    void reauthRestoreRetirementFailureResolvesOnNextStartup() {
        // exordy 4749826213 (PR #1107 round 6), counterpart: once the ledger
        // restoration has committed, the commit itself is the durable proof of
        // the completed reauthorization. A journal that refuses the retirement
        // still surfaces as an error (round-5 contract), but its residue must
        // NOT reimpose "Sign in again" on the next startup - the fresh vault
        // reconciles the stale entry against the committed row.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-residue.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-residue", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            vault.setFailMetadataPermissionsForTest(false);
            QTest::qWait(5); // the restore's authorization stamp must be strictly after the requirement's
            vault.setFailReauthIntentWriteForTest(true);
            QVERIFY(!vault.restoreReauthorizedSession(saved.id).isEmpty());
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool marked = true;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            marked = row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(state == QLatin1String("clean") && !marked,
                 "journal residue left a completed reauthorization behind a false 'Sign in again' gate");
    }

    void failedExpiryIntentWriteDestroysUnrecordableCredential() {
        // exordy 4747312522 residual (PR #1107 round 6): when EVERY durable
        // channel rejects writes, the requirement can never be
        // durably recorded - and once storage recovered, the saved token
        // resumed as if nothing had happened. If the requirement cannot be
        // recorded, the resume it exists to gate must become impossible: the
        // saved credential is destroyed, so no later process can hand it out.
        // Round 15: the tombstone channel joined the durable set - the
        // destruction only becomes reachable when it refuses too.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-unrecordable.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-unrecordable", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(!secrets.secrets.contains(saved.id), 2000);
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "an unrecordable requirement silently unlocked the saved token once storage recovered");
    }

    void failedFallbackRemovalRetriesUntilTheRequirementIsRecorded() {
        // exordy 4747312522 residual (PR #1107 round 10): a failed fallback
        // credential removal rearmed nothing - the healthy-write re-record
        // rides only on successful metadata writes, which never arrive while
        // the ledger itself is broken. So once storage healed, the mark was
        // still unrecorded, the credential survived the failed removal, and
        // a restart resumed the account the requirement exists to gate.
        // The removal failure must keep re-attempting the whole record path
        // (ledger mark, then intent journal, then removal) until one of the
        // three durable outcomes lands.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-removal-retry.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-removal-retry", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // All four escape routes fail at once: ledger, journal,
            // tombstone channel, removal (round 15: with the tombstone
            // writable the mark would land there and no removal would ever
            // run - this witness pins the removal ladder, so the shadow
            // channel is denied too until the heal).
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            secrets.failRemovals = true;
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            // In-process the gate already holds: the resume is refused.
            QString state("pending");
            bool resumable = false;
            vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
                state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumable = !token.isEmpty();
            });
            QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
            QVERIFY2(!resumable,
                     "the in-process pending gate must already refuse the saved token");
            // Storage heals. No further healthy write ever comes from the
            // controller - the retry must come from the vault itself.
            vault.setFailMetadataPermissionsForTest(false);
            vault.setFailReauthIntentWriteForTest(false);
            vault.setFailTombstoneWriteForTest(false);
            secrets.failRemovals = false;
            const auto markedRow = [&saved](const SessionVault &v) {
                for (const auto &row : v.accounts())
                    if (row.id == saved.id) return row.reauthRequired;
                return false;
            };
            QTRY_VERIFY_WITH_TIMEOUT(markedRow(vault), 8000);
        }
        // Restart: the requirement stands on disk, so the reopened vault
        // carries the gate (a flagged row blocking the saved-token resume
        // is pinned by ControllerSessionsTest).
        MemorySecrets reopenedSecrets;
        SessionVault reopened(metadata, &reopenedSecrets);
        bool markedAfterRestart = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) markedAfterRestart = row.reauthRequired;
        QVERIFY2(markedAfterRestart,
                 "the retried mark never became durable: a restart could resume the expired account");
    }

    void restartBeforeReRecordLadderCannotResumeAfterTotalWriteFailure() {
        // exordy 4747312522 residual (PR #1107 round 13): the round-10 retry
        // rides an in-process timer, so a restart before its first tick lost
        // the requirement entirely - the ledger, the journal and the removal
        // had all failed, nothing on disk remembered the gate, and the
        // reopened vault handed the expired credential back. The escalation
        // must not wait on the ladder: a failed removal voids the credential
        // through the write path IMMEDIATELY - remove and write are
        // independent store verbs, so a keyring that denies the delete can
        // still accept the update, and a voided credential authenticates
        // nothing in any later process even if this one dies before any tick.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-restart-race.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-restart-race", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // Total failure: ledger, intent journal, tombstone channel and
            // removal all refuse (round 15: the void escalation - this
            // test's mechanism - is only reachable when the tombstone
            // refuses too).
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            secrets.failRemovals = true;
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            // The failed removal escalates to an immediate overwrite void,
            // not to a deferred ladder that a restart could outrun.
            QTRY_VERIFY_WITH_TIMEOUT(
                secrets.secrets.contains(saved.id) && secrets.secrets.value(saved.id).isEmpty(), 2000);
        }
        // Restart before any ladder tick, with storage healed.
        secrets.failRemovals = false;
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "a restart before the delayed retry resumed a credential no medium had recorded");
    }

    void failedCredentialVoidStillRecordsRequirementAfterMediaRecover() {
        // exordy 4747312522 residual (PR #1107 round 15): the failed removal
        // escalates to an immediate credential void through the write path -
        // and that OVERWRITE can itself fail (a keyring refusing both the
        // delete and the update). The failure branch must not silently drop
        // the requirement: it re-arms the record ladder, so once any medium
        // heals the mark becomes durable and no later restart resumes the
        // gated account. Pinned here for the first time - every earlier
        // witness ran with the void write succeeding.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-void-recover.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-void-recover", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // Every medium refuses: ledger, intent journal, tombstone
            // channel, removal AND the escalating credential overwrite -
            // nothing at all can record or neutralize the requirement.
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            secrets.failRemovals = true;
            secrets.failWrites = true;
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            // The overwrite attempts really happened (both removal copies
            // escalate), and every one of them failed.
            QTRY_VERIFY_WITH_TIMEOUT(
                secrets.operations.count(QLatin1String("remove")) >= 2
                    && secrets.operations.count(QLatin1String("write")) >= 3,
                2000);
            QVERIFY2(!secrets.secrets.value(saved.id).isEmpty(),
                     "a failing overwrite must leave the credential intact in this shape");
            // The failed overwrite re-armed the ladder, and the in-process
            // gate refuses the resume meanwhile.
            QString state("pending");
            bool resumable = false;
            vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
                state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumable = !token.isEmpty();
            });
            QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
            QVERIFY2(!resumable,
                     "the in-process pending gate must refuse while the requirement is unrecordable");
            // Every medium heals. The re-armed ladder re-runs the full
            // cascade, so the mark lands durably without any outside write.
            vault.setFailMetadataPermissionsForTest(false);
            vault.setFailReauthIntentWriteForTest(false);
            secrets.failRemovals = false;
            secrets.failWrites = false;
            const auto markedRow = [&saved](const SessionVault &v) {
                for (const auto &row : v.accounts())
                    if (row.id == saved.id) return row.reauthRequired;
                return false;
            };
            QTRY_VERIFY_WITH_TIMEOUT(markedRow(vault), 8000);
        }
        // Restart after the recovery: the requirement stands on disk, so a
        // reopened vault carries the gate exactly like every other durable
        // recording path.
        MemorySecrets reopenedSecrets;
        reopenedSecrets.secrets = secrets.secrets;
        SessionVault reopened(metadata, &reopenedSecrets);
        bool markedAfterRestart = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) markedAfterRestart = row.reauthRequired;
        QVERIFY2(markedAfterRestart,
                 "the failed overwrite never re-armed the record path: a restart could resume the gated account");
    }

    void tombstoneChannelGatesRestartWhenJournalRefuses() {
        // exordy 4747312522 residual (PR #1107 round 15): the failed removal
        // escalates to a credential void - and the void can itself fail. When
        // the keyring denies BOTH verbs and the ledger and the QSettings
        // journal both refuse the mark, the requirement must still land on a
        // durable medium BEFORE this process can die: the raw tombstone file
        // beside the ledger is that independent channel. A restart then
        // re-arms the gate from disk and the saved credential never resumes.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-tombstone-restart.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-tombstone-restart", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // Ledger and journal refuse; the keyring refuses both the delete
            // and the void write, so neutralization is impossible too - only
            // the tombstone channel can still record the requirement.
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            secrets.failRemovals = true;
            secrets.failWrites = true;
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            QString state("pending");
            bool resumable = false;
            vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
                state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumable = !token.isEmpty();
            });
            QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
            QVERIFY2(!resumable, "the in-process gate must refuse while the mark is unpersisted");
        }
        // Restart while the ledger is STILL refusing writes (the seam is
        // per-instance, so the fresh vault re-arms it before the event loop
        // starts the healthy-write retry): the tombstone is the only medium
        // that remembers the requirement, and it must gate the resume on its
        // own, in a process that never saw the failure.
        secrets.failRemovals = false;
        secrets.failWrites = false;
        SessionVault reopened(metadata, &secrets);
        reopened.setFailMetadataPermissionsForTest(true);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "journal failure plus failed void left the requirement unrecordable across restart");
    }

    void tombstoneChannelFailureFallsBackToVoidAndHealsDurably() {
        // Round-15 terminal shape: the tombstone channel refuses too - no
        // durable medium exists and the keyring denies both verbs, so
        // nothing on disk can record or neutralize the requirement. The
        // pending gate is the terminal fail-closed state for THIS process,
        // the escalation still runs, and the ladder must promote the
        // requirement the moment the storage heals.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-tombstone-fail.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-tombstone-fail", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            secrets.failRemovals = true;
            secrets.failWrites = true;
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            QString state("pending");
            bool resumable = false;
            vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
                state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                resumable = !token.isEmpty();
            });
            QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
            QVERIFY2(!resumable, "the pending gate is the terminal fail-closed while no medium exists");
            // Heal every channel: the re-record ladder's next tick lands the
            // durable ledger mark - the requirement is not left pending forever.
            vault.setFailMetadataPermissionsForTest(false);
            vault.setFailReauthIntentWriteForTest(false);
            vault.setFailTombstoneWriteForTest(false);
            secrets.failRemovals = false;
            secrets.failWrites = false;
            const auto marked = [&saved](const SessionVault &v) {
                for (const auto &row : v.accounts())
                    if (row.id == saved.id) return row.reauthRequired;
                return false;
            };
            QTRY_VERIFY_WITH_TIMEOUT(marked(vault), 15000);
        }
        // Restart after the recovery: the ledger row carries the mark, so the
        // gate survives exactly like every other durable recording path.
        MemorySecrets reopenedSecrets;
        reopenedSecrets.secrets = secrets.secrets;
        SessionVault reopened(metadata, &reopenedSecrets);
        bool markedAfterRestart = false;
        for (const auto &row : reopened.accounts())
            if (row.id == saved.id) markedAfterRestart = row.reauthRequired;
        QVERIFY2(markedAfterRestart,
                 "a healed storage must promote the terminal-pending requirement durably");
    }

    void failedTombstoneRewritePreservesOtherAccountsRequirement() {
        // exordy 4777341816/4777341831 (PR #1107 round 16): the tombstone can
        // be the ONLY durable record of a requirement (journal-refused mark).
        // The old rewrite truncated the file first and deleted it when the
        // write failed, so a failed tombstone rewrite while a DIFFERENT
        // account moved erased the first account's only record - a restart
        // then resumed the saved token the gate protects. Every publish
        // failure must leave the previous bytes untouched.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto tombstonePath = directory.filePath("accounts-reauth-tombstones.lst");
        MemorySecrets secrets;
        SavedAccount kept = account("https://reauth-tombstone-kept.example");
        kept.id = SessionVault::accountId(kept.server, projectId, userId);
        SavedAccount churn = account("https://reauth-tombstone-churn.example");
        churn.id = SessionVault::accountId(churn.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(kept, "refresh-kept", [&](const QString &error) { QVERIFY(error.isEmpty()); });
            vault.save(churn, "refresh-churn", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // kept's requirement lands only on the tombstone: the ledger and
            // the journal refuse and the keyring denies both verbs, so the
            // raw channel is its sole durable medium (round-15 shape).
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            secrets.failRemovals = true;
            secrets.failWrites = true;
            QVERIFY(!vault.markReauthRequired(kept.id).isEmpty());
            QFile tombstone(tombstonePath);
            QVERIFY(tombstone.open(QIODevice::ReadOnly));
            const QByteArray recorded = tombstone.readAll();
            tombstone.close();
            QVERIFY2(recorded.contains(kept.id.toUtf8()),
                     "the round-15 channel must hold kept's entry before the rewrite");
            // churn is marked while the tombstone publish fails mid-write:
            // churn itself gets neutralized by the now-healthy keyring, but
            // the FAILED rewrite must not touch what kept's line lives in.
            secrets.failRemovals = false;
            secrets.failWrites = false;
            vault.setFailTombstoneCommitForTest(true);
            (void)vault.markReauthRequired(churn.id);
            QVERIFY2(tombstone.open(QIODevice::ReadOnly),
                     "a failed tombstone rewrite left no tombstone at all: another account's only durable requirement is gone");
            const QByteArray preserved = tombstone.readAll();
            tombstone.close();
            QVERIFY2(preserved.contains(kept.id.toUtf8()),
                     "a failed tombstone rewrite erased another account's only durable requirement");
            vault.setFailTombstoneCommitForTest(false);
            QTRY_VERIFY_WITH_TIMEOUT(!secrets.secrets.contains(churn.id), 8000);
        }
        // Restart with the ledger still refusing writes: kept's gate must
        // still exist on disk, so the saved token stays unresumable.
        SessionVault reopened(metadata, &secrets);
        reopened.setFailMetadataPermissionsForTest(true);
        QString state("pending");
        bool resumable = false;
        reopened.load(kept.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "restart after a failed tombstone rewrite resumed the account the gate protects");
    }

    void failedCredentialOverwriteCannotResumeAfterRestart() {
        // exordy 4747312522 (round-17 residual claim: "a failed credential
        // overwrite can still permit saved-token resume after restart").
        // Hostile row 1: the requirement is durably recorded (ledger refuses,
        // the intent journal takes it), then the credential overwrite fails
        // outright at the secret store. The failed overwrite must not erase
        // the requirement from any durable channel, and a restarted vault
        // with healed storage must still refuse the saved-token resume.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://overwrite-resume.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // The overwrite: a fresh credential save whose store write fails.
        secrets.failWrites = true;
        bool overwriteDone = false;
        QString overwriteError("pending");
        vault.save(saved, "refresh-rotated", [&](const QString &error) { overwriteError = error; overwriteDone = true; });
        QTRY_VERIFY(overwriteDone);
        QVERIFY(!overwriteError.isEmpty());
        secrets.failWrites = false;
        // In-process the gate still holds over the stored token.
        QString liveState("pending");
        bool liveResumable = false;
        vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            liveState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            liveResumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(liveState != QLatin1String("pending"), 2000);
        QVERIFY2(liveState == QLatin1String("refused") && !liveResumable,
                 "a failed credential overwrite let the saved token resume in-process");
        // Restart with healed storage: the resume stays impossible.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "failed credential overwrite let the saved token resume after restart");
    }

    void failedLedgerCommitAfterOverwriteCannotResumeAfterRestart() {
        // Companion hostile row: the overwrite write SUCCEEDS on the secret
        // store but the ledger commit behind it refuses, so the vault never
        // retires the requirement. The stale ledger plus the newer stored
        // credential must not combine into an ungated resume after restart.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://overwrite-commit.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // Overwrite lands on the store, but its ledger commit refuses.
        vault.setFailMetadataPermissionsForTest(true);
        bool overwriteDone = false;
        QString overwriteError("pending");
        vault.save(saved, "refresh-rotated", [&](const QString &error) { overwriteError = error; overwriteDone = true; });
        QTRY_VERIFY(overwriteDone);
        QVERIFY(!overwriteError.isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // Restart with healed storage: the requirement re-arms from the
        // durable intent record; the rotated token never resumes ungated.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "a refused ledger commit after the overwrite ungated the restarted resume");
    }

    void failedOverwriteWithTombstoneHeldRequirementCannotResumeAfterRestart() {
        // exordy 4747312522 (round-19 hostile row: "the two new tests let the
        // intent journal succeed; they do not cover failure of the tombstone
        // and all other durable paths"). Row A: the ledger AND the intent
        // journal refuse the requirement, so the raw tombstone channel is its
        // only durable home. Then the credential overwrite fails outright at
        // the store. The failed overwrite must not disturb the tombstone-held
        // requirement: in-process and after a restart with healed storage the
        // saved-token resume stays impossible.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://tombstone-hold.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        // The overwrite fails outright at the secret store.
        secrets.failWrites = true;
        bool overwriteDone = false;
        QString overwriteError("pending");
        vault.save(saved, "refresh-rotated", [&](const QString &error) { overwriteError = error; overwriteDone = true; });
        QTRY_VERIFY(overwriteDone);
        QVERIFY(!overwriteError.isEmpty());
        secrets.failWrites = false;
        // In-process the tombstone-held requirement still gates the resume.
        QString liveState("pending");
        bool liveResumable = false;
        vault.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            liveState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            liveResumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(liveState != QLatin1String("pending"), 2000);
        QVERIFY2(liveState == QLatin1String("refused") && !liveResumable,
                 "a failed overwrite ungated a resume whose requirement lives only in the tombstone");
        // Restart with healed storage: the tombstone re-arms the gate.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "a tombstone-held requirement with a failed overwrite resumed the saved token after restart");
    }

    void failedLedgerCommitWithTombstoneHeldRequirementCannotResumeAfterRestart() {
        // Round-19 row B (same exordy claim): the tombstone channel holds the
        // requirement and then the overwrite lands on the store while its
        // ledger commit is refused. The stale ledger row carries no
        // reauthRequired and no advanced sequence, so the retired verdict must
        // NOT read the commit failure as satisfaction: the restarted vault
        // still refuses the ungated resume from the tombstone record.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://tombstone-commit.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        // The overwrite write succeeds on the store; its ledger commit refuses.
        vault.setFailMetadataPermissionsForTest(true);
        bool overwriteDone = false;
        QString overwriteError("pending");
        vault.save(saved, "refresh-rotated", [&](const QString &error) { overwriteError = error; overwriteDone = true; });
        QTRY_VERIFY(overwriteDone);
        QVERIFY(!overwriteError.isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        // Restart with healed storage: the tombstone gate survives the
        // half-committed overwrite.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "a refused ledger commit after the overwrite ungated the tombstone-held requirement");
    }

    void allDurablePathsDeadWithFailedOverwriteLeavesNothingToResume() {
        // Round-19 row C (same exordy claim, "all other durable paths"):
        // ledger, intent journal AND tombstone all refuse, so the requirement
        // can never become durable anywhere and the vault must destroy the
        // saved credential best effort (the removal itself still succeeds).
        // Then the overwrite also fails at the store, so nothing is re-stored:
        // after restart there is simply no saved token to resume.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://all-dead.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false);
        // The best-effort destruction ran: the gated credential is gone.
        QTRY_VERIFY_WITH_TIMEOUT(!secrets.secrets.contains(saved.id)
                                     || secrets.secrets.value(saved.id).isEmpty(), 2000);
        // The overwrite also fails at the store: nothing replaces the token.
        secrets.failWrites = true;
        bool overwriteDone = false;
        QString overwriteError("pending");
        vault.save(saved, "refresh-rotated", [&](const QString &error) { overwriteError = error; overwriteDone = true; });
        QTRY_VERIFY(overwriteDone);
        QVERIFY(!overwriteError.isEmpty());
        secrets.failWrites = false;
        // Restart with healed storage: no durable requirement is needed -
        // the credential itself never survived the unrecordable requirement.
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "total durable-path failure plus a failed overwrite left a resumable saved token");
    }

    void deadStoreVerbsWithAllDurableChannelsDeadCannotResumeAfterRestart() {
        // Round-20 row (same exordy claim, "a failed credential overwrite"):
        // ledger, journal AND tombstone all refuse and BOTH store verbs fail
        // too: the removals refuse and the voiding overwrite refuses as well.
        // The requirement is unrecordable and the credential is unvoidable in
        // this process. Witness: the in-process resume stays refused (the
        // pending-mark gate), and a restart after the process dies BEFORE the
        // first 3 s re-record ladder tick, on healed storage, must not hand
        // the saved token back either.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://store-dead.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-original", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // The keyring refuses BOTH verbs; the three durable file channels
            // refuse too - the requirement cannot become durable anywhere and
            // the stored credential cannot be destroyed or voided.
            secrets.failRemovals = true;
            secrets.failWrites = true;
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
            // Both store verbs were attempted: the two removal copies and
            // the voiding overwrite (plus the original save's write).
            QTRY_VERIFY_WITH_TIMEOUT(
                ([&]{ int writes = 0, removes = 0;
                      for (const auto &op : secrets.operations) {
                          if (op == QLatin1String("write")) ++writes;
                          if (op == QLatin1String("remove")) ++removes;
                      }
                      return removes >= 2 && writes >= 2; })(), 2000);
            // The credential is untouched on the store: removal and void both
            // failed - the resume gate must hold in this process the whole time.
            QVERIFY(secrets.secrets.value(saved.id) == QByteArray("refresh-original"));
            QString liveState("pending");
            bool liveResumable = false;
            vault.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
                liveState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                liveResumable = !token.isEmpty() && !row.reauthRequired;
            });
            QTRY_VERIFY_WITH_TIMEOUT(liveState != QLatin1String("pending"), 2000);
            QVERIFY2(liveState == QLatin1String("refused") && !liveResumable,
                     "in-process resume ran while the requirement was pending-marked");
            // The burn landed in this process: the durable row is gone before
            // any restart could observe it.
            QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(metadata), 2000);
        }
        // The process died before the first ladder tick (the timer is bound to
        // the vault object). The machine heals completely, then restarts.
        secrets.failRemovals = false;
        secrets.failWrites = false;
        SessionVault reopened(metadata, &secrets);
        QString reopenState("pending");
        bool reopenResumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            reopenState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            reopenResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(reopenState != QLatin1String("pending"), 2000);
        QVERIFY2(!reopenResumable,
                 "all-durable-dead with both store verbs dead left a resumable saved token after restart");
    }

    void burnStaysRowScopedWhenTheLedgerStillAcceptsWrites() {
        // Round 21 (exordy finding on 47ff0aad): "burning one account's
        // reauthentication gate deletes every saved account's metadata".
        // Two saved accounts; the journal, the tombstone and BOTH store
        // verbs refuse for the gated one, but the ledger itself still
        // accepts writes. The last-ditch burn must remove only the gated
        // row durably and leave the unrelated account's ledger state
        // intact and resumable across a restart.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount gated = account("https://burn-gated.example");
        gated.id = SessionVault::accountId(gated.server, projectId, userId);
        SavedAccount other = account("https://burn-other.example");
        other.id = SessionVault::accountId(other.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool gatedStored = false;
            vault.save(gated, "refresh-gated", [&](const QString &error) { QVERIFY(error.isEmpty()); gatedStored = true; });
            QTRY_VERIFY(gatedStored);
            bool otherStored = false;
            vault.save(other, "refresh-other", [&](const QString &error) { QVERIFY(error.isEmpty()); otherStored = true; });
            QTRY_VERIFY(otherStored);
            // Everything the GATED requirement needs refuses; the ledger's
            // fault is transient - it healed by the time the store verbs
            // report back and the burn runs.
            secrets.failRemovals = true;
            secrets.failWrites = true;
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            QVERIFY(!vault.markReauthRequired(gated.id).isEmpty());
            // The store callbacks run on later event-loop turns, so the
            // burn branch runs with the ledger healthy again.
            vault.setFailMetadataPermissionsForTest(false);
            // The burn branch ran: both removal copies and the voiding
            // overwrite were attempted and refused.
            QTRY_VERIFY_WITH_TIMEOUT(
                ([&]{ int writes = 0, removes = 0;
                      for (const auto &op : secrets.operations) {
                          if (op == QLatin1String("write")) ++writes;
                          if (op == QLatin1String("remove")) ++removes;
                      }
                      return removes >= 2 && writes >= 2; })(), 2000);
            // The shared ledger still accepted writes, so it must survive -
            // burning one row may not delete the other account's metadata.
            QVERIFY2(QFile::exists(metadata),
                     "the burn unlinked the shared ledger although it still accepted writes");
        }
        // Restart on healed storage: the unrelated account keeps its
        // metadata and its saved token; the gated account stays gated.
        secrets.failRemovals = false;
        secrets.failWrites = false;
        SessionVault reopened(metadata, &secrets);
        QString otherState("pending");
        bool otherResumable = false;
        reopened.load(other.id, [&](SavedAccount row, QByteArray token, QString error) {
            otherState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            otherResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(otherState != QLatin1String("pending"), 2000);
        QVERIFY2(otherState == QLatin1String("clean") && otherResumable,
                 "an unrelated saved account was destroyed by the burn of a different account");
        QString gatedState("pending");
        bool gatedResumable = false;
        reopened.load(gated.id, [&](SavedAccount row, QByteArray token, QString error) {
            gatedState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            gatedResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(gatedState != QLatin1String("pending"), 2000);
        QVERIFY2(!gatedResumable,
                 "the burned account resumed after restart despite the pending requirement");
    }

    void burnHandsOffTheSharedLedgerWhenTheRowScopedBurnIsRefused() {
        // Round 22 (exordy 4798550308/4798550321, critical): "Burning one
        // account's row deletes the durable ledger for every saved
        // account." Two saved accounts; every medium the gated requirement
        // needs refuses and STAYS dead - store verbs, ledger permission
        // step, journal, tombstone - so the row-scoped republish inside the
        // burn is refused too. The unlink fallback must then keep its hands
        // off the shared file: destroying it would delete the unrelated
        // account's metadata. The re-record ladder keeps retrying, so the
        // row-scoped burn completes on the first healthy write, and the
        // in-process gate refuses the gated account the whole time.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount gated = account("https://burn22-gated.example");
        gated.id = SessionVault::accountId(gated.server, projectId, userId);
        SavedAccount other = account("https://burn22-other.example");
        other.id = SessionVault::accountId(other.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool gatedStored = false;
            vault.save(gated, "refresh-gated", [&](const QString &error) { QVERIFY(error.isEmpty()); gatedStored = true; });
            QTRY_VERIFY(gatedStored);
            bool otherStored = false;
            vault.save(other, "refresh-other", [&](const QString &error) { QVERIFY(error.isEmpty()); otherStored = true; });
            QTRY_VERIFY(otherStored);
            secrets.failRemovals = true;
            secrets.failWrites = true;
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true);
            QVERIFY(!vault.markReauthRequired(gated.id).isEmpty());
            // The burn branch ran: both removal copies and the voiding
            // overwrite were attempted and refused.
            QTRY_VERIFY_WITH_TIMEOUT(
                ([&]{ int writes = 0, removes = 0;
                      for (const auto &op : secrets.operations) {
                          if (op == QLatin1String("write")) ++writes;
                          if (op == QLatin1String("remove")) ++removes;
                      }
                      return removes >= 2 && writes >= 2; })(), 2000);
            // Let the burn branch settle: on the unfixed code the unlink
            // lands within this window (the store callbacks fire
            // asynchronously), while the guarded code never touches the
            // shared file. A settle wait is required because QTRY checks
            // the initial value first and would pass before the unlink.
            QTest::qWait(1500);
            // The shared ledger still holds the unrelated account's row -
            // the refused burn must not have unlinked the file.
            QVERIFY2(QFile::exists(metadata),
                     "the burn unlinked the shared ledger while an unrelated account depended on it");
            // The in-process gate holds while the requirement is pending.
            QString liveState("pending");
            bool liveResumable = false;
            vault.load(gated.id, [&](SavedAccount row, QByteArray token, QString error) {
                liveState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
                liveResumable = !token.isEmpty() && !row.reauthRequired;
            });
            QTRY_VERIFY_WITH_TIMEOUT(liveState != QLatin1String("pending"), 2000);
            QVERIFY2(liveState == QLatin1String("refused") && !liveResumable,
                     "in-process resume ran while the requirement was pending-marked");
            // The fault heals: the ladder's next attempt publishes the
            // filtered table - the gated row drops, the other row stays.
            vault.setFailMetadataPermissionsForTest(false);
            QTRY_VERIFY_WITH_TIMEOUT(([&] {
                QFile probe(metadata);
                if (!probe.open(QIODevice::ReadOnly)) return false;
                const QString text = QString::fromUtf8(probe.readAll());
                // The gate closes either way: the burned row is filtered
                // out of the publish, or the pending mark itself lands.
                return text.contains(QStringLiteral("burn22-other"))
                    && text.contains(QStringLiteral("reauthRequired=true"));
            })(), 20000);
        }
        // Restart: the unrelated account keeps its metadata and token.
        secrets.failRemovals = false;
        secrets.failWrites = false;
        SessionVault reopened(metadata, &secrets);
        QString otherState("pending");
        bool otherResumable = false;
        reopened.load(other.id, [&](SavedAccount row, QByteArray token, QString error) {
            otherState = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            otherResumable = !token.isEmpty() && !row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(otherState != QLatin1String("pending"), 2000);
        QVERIFY2(otherState == QLatin1String("clean") && otherResumable,
                 "an unrelated saved account lost its durable row to the refused burn");
    }

    void corruptReauthTombstoneFailsClosedLikeTheJournal() {
        // Round 5 precedent (exordy 4749671536) applied to the round-15
        // medium: a tombstone line that cannot be parsed could be hiding a
        // requirement behind tampering, so no saved token may resume while
        // the tombstone is unreadable or malformed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-tombstone-corrupt.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-tombstone-corrupt", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
        }
        QFile tombstone(directory.filePath("accounts-reauth-tombstones.lst"));
        QVERIFY(tombstone.open(QIODevice::WriteOnly));
        tombstone.write("this-is-not-a-valid-intent-entry\n");
        tombstone.close();
        MemorySecrets reopenedSecrets;
        reopenedSecrets.secrets = secrets.secrets;
        SessionVault reopened(metadata, &reopenedSecrets);
        QString state("pending");
        reopened.load(saved.id, [&](SavedAccount, QByteArray, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QCOMPARE(state, QStringLiteral("refused"));
    }

    void tombstoneSymlinkFailsClosedLikeTheJournal() {
        // The journal refuses to read through or publish onto a planted
        // symlink (round 5); the tombstone channel must not become the hole
        // that bypasses that rule.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        const auto tombstone = directory.filePath("accounts-reauth-tombstones.lst");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-tombstone-symlink.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-tombstone-symlink", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
        }
        QVERIFY(QFile::link(directory.filePath("nowhere-target"), tombstone));
        MemorySecrets reopenedSecrets;
        reopenedSecrets.secrets = secrets.secrets;
        SessionVault reopened(metadata, &reopenedSecrets);
        QString state("pending");
        reopened.load(saved.id, [&](SavedAccount, QByteArray, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QCOMPARE(state, QStringLiteral("refused"));
    }

    void reauthIntentSurvivesBackwardClockAdjustment() {
        // exordy (PR #1107 round 7, findings 1/3): startup reconciliation
        // compared wall-clock stamps, so a clock moving backward can make an
        // authorization that completed BEFORE a failed mark look newer than
        // the requirement itself - startup discarded the still-unsatisfied
        // intent and the saved token resumed silently. The retirement proof
        // must be durable ordering, never wall-clock order. Here the row's
        // authorization stamp lies later than the moment the requirement
        // appeared while no reauthorization ever completed after it - the
        // gate must stand regardless of the stamps' apparent order.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-clock-rollback.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        // The stored row carries an authorization stamp later than anything
        // the failed mark can observe - the shape a clock rollback produces.
        saved.authorizedAtMs = QDateTime::currentMSecsSinceEpoch() + 600000;
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-rollback", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        bool marked = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
            marked = row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable || marked,
                 "a backward clock erased the unsatisfied reauth requirement: the saved token resumed");
    }

    void reauthCompletedRestoreSurvivesSameMillisecondTie() {
        // exordy (PR #1107 round 7, finding 5): the round-6 reconciliation
        // required a strictly later authorization stamp. When the failed mark
        // and the completed restore share one millisecond and a crash loses
        // the journal retirement, a restarted vault re-gated a finished
        // reauthorization - the user is asked to sign in again although the
        // restore is durably committed. Durable ordering must resolve the tie.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-ms-tie.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-tie", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        // Pin both the failed mark's requirement stamp and the restore's
        // authorization stamp to one wall-clock millisecond.
        vault.setReauthClockForTest(QDateTime::currentMSecsSinceEpoch());
        vault.setFailMetadataPermissionsForTest(true);
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        vault.setCrashReauthRestoreForTest(true);
        QVERIFY(!vault.restoreReauthorizedSession(saved.id).isEmpty()); // commits the ledger, then "crashes"
        vault.setCrashReauthRestoreForTest(false);
        vault.setReauthClockForTest(0);
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool marked = true;
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount row, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
            marked = row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(state == QLatin1String("clean") && !marked && resumable,
                 "a same-millisecond tie re-gated a completed restore after a lost journal retirement");
    }

    void fallbackCredentialDestructionSerializesWithFreshSignIn() {
        // exordy (PR #1107 round 7, finding 4): the unrecordable-credential
        // destruction bypassed the vault queue, so a delayed removal could
        // complete after a fresh sign-in saved its credential and destroy it.
        // The removal must run serialized with saves and must never take a
        // credential that answers the requirement it could not record.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-fallback-race.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        secrets.holdRemove = true; // the fallback removal stalls inside the secret store
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty()); // dual failure arms the destruction
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        // The user signs in again while that removal is still in flight.
        QString saveError("not-called");
        vault.save(saved, "refresh-fresh", [&](const QString &error) { saveError = error; });
        QTest::qWait(50); // the stalled removal still has not landed
        // Round 8: the destruction dispatches twice - the stall-independent
        // direct call and the queue copy that fences this very race. Both
        // removals are in flight; the fresh save stays queued behind the
        // queue copy, so both removals complete before its write lands.
        QCOMPARE(int(secrets.pending.size()), 2);
        secrets.finish(); // the direct removal completes...
        secrets.finish(); // ...then the queued one, and only then the save
        QTRY_VERIFY_WITH_TIMEOUT(saveError != QLatin1String("not-called"), 2000);
        QVERIFY(saveError.isEmpty());
        QVERIFY2(secrets.secrets.value(saved.id) == QLatin1String("refresh-fresh"),
                 "a delayed fallback removal destroyed the fresh sign-in credential");
    }

    void delayedDirectFallbackRemovalCannotDestroyFreshSignIn() {
        // exordy 4751835728/4751835744 (PR #1107 round 9, findings 1/3): the
        // direct removal re-checks its guards at DISPATCH time, but its
        // backend delete lands asynchronously. If the queued removal finishes
        // first, the fresh save is released, commits its credential, and the
        // still-in-flight direct delete then destroys it. Credential saves
        // must be fenced until BOTH fallback removals have completed.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-direct-last.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool stored = false;
        vault.save(saved, "refresh-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
        QTRY_VERIFY(stored);
        secrets.holdRemove = true; // both fallback removals stall
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(saved.id).isEmpty()); // dual failure arms the destruction
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        QString saveError("not-called");
        vault.save(saved, "refresh-fresh", [&](const QString &error) { saveError = error; });
        QTest::qWait(50);
        QCOMPARE(int(secrets.pending.size()), 2); // direct + queued copies in flight
        secrets.finishAt(1); // the QUEUED removal completes first...
        QTest::qWait(50);    // ...and the fresh sign-in's write may land meanwhile
        secrets.finish();    // ...while the direct removal is still in flight
        QTRY_VERIFY_WITH_TIMEOUT(saveError != QLatin1String("not-called"), 2000);
        QVERIFY(saveError.isEmpty());
        QVERIFY2(secrets.secrets.value(saved.id) == QLatin1String("refresh-fresh"),
                 "the delayed direct fallback removal destroyed the fresh sign-in credential");
    }

    void fallbackCredentialDestructionBypassesStalledVaultQueue() {
        // exordy 4750596906 (PR #1107 round 8, finding 1): the fallback
        // destruction of an unrecordable requirement was queued behind every
        // outstanding vault operation. An operation stuck at the queue head
        // (a keychain access that never returns) delays a queued-only removal
        // indefinitely, and a restart during that delay resumes the expired
        // credential the removal exists to destroy. The destruction must be
        // dispatched immediately; the queue copy only fences save commits.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount saved = account("https://reauth-stalled-queue.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool stored = false;
            vault.save(saved, "refresh-stalled", [&](const QString &error) { QVERIFY(error.isEmpty()); stored = true; });
            QTRY_VERIFY(stored);
            // A later credential save hangs inside the secret store: from now
            // on the vault queue never advances again.
            secrets.holdOther = true;
            SavedAccount head = account("https://reauth-stalled-head.example");
            head.id = SessionVault::accountId(head.server, projectId, userId);
            vault.save(head, "refresh-head", [](const QString &) {}); // stuck at the queue head
            QTest::qWait(50);
            secrets.operations.clear();
            vault.setFailMetadataPermissionsForTest(true);
            vault.setFailReauthIntentWriteForTest(true);
            vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
            QVERIFY(!vault.markReauthRequired(saved.id).isEmpty()); // dual failure arms the destruction
            QTest::qWait(100); // the stalled queue head never releases
            QVERIFY2(secrets.operations.contains("remove"),
                     "the fallback removal waited behind the stalled vault operation");
            QVERIFY2(!secrets.secrets.contains(saved.id),
                     "the unrecordable credential survived while the removal sat queued");
            secrets.holdOther = false;
            secrets.finish(); // the stuck head save finally completes and the queue drains
            QTest::qWait(100);
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool resumable = false;
        reopened.load(saved.id, [&](SavedAccount, QByteArray token, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            resumable = !token.isEmpty();
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(!resumable,
                 "a restart during the stalled queue resumed the expired credential");
    }

    void sequenceHighWaterSurvivesRemovingHighestAccount() {
        // exordy 4750596916 (PR #1107 round 8, finding 3): the durable
        // authorization sequence derived its maximum from surviving rows.
        // Removing the highest-sequence account lowered that maximum, so the
        // next restore stamped a sequence an older journal entry already
        // carried - startup reconciliation refused to retire the residue and
        // re-gated a completed reauthorization ("sign in again" again). The
        // sequence needs a high-water mark that survives account removal.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount high = account("https://seq-high.example");
        high.id = SessionVault::accountId(high.server, projectId, userId);
        SavedAccount low = account("https://seq-low.example");
        low.id = SessionVault::accountId(low.server, projectId, userId);
        {
            SessionVault vault(metadata, &secrets);
            bool storedHigh = false;
            bool storedLow = false;
            vault.save(high, "refresh-high", [&](const QString &error) { QVERIFY(error.isEmpty()); storedHigh = true; });
            vault.save(low, "refresh-low", [&](const QString &error) { QVERIFY(error.isEmpty()); storedLow = true; });
            QTRY_VERIFY(storedLow && storedHigh);
            // Advance the durable sequence to 7 through genuine restores of the
            // high account - every mark and restore is durable here.
            for (int i = 0; i < 7; ++i) {
                QVERIFY(vault.markReauthRequired(high.id).isEmpty());
                QVERIFY(vault.restoreReauthorizedSession(high.id).isEmpty());
            }
            // The highest-sequence account is forgotten; the row-derived
            // maximum falls back to the low account's untouched zero.
            bool forgotten = false;
            vault.forget(high.id, [&](const QString &error) { QVERIFY(error.isEmpty()); forgotten = true; });
            QTRY_VERIFY(forgotten);
            // The journal residue of a mark that failed to record the low
            // requirement carries the sequence maximum as it stood when the
            // requirement appeared (7). It is seeded on disk because the
            // in-process pending-mark retry erases such residue from memory
            // on the next healthy write; on disk it is exactly what a failing
            // journal leaves behind, and startup reads only from disk.
            QSettings journal(directory.filePath("accounts-reauth-intents.ini"), QSettings::IniFormat);
            journal.setFallbacksEnabled(false);
            journal.setValue(QStringLiteral("intents/ids"), QStringList{low.id + QStringLiteral(":1000:7")});
            journal.sync();
            QVERIFY(journal.status() == QSettings::NoError);
            // The low account legitimately completes its reauthorization.
            QVERIFY(vault.restoreReauthorizedSession(low.id).isEmpty());
        }
        SessionVault reopened(metadata, &secrets);
        QString state("pending");
        bool marked = true;
        reopened.load(low.id, [&](SavedAccount row, QByteArray, QString error) {
            state = error.isEmpty() ? QStringLiteral("clean") : QStringLiteral("refused");
            marked = row.reauthRequired;
        });
        QTRY_VERIFY_WITH_TIMEOUT(state != QLatin1String("pending"), 2000);
        QVERIFY2(state == QLatin1String("clean") && !marked,
                 "removing the highest-sequence account re-gated a completed reauthorization");
    }

    void foreignAccountRemovalCannotReleaseAnotherFencedSave() {
        // exordy 4754038867 (PR #1107 round 11, finding 3): the fence release
        // used a single global waiter with no account association. Account B's
        // last removal share resumed account A's parked save: the fresh
        // credential committed, and A's own still-in-flight direct removal
        // then destroyed it. Waiters belong to the account whose fence cleared.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount a = account("https://fence-owner.example");
        a.id = SessionVault::accountId(a.server, projectId, userId);
        SavedAccount b = account("https://fence-foreign.example");
        b.id = SessionVault::accountId(b.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool storedA = false;
        vault.save(a, "refresh-a-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); storedA = true; });
        QTRY_VERIFY(storedA);
        bool storedB = false;
        vault.save(b, "refresh-b-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); storedB = true; });
        QTRY_VERIFY(storedB);
        secrets.holdRemove = true; // every fallback removal stalls inside the store
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(b.id).isEmpty()); // fences B: two shares
        QVERIFY(!vault.markReauthRequired(a.id).isEmpty()); // fences A: two shares
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        // The fresh sign-in for A queues behind B's removal copy...
        QString saveError("not-called");
        vault.save(a, "refresh-a-fresh", [&](const QString &error) { saveError = error; });
        QTest::qWait(100);
        // Queue both accounts' queued copies, then let exactly B's last share
        // complete while one of A's shares is still in flight: the save has
        // parked behind A's fence by then, and a waiter without account
        // association is what B's completion would release.
        QVERIFY(secrets.pending.size() >= 3);
        secrets.finishAt(1); // B's queued removal: one B share left
        QTest::qWait(50);
        secrets.finishAt(2); // A's queued removal: parks the save behind A
        QTest::qWait(50);
        secrets.finishAt(0); // B's direct removal: B's LAST share completes now
        QTest::qWait(100);
        QVERIFY2(saveError == QLatin1String("not-called"),
                 "a foreign account's fence release started the parked save");
        // A's own last share completes: only now may the parked save land.
        while (!secrets.pending.empty()) { secrets.finish(); QTest::qWait(50); }
        QTRY_VERIFY_WITH_TIMEOUT(saveError != QLatin1String("not-called"), 2000);
        QVERIFY(saveError.isEmpty());
        QVERIFY2(secrets.secrets.value(a.id) == QLatin1String("refresh-a-fresh"),
                 "A's delayed removal destroyed the credential its own fence released");
    }

    void fencedSaveAtQueueHeadYieldsToItsQueuedRemoval() {
        // exordy 4754038848/4754038878 (PR #1107 round 11, findings 2/4): a
        // save that was queued before the failed mark dispatches at the queue
        // head, sees the fence, and parked WHILE HOLDING the queue slot. The
        // queued removal copy sits behind it, so its share never completes
        // and the vault deadlocks: the fresh sign-in never lands. Parking must
        // release the queue so the removals that own the fence can run.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount a = account("https://fence-parked.example");
        a.id = SessionVault::accountId(a.server, projectId, userId);
        SavedAccount other = account("https://fence-busy.example");
        other.id = SessionVault::accountId(other.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool storedA = false;
        vault.save(a, "refresh-a-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); storedA = true; });
        QTRY_VERIFY(storedA);
        secrets.hold = true; // every store call stalls: the queue head is taken
        vault.save(other, "refresh-other", [](const QString &error) { QVERIFY(error.isEmpty()); });
        QTest::qWait(50);
        // The fresh sign-in is queued while the unrelated write owns the head.
        QString saveError("not-called");
        vault.save(a, "refresh-a-fresh", [&](const QString &error) { saveError = error; });
        // The deadline expires: the mark cannot be recorded and the fallback
        // destruction arms. Its queued copy lands BEHIND the fresh save.
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(a.id).isEmpty());
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        // The stall clears one call at a time: the unrelated write completes,
        // the save dispatches and parks, and the removals take their turn.
        int guard = 0;
        while (!secrets.pending.empty() && ++guard < 12) { secrets.finish(); QTest::qWait(50); }
        QTRY_VERIFY_WITH_TIMEOUT(saveError != QLatin1String("not-called"), 2000);
        QVERIFY(saveError.isEmpty());
        QVERIFY2(secrets.secrets.value(a.id) == QLatin1String("refresh-a-fresh"),
                 "the parked save never survived its own queued removal");
    }

    void releasedSavesReacquireTheQueueAndKeepWriteOrder() {
        // exordy 4754663852/4754663862 (PR #1107 round 12, findings 1/3): the
        // fence release called performSaveWrite for every parked save without
        // re-acquiring the vault queue. Two parked saves wrote to the secret
        // store concurrently and could finish out of order, leaving an OLDER
        // credential stored last. Released saves must re-enter the serialized
        // queue: exactly one write in flight, and the newest credential wins
        // no matter how the released batch is scheduled.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount a = account("https://fence-release-order.example");
        a.id = SessionVault::accountId(a.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool storedA = false;
        vault.save(a, "refresh-a-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); storedA = true; });
        QTRY_VERIFY(storedA);
        secrets.holdRemove = true;
        secrets.holdOther = true; // released writes stall: finish() picks the order
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(a.id).isEmpty()); // fences a: two shares
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        QVERIFY(!secrets.pending.empty());
        secrets.finishAt(1); // the queued removal copy completes: one share left
        // Two fresh sign-ins dispatch at the free queue head and both park.
        QString errorOld("not-called"), errorNew("not-called");
        vault.save(a, "refresh-a-old", [&](const QString &error) { errorOld = error; });
        QTest::qWait(50);
        vault.save(a, "refresh-a-new", [&](const QString &error) { errorNew = error; });
        QTest::qWait(50);
        QVERIFY(errorOld == QLatin1String("not-called"));
        QVERIFY(errorNew == QLatin1String("not-called"));
        const int writesBefore = secrets.operations.count("write");
        secrets.finish(); // the direct removal share: the LAST one, fence clears
        QTest::qWait(50);
        // Queue re-acquisition: only ONE released save may hold the store.
        QCOMPARE(secrets.operations.count("write"), writesBefore + 1);
        // Drain newest-completes-first: with serialization the first write is
        // also the only one in flight, so the newest credential lands last.
        int guard = 0;
        while (!secrets.pending.empty() && ++guard < 8) { secrets.finishAt(secrets.pending.size() - 1); QTest::qWait(50); }
        QTRY_VERIFY_WITH_TIMEOUT(errorOld != QLatin1String("not-called"), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(errorNew != QLatin1String("not-called"), 2000);
        QVERIFY(errorOld.isEmpty());
        QVERIFY(errorNew.isEmpty());
        QVERIFY2(secrets.secrets.value(a.id) == QLatin1String("refresh-a-new"),
                 "released saves finished out of order and restored an older credential");
    }

    void forgetDuringParkSupersedesTheParkedSave() {
        // exordy 4754663870 (PR #1107 round 12, finding 4): a parked save
        // released after the account was forgotten dispatched its credential
        // write anyway - performSaveWrite only notices supersession inside
        // the write callback, after the store already accepted the secret.
        // The forgotten account got its credential back. Release must re-enter
        // the queue so the revision is re-checked BEFORE any backend write.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto metadata = directory.filePath("accounts.ini");
        MemorySecrets secrets;
        SavedAccount a = account("https://fence-forget-park.example");
        a.id = SessionVault::accountId(a.server, projectId, userId);
        SessionVault vault(metadata, &secrets);
        bool storedA = false;
        vault.save(a, "refresh-a-stale", [&](const QString &error) { QVERIFY(error.isEmpty()); storedA = true; });
        QTRY_VERIFY(storedA);
        secrets.holdRemove = true;
        vault.setFailMetadataPermissionsForTest(true);
        vault.setFailReauthIntentWriteForTest(true);
        vault.setFailTombstoneWriteForTest(true); // tombstone mirror: the escalation needs every record channel denied when true
        QVERIFY(!vault.markReauthRequired(a.id).isEmpty()); // fences a: two shares
        vault.setFailMetadataPermissionsForTest(false);
        vault.setFailReauthIntentWriteForTest(false);
        vault.setFailTombstoneWriteForTest(false); // tombstone mirror retires with the journal seam
        QVERIFY(!secrets.pending.empty());
        secrets.finishAt(1); // the queued removal copy completes: one share left
        QString saveError("not-called");
        vault.save(a, "refresh-a-fresh", [&](const QString &error) { saveError = error; });
        QTest::qWait(50);
        QVERIFY(saveError == QLatin1String("not-called"));
        QString forgetError("not-called");
        vault.forget(a.id, [&](const QString &error) { forgetError = error; });
        QTest::qWait(50); // the forget op dispatches its own removal at the head
        QVERIFY(secrets.pending.size() >= 2);
        secrets.finishAt(secrets.pending.size() - 1); // the forget's removal completes
        QTRY_VERIFY_WITH_TIMEOUT(forgetError != QLatin1String("not-called"), 2000);
        QVERIFY(forgetError.isEmpty());
        // The forget is complete (credential gone, revision bumped); now the
        // last fence share completes and releases the parked save.
        secrets.finish(); // the direct removal share: fence clears now
        QTRY_VERIFY_WITH_TIMEOUT(saveError != QLatin1String("not-called"), 2000);
        QVERIFY2(!saveError.isEmpty(), "the save that crossed a forget reported success");
        QCOMPARE(secrets.operations.count("write"), 1); // no second write, ever
        QVERIFY2(!secrets.secrets.contains(a.id),
                 "a released parked save re-materialized the forgotten credential");
    }

    // exo-review findings 3+5 (PR #1107 round 14): the queued save operation
    // captured the shared pointer that owns it, forming an ownership cycle.
    // The cycle survives completion, so every save retained its refresh token
    // and completion callback for the process lifetime. A completed save must
    // release everything its closure captured.
    void completedSaveReleasesItsCredentialClosure() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        MemorySecrets secrets;
        SessionVault vault(directory.filePath("accounts.ini"), &secrets);
        SavedAccount saved = account("https://closure-release.example");
        saved.id = SessionVault::accountId(saved.server, projectId, userId);
        auto sentinel = std::make_shared<int>(1);
        std::weak_ptr<int> watch(sentinel);
        bool stored = false;
        vault.save(saved, "closure-refresh", [sentinel, &stored](const QString &error) {
            QVERIFY(error.isEmpty());
            stored = true;
        });
        QTRY_VERIFY(stored);
        sentinel.reset();
        QVERIFY2(watch.expired(),
                 "a completed save still retains its completion closure");
    }
};

QTEST_GUILESS_MAIN(SessionVaultTest)
#include "session-vault-test.moc"
