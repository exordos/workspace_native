#include "session-vault.h"
#include "mock-server.h"

#include <qt6keychain/keychain.h>
#include <QDateTime>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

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
        if (hold) pending.push_back(std::move(operation));
        else QTimer::singleShot(0, this, std::move(operation));
    }
    void finish() {
        QVERIFY(!pending.empty());
        auto next = std::move(pending.front());
        pending.pop_front();
        next();
    }
    void write(const QString &key, const QByteArray &secret, Completion done) override {
        operations.append("write");
        dispatch([this, key, secret, done] {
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
        dispatch([this, key, done] {
            if (failure == Error::None) secrets.remove(key);
            done(failure);
        });
    }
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
};

QTEST_GUILESS_MAIN(SessionVaultTest)
#include "session-vault-test.moc"
