#include "session-vault.h"
#include "domain.h"

#include <qt6keychain/keychain.h>
#include <QtConcurrentRun>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QList>
#include <QSettings>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QVariant>
#include <cstdio>

namespace workspace {
namespace {
const QString Service = QStringLiteral("com.exordos.workspace.native.sessions");

QUrl canonicalOrigin(const QUrl &origin)
{
    if (!origin.isValid() || origin.isRelative() || origin.scheme() != "https"
        || origin.host().isEmpty() || origin.authority().contains('@')
        || origin.hasQuery() || origin.hasFragment()
        || (!origin.path().isEmpty() && origin.path() != "/"))
        return {};
    QUrl normalized = origin;
    normalized.setHost(origin.host().toLower());
    normalized.setPath({});
    if (normalized.port() == 443) normalized.setPort(-1);
    return normalized;
}

SavedAccount normalizedAccount(SavedAccount account)
{
    account.server = canonicalOrigin(account.server);
    account.project = account.project.toLower();
    account.user = account.user.toLower();
    const auto id = SessionVault::accountId(account.server, account.project, account.user);
    if (id.isEmpty() || (!account.id.isEmpty() && account.id != id)) return {};
    account.id = id;
    return account;
}

bool validId(const QString &id)
{
    if (id.size() != 64) return false;
    for (const auto character : id)
        if (!((character >= u'0' && character <= u'9') || (character >= u'a' && character <= u'f')))
            return false;
    return true;
}

SessionSecretStore::Error secretError(QKeychain::Error error)
{
    using Error = SessionSecretStore::Error;
    switch (error) {
    case QKeychain::NoError: return Error::None;
    case QKeychain::EntryNotFound: return Error::NotFound;
    case QKeychain::NoBackendAvailable:
    case QKeychain::NotImplemented: return Error::Unavailable;
    case QKeychain::AccessDenied:
    case QKeychain::AccessDeniedByUser: return Error::Denied;
    default: return Error::Failed;
    }
}

QString secretErrorText(SessionSecretStore::Error error)
{
    using Error = SessionSecretStore::Error;
    switch (error) {
    case Error::None: return {};
    case Error::NotFound: return SessionVault::tr("The saved credential is no longer available.");
    case Error::Unavailable: return SessionVault::tr("The operating system's secure credential store is unavailable.");
    case Error::Denied: return SessionVault::tr("Access to the operating system's secure credential store was denied.");
    case Error::Failed: return SessionVault::tr("The secure credential operation failed.");
    case Error::Locked: return SessionVault::tr("The desktop login keyring is locked. Unlock it to manage saved sign-ins.");
    }
    return SessionVault::tr("The secure credential operation failed.");
}

// Issue #28: with GNOME Keyring and no prompt provider, an operation that needs
// the login keyring unprovisioned or locked makes the daemon open an interactive
// prompt that nobody can answer, and the QtKeychain job stays pending forever.
// On-wire, the daemon (bus name org.gnome.keyring) routes prompts to the
// well-known provider name org.gnome.keyring.SystemPrompter, the default
// collection is /org/freedesktop/secrets/collection/login, and both the missing
// login collection (daemon will ask to create it) and Locked=true (daemon will
// ask to unlock it) precede that unanswerable prompt. Every inconclusive probe
// outcome fails open so this check can only shorten a deadlock, never break a
// working store. It must never impose a timeout on a store where a prompt
// provider exists: a human typing the keyring password may take arbitrarily long.
SessionSecretStore::Error evaluateKeyringPromptDeadlock()
{
    using Error = SessionSecretStore::Error;
    const auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return Error::None;
    const auto registered = [&bus](const char *name) {
        auto query = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("/org/freedesktop/DBus"), QStringLiteral("org.freedesktop.DBus"),
            QStringLiteral("NameHasOwner"));
        query << QString::fromLatin1(name);
        const auto reply = bus.call(query, QDBus::Block, 2000);
        return reply.type() == QDBusMessage::ReplyMessage
            && !reply.arguments().isEmpty() && reply.arguments().first().toBool();
    };
    if (!registered("org.freedesktop.secrets")) return Error::None;
    if (!registered("org.gnome.keyring")) return Error::None;
    if (registered("org.gnome.keyring.SystemPrompter")) return Error::None;

    const auto propertyRead = [&bus](const char *path, const char *interface, const char *property) {
        auto call = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.secrets"),
            QLatin1String(path), QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("Get"));
        call.setArguments({QLatin1String(interface), QLatin1String(property)});
        const auto reply = bus.call(call, QDBus::Block, 2000);
        if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
            return QVariant{};
        auto value = reply.arguments().first();
        // Properties.Get answers with a signature 'v': Qt surfaces the outer
        // QDBusVariant wrapper, which must be unwrapped before any conversion.
        if (value.canConvert<QDBusVariant>()) value = value.value<QDBusVariant>().variant();
        return value;
    };
    const auto collections = propertyRead("/org/freedesktop/secrets",
        "org.freedesktop.Secret.Service", "Collections");
    // A D-Bus 'ao' inside a variant arrives as a QDBusArgument stream in Qt 6;
    // a plain list is accepted too so this stays robust across Qt versions.
    QList<QDBusObjectPath> paths;
    bool pathsReadable = false;
    if (collections.canConvert<QDBusArgument>()) {
        const auto argument = collections.value<QDBusArgument>();
        if (argument.currentType() == QDBusArgument::ArrayType) {
            pathsReadable = true;
            argument.beginArray();
            while (!argument.atEnd()) {
                QDBusObjectPath path;
                argument >> path;
                paths.append(path);
            }
            argument.endArray();
        }
    } else if (collections.canConvert<QList<QDBusObjectPath>>()) {
        pathsReadable = true;
        paths = collections.value<QList<QDBusObjectPath>>();
    }
    if (!pathsReadable) return Error::None;
    bool defaultCollectionExists = false;
    for (const auto &path : paths) {
        if (path.path() == QLatin1String("/org/freedesktop/secrets/collection/login")) {
            defaultCollectionExists = true;
            break;
        }
    }
    if (!defaultCollectionExists) return Error::Locked;
    const auto locked = propertyRead("/org/freedesktop/secrets/collection/login",
        "org.freedesktop.Secret.Collection", "Locked");
    if (!locked.canConvert<bool>()) return Error::None;
    return locked.toBool() ? Error::Locked : Error::None;
}
} // namespace

KeychainSessionSecretStore::KeychainSessionSecretStore(QObject *parent, JobStarter starter)
    : SessionSecretStore(parent), m_start(std::move(starter))
{
    if (!m_start) m_start = [](QKeychain::Job *job) { job->start(); };
}

void KeychainSessionSecretStore::afterKeyringProbe(Completion done)
{
    // The prompt guard can wait on several D-Bus replies. Keep those waits
    // off the GUI thread and create the QKeychain job back on its owner thread.
    auto *probe = new QFutureWatcher<Error>(this);
    connect(probe, &QFutureWatcher<Error>::finished, this, [probe, done = std::move(done)] {
        const auto result = probe->result();
        probe->deleteLater();
        done(result);
    });
    probe->setFuture(QtConcurrent::run(evaluateKeyringPromptDeadlock));
}

void KeychainSessionSecretStore::write(const QString &key, const QByteArray &secret, Completion done)
{
    afterKeyringProbe([this, key, secret, done = std::move(done)](Error error) {
        if (error != Error::None) { done(error); return; }
        auto *job = new QKeychain::WritePasswordJob(Service, this);
        job->setInsecureFallback(false);
        job->setKey(key);
        job->setBinaryData(secret);
        connect(job, &QKeychain::Job::finished, this, [done](QKeychain::Job *finished) {
            done(secretError(finished->error()));
        });
        m_start(job);
    });
}

void KeychainSessionSecretStore::read(const QString &key, Loaded done)
{
    afterKeyringProbe([this, key, done = std::move(done)](Error error) {
        if (error != Error::None) { done({}, error); return; }
        auto *job = new QKeychain::ReadPasswordJob(Service, this);
        job->setInsecureFallback(false);
        job->setKey(key);
        connect(job, &QKeychain::Job::finished, this, [job, done](QKeychain::Job *) {
            const auto result = secretError(job->error());
            done(result == Error::None ? job->binaryData() : QByteArray{}, result);
        });
        m_start(job);
    });
}

void KeychainSessionSecretStore::remove(const QString &key, Completion done)
{
    afterKeyringProbe([this, key, done = std::move(done)](Error error) {
        if (error != Error::None) { done(error); return; }
        auto *job = new QKeychain::DeletePasswordJob(Service, this);
        job->setInsecureFallback(false);
        job->setKey(key);
        connect(job, &QKeychain::Job::finished, this, [done](QKeychain::Job *finished) {
            done(secretError(finished->error()));
        });
        m_start(job);
    });
}

SessionVault::SessionVault(QString metadataFile, SessionSecretStore *backend, QObject *parent)
    : QObject(parent), m_metadataFile(std::move(metadataFile)), m_backend(backend)
{
    if (!m_backend) m_backend = new KeychainSessionSecretStore(this);
    if (m_metadataFile.isEmpty())
        m_metadataFile = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + "/session-vault/accounts.ini";
    const QFileInfo info(m_metadataFile);
    if (info.isSymLink() || !QDir().mkpath(info.absolutePath())) {
        m_storageError = tr("Private saved-account metadata could not be opened.");
        return;
    }
    // Round-2 findings 1/2: the Windows publish moves the live ledger aside
    // to the .bak name before promoting the staged one. If the process died
    // inside that window the backup is the newest complete ledger - promote
    // it back before reading, so a crash there never loses the accounts.
    const QString backupFile = m_metadataFile + QStringLiteral(".bak");
    if (!QFile::exists(m_metadataFile) && QFile::exists(backupFile)) {
        // Round-3 finding: the promotion can itself fail (transient lock).
        // Never fall through in that case - opening the live path below
        // would CREATE an empty ledger, and the next successful publish then
        // removes the backup, silently discarding every saved account.
        // Fail closed instead: the backup is the newest complete ledger and
        // stays untouched until some later startup promotes it successfully.
        const bool promoted =
            !s_failRecoveryRename && QFile::rename(backupFile, m_metadataFile);
        if (!promoted) {
            m_storageError = tr("Private saved-account metadata could not be opened.");
            return;
        }
    }
    // Round-2 finding 3: the staging file is rendered by QSettings through
    // QSaveFile, whose committed target permissions ignore the process
    // umask - the fresh inode sits group-readable until the tightening step
    // below. The exposure is closed where it must be closed: the containing
    // directory is tightened to owner-only at startup, so under a permissive
    // umask no other local user can reach the staging file mid-write at all
    // (the profile directory exists precisely to hold this private ledger).
    {
        if (!QFile::setPermissions(info.absolutePath(),
                QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner))
            m_storageError = tr("Private saved-account metadata could not be opened.");
    }
    QFile file(m_metadataFile);
    if (!file.open(QIODevice::ReadWrite)
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        m_storageError = tr("Private saved-account metadata could not be opened.");
        return;
    }
    file.close();
    QSettings settings(m_metadataFile, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    const int count = settings.beginReadArray("accounts");
    for (int index = 0; index < count; ++index) {
        settings.setArrayIndex(index);
        SavedAccount account{settings.value("id").toString(), QUrl(settings.value("server").toString()),
            settings.value("project").toString(), settings.value("user").toString(),
            settings.value("login").toString(), settings.value("projectName").toString()};
        account.reauthRequired = settings.value("reauthRequired").toBool();
        account.expiresAtMs = settings.value("expiresAtMs").toLongLong();
        account.authorizedAtMs = settings.value("authorizedAtMs").toLongLong();
        account.authSeq = settings.value("authSeq").toLongLong();
        // Never infer a missing ID from untrusted on-disk metadata.
        if (account.id.isEmpty()) continue;
        account = normalizedAccount(account);
        if (!account.id.isEmpty()) m_accounts.insert(account.id, account);
    }
    settings.endArray();
    // Round 8 (exordy 4750596916): the sequence high-water mark is read back
    // so the durable sequence keeps moving forward after row removals. A
    // legacy ledger without the key keeps the water at zero, where the
    // surviving rows still bound the sequence exactly as before.
    m_authSeqHighWater = qMax<qint64>(0, settings.value(QStringLiteral("authSeqHighWater")).toLongLong());
    const auto current = settings.value("currentAccountId").toString();
    if (m_accounts.contains(current)) m_currentAccountId = current;
    if (settings.status() != QSettings::NoError) {
        m_accounts.clear();
        m_currentAccountId.clear();
        m_authSeqHighWater = 0;
        m_storageError = tr("Saved-account metadata could not be read.");
    }
    // exordy 4747312522 (PR #1107 round 4): a failed mark's requirement is
    // re-armed from the intent journal, so a restart can never silently hand
    // the saved token back for an account that was never reauthorized. The
    // scheduled attempt re-records every seeded mark on this healthy startup
    // (marking an already-marked row is idempotent); if the write fails again
    // the mark stays pending and load() keeps gating the resume.
    if (m_storageError.isEmpty()) {
        m_intentFile = info.absolutePath() + QLatin1Char('/')
            + info.completeBaseName() + QStringLiteral("-reauth-intents.ini");
        // Round 15 (exordy 4747312522 residual): the raw tombstone channel,
        // read after the journal so both seed one gate set.
        m_tombstoneFile = info.absolutePath() + QLatin1Char('/')
            + info.completeBaseName() + QStringLiteral("-reauth-tombstones.lst");
        loadReauthIntents();
        loadReauthTombstones();
        if (!m_pendingReauthMarks.isEmpty()) schedulePendingReauthRecord();
    }
}

QString SessionVault::accountId(const QUrl &server, const QString &project, const QString &user)
{
    const auto origin = canonicalOrigin(server);
    if (origin.isEmpty() || !isUuid(project) || !isUuid(user)) return {};
    const auto identity = QJsonDocument(QJsonArray{QStringLiteral("workspace-session-v1"),
        origin.toString(QUrl::FullyEncoded), project.toLower(), user.toLower()}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
}

QVector<SavedAccount> SessionVault::accounts() const
{
    QVector<SavedAccount> visible;
    for (const auto &account : m_accounts)
        if (!m_forgetting.contains(account.id)) visible.append(account);
    return visible;
}

QString SessionVault::currentAccountId() const
{
    return m_accounts.contains(m_currentAccountId) && !m_forgetting.contains(m_currentAccountId)
        ? m_currentAccountId : QString{};
}

QString SessionVault::setCurrentAccountId(const QString &id)
{
    if (!id.isEmpty() && (!m_accounts.contains(id) || m_forgetting.contains(id)))
        return tr("The saved account is no longer available.");
    if (id == m_currentAccountId) return {};
    const auto error = writeMetadata(m_accounts, id);
    if (error.isEmpty()) m_currentAccountId = id;
    return error;
}

QString SessionVault::markReauthRequired(const QString &id)
{
    if (!m_accounts.contains(id) || m_forgetting.contains(id))
        return tr("The saved account is no longer available.");
    auto updated = m_accounts;
    auto account = updated.value(id);
    account.reauthRequired = true;
    updated.insert(id, account);
    // No revision fence on purpose: declaring an in-flight save superseded
    // after its credential write already landed would be a lie (findings 2/5).
    // Coordination runs through commit-time inheritance in save(): the ledger
    // fields of an existing row survive every save, so whichever operation
    // commits second always observes the other's state.
    const auto error = writeMetadata(updated, currentAccountId());
    if (!error.isEmpty()) {
        // exordy 4747312522 (PR #1107): the requirement is in force even when
        // it could not be recorded yet. load() refuses the saved-token resume
        // for every pending row, so an expired account can never silently
        // re-authenticate while its mark is unpersisted. The next healthy
        // write re-arms the attempt until the mark is recorded durably.
        // exordy 4747707384/4747707389 (round 3): the stamp pins the moment
        // the requirement appeared, so only a save that began after it counts
        // as the sign-in that satisfies it.
        m_pendingReauthMarks.insert(id);
        m_pendingReauthMarkSeq.insert(id, ++m_opSeq);
        // Round 4: persist the requirement itself before returning the error,
        // so a restart re-arms the gate even when no later write ever lands.
        // Round 7 (exordy findings 1/3/5): the entry carries the durable
        // authorization sequence the ledger carried when the requirement
        // appeared - not a wall-clock comparison - so a clock adjustment can
        // never make startup discard an unsatisfied requirement or re-gate a
        // completed restore (see loadReauthIntents). The wall-clock stamp
        // stays in the journal as audit information only.
        m_reauthIntentIds.insert(id);
        m_reauthIntentStamps.insert(id, reauthNow());
        m_reauthIntentSeqs.insert(id, durableAuthSeq());
        // exordy 4747312522 residual (round 6): if the durable channels all
        // refuse the write, the requirement can never become durable anywhere,
        // and a restart after storage recovers would silently hand the saved
        // token back. Then the resume the requirement exists to gate must
        // itself become impossible: destroy the saved credential best effort,
        // so no later process can resume from it without a fresh sign-in.
        // Round 15 (exordy 4747312522 residual): the journal is not the last
        // word - the raw tombstone channel beside the ledger records the
        // requirement when the QSettings write is refused, confirmed by
        // reopening the written bytes. Only when BOTH durable channels fail
        // is the requirement unrecordable, and only then does the destruction
        // below run.
        // exordy round 7 finding 4: the removal runs through the vault queue
        // so it is serialized with credential saves (a save already in flight
        // completes first), and it re-checks the requirement at execution
        // time: if a newer sign-in already satisfied it, the fresh credential
        // must not be destroyed.
        bool durable = persistReauthIntents(m_reauthIntentIds);
        if (!durable)
            durable = forcePersistReauthTombstones(m_reauthIntentIds);
        if (!durable && m_backend) {
            const auto revision = m_revisions.value(id);
            // Round 9 (exordy 4751835728/4751835744): the direct copy deletes
            // asynchronously even though it dispatches synchronously, so the
            // queue copy alone cannot fence a fresh save - if the queued
            // removal lands first, the save commits and the direct delete
            // then destroys the fresh credential. Both copies share a fence
            // the save must wait on; it lifts when the LAST removal completes.
            // Shares accumulate: a second failed mark arms a second pair while
            // the first pair is still in flight, and every copy must retire.
            m_destroyFences.insert(id, m_destroyFences.value(id) + 2);
            // Round 8 (exordy 4750596906): the destruction is dispatched
            // immediately AND queued. Queue-only was the finding - an
            // operation stuck at the queue head (a keychain call that never
            // returns) delays a queued-only removal indefinitely, and a
            // restart during that delay resumes the expired credential this
            // removal exists to destroy. The queue copy stays as well: a
            // credential save committing later must not land a credential
            // past a removal that already ran (round 7, finding 4). Both
            // copies re-check the requirement at execution time.
            const auto destroy = [this, id, revision](bool viaQueue) {
                const QPointer<SessionVault> guard(this);
                const auto finishRemoval = [guard, id, viaQueue, revision](SessionSecretStore::Error error) {
                    if (!guard) return;
                    // Round 10 (exordy 4747312522 residual): a failed removal
                    // means the requirement is neither recorded nor neutralized,
                    // and no healthy write may ever arrive to re-arm the
                    // record attempt. The removal failure re-arms the ladder.
                    if (error != SessionSecretStore::Error::None) {
                        guard->scheduleReauthReRecord(id);
                        // Round 13 (exordy 4747312522 residual): the ladder is
                        // an in-process timer, and under this total failure no
                        // medium on disk remembers the requirement - a restart
                        // before the first tick resumed the expired credential.
                        // Remove and write are independent store verbs: a
                        // keyring that denies the delete can still accept the
                        // update. Void the stored credential through the write
                        // path immediately, so the resume this requirement
                        // exists to gate stays impossible in every later
                        // process even if this one dies before any retry.
                        if (guard->m_backend
                            && guard->m_pendingReauthMarks.contains(id)
                            && guard->m_reauthIntentIds.contains(id)
                            && !guard->m_forgetting.contains(id)
                            && guard->m_revisions.value(id) == revision) {
                            // Hold a fence share while the void is in flight,
                            // exactly like the removal copies (round 9): a
                            // save may only dispatch after the LAST share
                            // completes, so the void can never race a fresh
                            // credential past its gate.
                            guard->m_destroyFences.insert(id, guard->m_destroyFences.value(id) + 1);
                            guard->m_backend->write(id, QByteArray(),
                                [guard, id](SessionSecretStore::Error writeError) {
                                    if (!guard) return;
                                    if (writeError != SessionSecretStore::Error::None) {
                                        // Round 20 (exordy 4747312522 residual):
                                        // the removal AND this void both failed,
                                        // and this branch is only reachable when
                                        // the journal and the tombstone refused
                                        // the requirement too - no durable medium
                                        // can carry the gate while the stored
                                        // credential survives. Burn the durable
                                        // row itself so no restarted process can
                                        // resume the gated credential at all.
                                        guard->burnLedgerForUnrecordableRequirement(id);
                                        guard->scheduleReauthReRecord(id);
                                    }
                                    const bool lastVoid = guard->releaseDestroyFence(id);
                                    if (lastVoid) {
                                        auto resumes = guard->m_fenceWaiters.take(id);
                                        for (auto &resume : resumes) resume();
                                    }
                                });
                        }
                    }
                    const bool last = guard->releaseDestroyFence(id);
                    if (viaQueue) guard->complete({}, {});
                    if (last) {
                        // Round 11 (exordy 4754038867): only THIS account's
                        // fence releases the saves parked behind it - a
                        // foreign account's last share must not start them.
                        auto resumes = guard->m_fenceWaiters.take(id);
                        for (auto &resume : resumes) resume();
                    }
                };
                if (!guard || !guard->m_backend
                    || !guard->m_pendingReauthMarks.contains(id)
                    || !guard->m_reauthIntentIds.contains(id)
                    || guard->m_forgetting.contains(id)
                    || guard->m_revisions.value(id) != revision) {
                    finishRemoval({});
                    return;
                }
                guard->m_backend->remove(id, finishRemoval);
            };
            destroy(false); // stall-independent: the resume window starts now
            enqueue([destroy] { destroy(true); });
        }
        return error;
    }
    m_pendingReauthMarks.remove(id);
    m_pendingReauthMarkSeq.remove(id);
    m_reauthIntentIds.remove(id);
    m_reauthIntentStamps.remove(id);
    m_reauthIntentSeqs.remove(id);
    m_reauthReRecordAttempts.remove(id);
    persistReauthIntents(m_reauthIntentIds);
    // Round 15: retire the tombstone shadow too when a shadow exists (the
    // mirror is a no-op while no tombstone file was ever written).
    persistReauthTombstones(m_reauthIntentIds);
    m_accounts = updated;
    emit accountsChanged();
    return {};
}

QString SessionVault::restoreReauthorizedSession(const QString &id)
{
    if (!m_accounts.contains(id) || m_forgetting.contains(id))
        return tr("The saved account is no longer available.");
    // exordy 4749826205/4749826213 (PR #1107 round 6): the two durable writes
    // of a restore must be ordered so every crash state keeps its gate. The
    // ledger commit that durably PROVES the reauthorization completed lands
    // first; the intent journal is only retired afterwards, once that commit
    // stands. A crash before the commit leaves the journal entry intact (the
    // resume stays gated); a crash or rejection after the commit leaves a
    // residue that startup reconciliation retires against the committed row
    // (see loadReauthIntents) - the last durable gate is never removed first.
    auto updated = m_accounts;
    auto account = updated.value(id);
    account.reauthRequired = false;
    account.authorizedAtMs = reauthNow();
    // Round 7 (exordy findings 1/3/5): the commit also advances the durable
    // authorization sequence. A crash before the journal retirement below
    // therefore leaves an entry whose recorded sequence the committed row
    // has already passed - startup retires it on that durable proof, not on
    // a wall-clock comparison a rollback or a millisecond tie could falsify.
    account.authSeq = durableAuthSeq() + 1;
    updated.insert(id, account);
    const auto error = writeMetadata(updated, currentAccountId());
    if (!error.isEmpty()) {
        // The restoration never became durable, so the requirement stays in
        // force wherever it was recorded: the ledger's mark, the journal, or
        // this process' pending gate. Nothing is rolled back because nothing
        // else was touched.
        return error;
    }
    m_accounts = updated;
    // exordy 4747312522: a completed reauthorization satisfies the
    // requirement outright, pending record or not - the durable commit above
    // IS the evidence, so the pending gate retires with it and no later
    // healthy write may re-record the mark the restore just cleared.
    m_pendingReauthMarks.remove(id);
    m_pendingReauthMarkSeq.remove(id);
    m_reauthReRecordAttempts.remove(id);
    // Test seam (round 6 witness): the process dies right here - the ledger
    // restoration has committed while the journal retirement below has not run.
    if (m_crashReauthRestoreForTest) return QStringLiteral("simulated crash mid-restore");
    // exordy 4749671545 (round 5): retirement stays part of a completed
    // restore - a journal that refuses the write surfaces as an error, and
    // the requirement stays in force in this process until a retry succeeds.
    // The durable state underneath is already consistent: startup resolves any
    // left-behind entry against the committed row instead of re-gating it.
    if (m_reauthIntentIds.contains(id)) {
        auto remaining = m_reauthIntentIds;
        remaining.remove(id);
        if (!persistReauthIntents(remaining))
            return tr("Saved-account metadata could not be updated.");
        // Round 15: mirror the tombstone retirement. A failed shadow rewrite
        // cannot re-gate this restore - the durable commit above advanced the
        // sequence the round-7 reconciliation proves completion against, so
        // startup retires any residue on its own - hence no error here.
        persistReauthTombstones(remaining);
        m_reauthIntentIds = remaining;
        m_reauthIntentStamps.remove(id);
        m_reauthIntentSeqs.remove(id);
    }
    emit accountsChanged();
    return {};
}

QString SessionVault::updateAccountExpiry(const QString &id, qint64 expiresAtMs)
{
    if (!m_accounts.contains(id) || m_forgetting.contains(id))
        return tr("The saved account is no longer available.");
    auto updated = m_accounts;
    auto account = updated.value(id);
    if (account.expiresAtMs == expiresAtMs) return {};
    // Round-2 finding 5: the explicit expiry seam. Only expiresAtMs changes;
    // the reauth flag and the authorized stamp of the row survive untouched.
    account.expiresAtMs = expiresAtMs;
    updated.insert(id, account);
    const auto error = writeMetadata(updated, currentAccountId());
    if (!error.isEmpty()) return error;
    m_accounts = updated;
    emit accountsChanged();
    return {};
}

QString SessionVault::writeMetadata(const QMap<QString, SavedAccount> &accounts, const QString &current)
{
    if (!m_storageError.isEmpty()) return m_storageError;
    if (QFileInfo(m_metadataFile).isSymLink()) return tr("Saved-account metadata is not a regular private file.");
    // Round 20 (exordy 4747312522 residual): an account whose durable row
    // was burned to close the unrecordable-requirement hole never returns to
    // the durable table unmarked while that requirement is still pending -
    // a resurrected clean row would re-open exactly the hole the burn
    // closed. The in-memory state is untouched; a marked row still publishes
    // (that is the requirement becoming durable at last).
    const QMap<QString, SavedAccount> publishable = [&]{
        auto table = accounts;
        for (const auto &burned : std::as_const(m_ledgerBurned))
            if (m_pendingReauthMarks.contains(burned)
                && table.contains(burned) && !table.value(burned).reauthRequired)
                table.remove(burned);
        return table;
    }();
    // Transactional publish (finding 3): the table is built in a staging file
    // beside the live one, gets its owner-only permissions there, and only
    // then atomically replaces the live file. A sync, permission or rename
    // failure can never leave the persisted ledger ahead of the in-memory
    // state that the caller is about to roll back.
    const QString staging = m_metadataFile + QStringLiteral(".new");
    QFile::remove(staging);
    const QString backup = m_metadataFile + QStringLiteral(".bak");
    // Round 8 (exordy 4750596916): every publish carries the sequence
    // high-water mark - the larger of the persisted water and every sequence
    // the committed table contains - so removing a row can never drag the
    // durable sequence back below a value an older journal entry recorded.
    qint64 seqWater = m_authSeqHighWater;
    for (const auto &account : accounts)
        if (account.authSeq > seqWater) seqWater = account.authSeq;
    const auto reject = [staging]() {
        QFile::remove(staging);
        return tr("Saved-account metadata could not be updated.");
    };
    // Round-2 finding 3: QSettings renders through QSaveFile, whose fresh
    // inode carries umask-derived default permissions until the tightening
    // step below; the containing directory is owner-only (enforced in the
    // constructor), so no metadata byte is reachable beyond the owner while
    // it is written, and the tightening below still gates the publish.
    {
        QSettings settings(staging, QSettings::IniFormat);
        settings.setFallbacksEnabled(false);
        settings.beginWriteArray("accounts", int(publishable.size()));
        int index = 0;
        for (const auto &account : publishable) {
            settings.setArrayIndex(index++);
            settings.setValue("id", account.id);
            settings.setValue("server", account.server.toString(QUrl::FullyEncoded));
            settings.setValue("project", account.project);
            settings.setValue("user", account.user);
            settings.setValue("login", account.login);
            settings.setValue("projectName", account.projectName);
            settings.setValue("reauthRequired", account.reauthRequired);
            settings.setValue("expiresAtMs", account.expiresAtMs);
            settings.setValue("authorizedAtMs", account.authorizedAtMs);
            settings.setValue("authSeq", account.authSeq);
        }
        settings.endArray();
        if (publishable.contains(current)) settings.setValue("currentAccountId", current);
        else settings.remove("currentAccountId");
        settings.setValue("authSeqHighWater", seqWater);
        settings.sync();
        if (settings.status() != QSettings::NoError) return reject();
        m_stagingWithContentPermsForTest = QFileInfo(staging).permissions();
    }
    if (m_failPermissionsForTest
        || !QFile::setPermissions(staging, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return reject();
    // POSIX std::rename replaces the live file atomically, so readers only
    // ever see the old or the new ledger, never a half-written one. On Windows
    // std::rename refuses an existing target: the replace stays two steps but
    // still never publishes a ledger whose permissions failed above.
    int renameAttempt = 0;
    const auto publishRename = [&]() {
        ++renameAttempt;
        // Seam modes: 1 = only the initial replace fails (Windows shape where
        // the fallback still has to succeed); 2 = the initial replace AND the
        // retry both fail (the destructive shape from findings 1/2).
        if (m_failRenameForTest == 1 && renameAttempt == 1) return -1;
        if (m_failRenameForTest == 2 && renameAttempt <= 2) return -1;
        return std::rename(staging.toLocal8Bit().constData(),
                           m_metadataFile.toLocal8Bit().constData());
    };
    if (publishRename() != 0) {
        // Windows: std::rename refuses an existing target. The live file is
        // moved aside to a backup name and promoted staging replaces it;
        // if promotion fails the backup is moved back, so a failed publish
        // can never leave the persisted ledger absent (round-2 findings 1/2).
        QFile::remove(backup);
        if (!QFile::rename(m_metadataFile, backup)) return reject();
        if (publishRename() != 0) {
            QFile::rename(backup, m_metadataFile);
            return reject();
        }
    }
    // A backup left by a crash after the promotion would otherwise linger.
    QFile::remove(backup);
    // The publish landed: the sequence water only ever moves forward, and it
    // moves here - a failed publish above leaves it exactly where it was.
    m_authSeqHighWater = seqWater;
    // exordy 4747312522 (PR #1107): a healthy ledger write is the recovery
    // seam - outstanding reauth marks that failed earlier get recorded now.
    if (!m_pendingReauthMarks.isEmpty()) schedulePendingReauthRecord();
    return {};
}

void SessionVault::schedulePendingReauthRecord()
{
    if (m_pendingReauthRetryArmed || m_pendingReauthMarks.isEmpty()) return;
    m_pendingReauthRetryArmed = true;
    const QPointer<SessionVault> guard(this);
    QTimer::singleShot(0, this, [guard] {
        if (!guard) return;
        guard->m_pendingReauthRetryArmed = false;
        // One recording attempt per healthy write (exordy 4747312522): a mark
        // whose retry fails stays pending and rides the next healthy write,
        // so a broken ledger can never turn this into a write storm.
        const auto pending = guard->m_pendingReauthMarks;
        for (const auto &id : pending) {
            if (!guard->m_accounts.contains(id) || guard->m_forgetting.contains(id)) {
                guard->m_pendingReauthMarks.remove(id);
                guard->m_pendingReauthMarkSeq.remove(id);
                continue;
            }
            // exordy 4747707393 (round 3): a successful mark announces via
            // accountsChanged, and that receiver may destroy this vault
            // (complete()'s contract). Recheck the guard before touching
            // the next pending id; a dead vault's remaining marks simply
            // stay pending for the next process.
            guard->markReauthRequired(id);
            if (!guard) return;
        }
    });
}

// Round 10 (exordy 4747312522 residual): a fallback credential removal that
// failed leaves the requirement neither recorded nor neutralized, and the
// healthy-write re-arm above cannot help - while the ledger keeps rejecting
// writes no healthy write ever arrives to carry it. A reauthorization gate
// is a safety property, so its retry must not depend on unrelated write
// traffic: re-attempt the whole record path (ledger mark, then intent
// journal, then destroy) on an escalating ladder capped at 30 s per account
// for as long as the vault lives. Each tick re-checks that the requirement
// still stands unrecorded - a completed restore or a forget retires it.
void SessionVault::scheduleReauthReRecord(const QString &id)
{
    if (m_reauthReRecordArmed.contains(id)) return; // one ladder per account
    m_reauthReRecordArmed.insert(id);
    const auto attempts = m_reauthReRecordAttempts.value(id);
    m_reauthReRecordAttempts[id] = attempts + 1;
    // Pin the durable sequence the journaled requirement was recorded at:
    // if any other re-arm (a healthy-write retry, a fresh expiry mark after
    // a commit) re-records the requirement meanwhile, the pins diverge and
    // this stale tick retires without acting.
    const auto seq = m_reauthIntentSeqs.value(id);
    const auto delay = qMin<qint64>(Q_INT64_C(3000) << qMin(attempts, 4), Q_INT64_C(30000));
    const QPointer<SessionVault> guard(this);
    QTimer::singleShot(delay, this, [guard, id, seq] {
        if (!guard) return;
        guard->m_reauthReRecordArmed.remove(id);
        if (!guard->m_pendingReauthMarks.contains(id)
            || !guard->m_reauthIntentIds.contains(id)
            || guard->m_forgetting.contains(id)
            || guard->m_reauthIntentSeqs.value(id) != seq)
            return;
        // markReauthRequired retries the entire cascade: mark -> journal ->
        // destroy. Success retires everything; another failed removal
        // re-arms this ladder through finishRemoval's error branch.
        guard->markReauthRequired(id);
    });
}

// Round 20 (exordy 4747312522 residual): the last durable line. Reached only
// when the removal AND the voiding overwrite both failed and neither the
// journal nor the tombstone could record the requirement - so no restarted
// process could learn the gate from any medium while the stored credential
// survived. Destroy the durable row of THIS account: first re-publish the
// durable table with only the affected row dropped (round 21, exordy finding
// on 47ff0aad: burning one account may not delete the other accounts'
// metadata - the ledger fault that armed this path is often transient and the
// ledger may well accept writes again by now). When the ledger refuses
// THAT publish too there is no per-row durable action left while the fault
// lasts - and while another account still depends on the shared table the
// fallback must NOT unlink it: burning one row may not delete the other
// accounts' metadata (round 22, exordy 4798550308/4798550321). The burn
// then hands off: the filter below stays armed, the re-record ladder keeps
// retrying the row-scoped publish, and healthy-write recovery republishes
// the surviving rows from memory the moment media permits. Only a ledger
// whose sole row IS the gated one still burns the whole file as the
// absolute last resort. Marking the id means no later healthy write ever
// republishes an UNMARKED row for it while the requirement is still pending
// (a resurrected clean row would re-open the hole); a marked row still
// publishes normally. The in-memory row stays intact so the re-record ladder
// and healthy-write recovery still record the mark durably once media
// recovers. Returns true when no durable row for the account exists any more.
bool SessionVault::burnLedgerForUnrecordableRequirement(const QString &id)
{
    if (!m_accounts.contains(id) || m_forgetting.contains(id)
        || m_metadataFile.isEmpty())
        return false;
    const bool wasBurned = m_ledgerBurned.contains(id);
    // Row-scoped burn: the guarded filter below drops this account's
    // unmarked pending row while every other account publishes untouched.
    m_ledgerBurned.insert(id);
    if (writeMetadata(m_accounts, currentAccountId()).isEmpty())
        return true;
    // Round 22 (exordy 4798550308/4798550321, critical): with a second
    // saved account depending on the shared file, unlinking it would delete
    // THAT account's durable metadata too. When the row-scoped republish
    // above was refused there is no per-row durable action left while the
    // fault lasts, so the fallback hands off: the burn filter stays armed
    // (no healthy write may republish this row unmarked), the re-record
    // ladder keeps retrying the row-scoped burn, and the in-process gate
    // keeps refusing the gated account meanwhile.
    if (m_accounts.size() > 1)
        return false;
    // The ledger holds only this row and still refuses the filtered
    // publish: the only durable action left is removing the whole file.
    if (QFileInfo::exists(m_metadataFile)) {
        QFile ledger(m_metadataFile);
        if (!ledger.remove()) {
            if (!wasBurned) m_ledgerBurned.remove(id);
            return false; // the last durable action refused too
        }
    }
    return true;
}

void SessionVault::enqueue(std::function<void()> operation)
{
    m_queue.push_back(std::make_shared<std::function<void()>>(std::move(operation)));
    startNext();
}

void SessionVault::enqueueOperation(std::shared_ptr<std::function<void()>> operation)
{
    m_queue.push_back(std::move(operation));
    startNext();
}

// Round 9 (exordy 4751835728/4751835744): each armed fallback destruction
// holds two shares (the direct copy and the queued copy); a save may dispatch
// its write only once the last share has completed, because the direct copy
// deletes asynchronously after a dispatch-time-only guard re-check.
bool SessionVault::releaseDestroyFence(const QString &id)
{
    const auto it = m_destroyFences.find(id);
    if (it == m_destroyFences.end()) return false;
    if (it.value() > 1) { it.value() = it.value() - 1; return false; }
    m_destroyFences.erase(it);
    return true;
}

// exordy 4747312522 (PR #1107 round 4): the intent journal is the restart
// bridge for a reauth requirement whose ledger write failed. It sits beside
// the ledger in the owner-only profile directory and holds nothing but the
// account ids (SHA-256 hashes) still carrying an unrecorded requirement, so
// its exposure model matches the ledger itself. Round 5 (exordy
// 4749671541/4749671545): the journal mirrors m_reauthIntentIds verbatim and
// this function REPORTS whether that content is confirmed on disk (false on
// any storage, symlink or sync failure), so callers only retire a requirement
// across a restart once the retirement itself is durable.
bool SessionVault::persistReauthIntents(const QSet<QString> &ids)
{
    if (m_intentFile.isEmpty()) return true;
    if (!m_storageError.isEmpty() || m_failIntentWriteForTest) return false;
    QStringList list;
    for (const auto &id : ids) {
        // Round 7 (exordy findings 1/3/5): each entry is
        // "<id>:<stamp>:<seq>" - the audit stamp plus the durable
        // authorization sequence the ledger carried when the requirement
        // appeared, which startup reconciliation compares against the row's
        // own durable sequence. An entry missing either value must never be
        // written: seq 0 would reconcile away a real requirement, so refuse
        // the write and let the caller fail closed.
        if (!m_reauthIntentStamps.contains(id) || !m_reauthIntentSeqs.contains(id)) return false;
        list.append(id + QLatin1Char(':') + QString::number(m_reauthIntentStamps.value(id))
                    + QLatin1Char(':') + QString::number(m_reauthIntentSeqs.value(id)));
    }
    list.sort();
    if (list.isEmpty()) {
        if (!QFileInfo::exists(m_intentFile)) return true;
        if (QFileInfo(m_intentFile).isSymLink()) return false; // never touch through a planted link
        QFile::remove(m_intentFile);
        return !QFileInfo::exists(m_intentFile);
    }
    if (QFileInfo(m_intentFile).isSymLink()) return false; // never publish through a planted link
    QSettings settings(m_intentFile, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    settings.setValue(QStringLiteral("intents/ids"), list);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

void SessionVault::loadReauthIntents()
{
    if (m_intentFile.isEmpty()) return;
    if (QFileInfo(m_intentFile).isSymLink()) {
        // exordy 4749671536 (round 5): a planted journal link makes the
        // on-disk requirements untrustworthy - whoever planted it can hide an
        // unrecorded requirement behind it. Fail closed exactly like a
        // corrupt ledger: no row may resume while its storage state is
        // suspect, so the loaded accounts are dropped along with the read.
        m_accounts.clear();
        m_currentAccountId.clear();
        m_storageError = tr("Private saved-account metadata could not be opened.");
        return;
    }
    if (!QFileInfo::exists(m_intentFile)) return;
    QSettings settings(m_intentFile, QSettings::IniFormat);
    settings.setFallbacksEnabled(false);
    const QStringList entries = settings.value(QStringLiteral("intents/ids")).toStringList();
    if (settings.status() != QSettings::NoError) {
        // Fail closed: an unreadable journal could be hiding an unrecorded
        // requirement, and a silent resume is exactly what it would enable.
        m_accounts.clear();
        m_currentAccountId.clear();
        m_storageError = tr("Saved-account metadata could not be read.");
        return;
    }
    QSet<QString> surviving;
    for (const auto &entry : entries) {
        // Round 15: parsing and reconciliation live in reconcileReauthIntentEntry
        // so the journal and the tombstone readers can never drift apart.
        QString id;
        switch (reconcileReauthIntentEntry(entry, &id)) {
        case ReauthIntentVerdict::Malformed:
            m_accounts.clear();
            m_currentAccountId.clear();
            m_storageError = tr("Saved-account metadata could not be read.");
            return;
        case ReauthIntentVerdict::Retired:
            continue;
        case ReauthIntentVerdict::Survives:
            surviving.insert(id);
        }
    }
    // Entries retired or pruned no longer belong to the journal.
    if (surviving.size() != entries.size()) persistReauthIntents(surviving);
}

// Round 15: shared parse + reconciliation of one "<id>:<stamp>:<seq>" intent
// entry for both durable readers (journal and tombstone). Malformed means the
// triple is absent or garbage - tampering, and the caller fails closed.
// Retired means the row is gone or its durable sequence proved the
// reauthorization completed (round-7 rule). Survives inserts the requirement
// into every in-memory structure the journal seeds.
SessionVault::ReauthIntentVerdict SessionVault::reconcileReauthIntentEntry(const QString &entry,
                                                                          QString *idOut)
{
    const auto seqSep = entry.lastIndexOf(QLatin1Char(':'));
    const auto stampSep = seqSep > 0 ? entry.lastIndexOf(QLatin1Char(':'), seqSep - 1) : -1;
    bool stampOk = false;
    bool seqOk = false;
    const auto stamp = (stampSep > 0 && seqSep > stampSep + 1)
        ? entry.mid(stampSep + 1, seqSep - stampSep - 1).toLongLong(&stampOk) : -1;
    const auto seq = seqSep > 0 ? entry.mid(seqSep + 1).toLongLong(&seqOk) : -1;
    if (stampSep <= 0 || !stampOk || stamp < 0 || !seqOk || seq < 0)
        return ReauthIntentVerdict::Malformed;
    const auto id = entry.left(stampSep);
    if (idOut) *idOut = id;
    // A row that no longer exists can never resume anything, so its entry
    // is pruned; anything else is re-armed as the durable requirement.
    if (!m_accounts.contains(id)) return ReauthIntentVerdict::Retired;
    // exordy 4749826213 (round 6) resolved on durable ordering (round 7,
    // exordy findings 1/3/5): the ledger can out-live a lost retirement
    // and prove the reauthorization completed - an unmarked row whose
    // durable authorization sequence has PASSED the sequence recorded
    // when the requirement appeared IS the committed restore. A strictly
    // later sequence is only reachable through a commit, so no clock
    // rollback and no millisecond tie can falsify either direction: a
    // never-completed requirement keeps its gate, a completed restore is
    // never re-gated.
    const auto row = m_accounts.value(id);
    if (!row.reauthRequired && row.authSeq > seq) return ReauthIntentVerdict::Retired;
    m_reauthIntentIds.insert(id);
    m_reauthIntentStamps.insert(id, stamp);
    m_reauthIntentSeqs.insert(id, seq);
    // Every operation of this process follows the requirement, so a
    // later credential save legitimately satisfies it (round-3 stamp
    // rule: seed the stamp as "just marked").
    m_pendingReauthMarks.insert(id);
    m_pendingReauthMarkSeq.insert(id, ++m_opSeq);
    return ReauthIntentVerdict::Survives;
}

// Round 15 (exordy 4747312522 residual): the tombstone is the requirement's
// independent raw channel - the same "<id>:<stamp>:<seq>" triples the journal
// carries, published beside the ledger without touching the QSettings
// machinery, confirmed by reopening the exact bytes, so a storage rejection
// that stops the journal does not automatically stop the requirement from
// being recorded durably at all. Round 16 (exordy 4777341816/4777341831):
// the publish is ATOMIC - a QSaveFile staging write plus rename swap - because
// the previous file bytes may be another account's only durable requirement.
// When ids is empty the shadow is retired; when the file does not exist and
// force is false the call is a no-op - the journal owns durability and a
// shadow only ever exists after a fallback.
bool SessionVault::writeReauthTombstones(const QSet<QString> &ids, bool force)
{
    if (m_tombstoneFile.isEmpty()) return true;
    if (!m_storageError.isEmpty() || m_failTombstoneWriteForTest) return false;
    if (!QFileInfo::exists(m_tombstoneFile) && !force) return true;
    if (QFileInfo(m_tombstoneFile).isSymLink()) return false; // never touch a planted link
    QStringList lines;
    for (const auto &id : ids) {
        // Same refusal rule as the journal: an entry missing part of its
        // triple must never be written (seq 0 would reconcile away a real
        // requirement), so refuse and let the caller fail closed.
        if (!m_reauthIntentStamps.contains(id) || !m_reauthIntentSeqs.contains(id)) return false;
        lines.append(id + QLatin1Char(':') + QString::number(m_reauthIntentStamps.value(id))
                     + QLatin1Char(':') + QString::number(m_reauthIntentSeqs.value(id)));
    }
    lines.sort();
    if (lines.isEmpty()) {
        QFile::remove(m_tombstoneFile);
        return !QFileInfo::exists(m_tombstoneFile);
    }
    QByteArray payload;
    for (const auto &line : lines) { payload += line.toUtf8(); payload += '\n'; }
    // Round 16 (exordy 4777341816/4777341831): the old in-place rewrite
    // truncated the live tombstone first and deleted it when the write
    // failed - so a failed rewrite (or a crash mid-write) erased whatever
    // requirement another account had only there, and a restart resumed the
    // token the gate protects. Staging + atomic swap fixes every failure
    // path: refused staging write, refused commit and a crash before the
    // rename all leave the previous bytes byte-identical. The channel stays
    // independent of the QSettings journal (raw sibling file, own swap).
    // QSaveFile stages with 0600 and preserves an existing target's mode on
    // the swap; the explicit tighten after the commit keeps the round-15
    // owner-only contract regardless of what the staging created.
    QSaveFile out(m_tombstoneFile);
    if (!out.open(QIODevice::WriteOnly)
        || out.write(payload) != payload.size() || !out.flush()) {
        out.cancelWriting();
        return false;
    }
    if (m_failTombstoneCommitForTest) { // seam: the publish dies before the swap
        out.cancelWriting();
        return false;
    }
    if (!out.commit()) {
        out.cancelWriting();
        return false;
    }
    QFile::setPermissions(m_tombstoneFile, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile verify(m_tombstoneFile);
    return verify.open(QIODevice::ReadOnly) && verify.readAll() == payload;
}

bool SessionVault::persistReauthTombstones(const QSet<QString> &ids)
{
    return writeReauthTombstones(ids, false);
}

bool SessionVault::forcePersistReauthTombstones(const QSet<QString> &ids)
{
    return writeReauthTombstones(ids, true);
}

// Round 15: startup reads the tombstone right after the journal and feeds it
// through the same reconciliation, so a requirement recorded only on the raw
// channel re-arms the gate exactly like a journaled one. An unreadable or
// malformed tombstone could be hiding a requirement behind tampering - it
// fails the vault closed on the round-5 precedent (exordy 4749671536).
void SessionVault::loadReauthTombstones()
{
    if (m_tombstoneFile.isEmpty()) return;
    const auto failClosed = [this] {
        m_accounts.clear();
        m_currentAccountId.clear();
        m_storageError = tr("Saved-account metadata could not be read.");
    };
    // Symlink refusal is checked BEFORE any exists() gate: a planted link to
    // a missing target reports exists()==false (exists follows the link),
    // and the planted link itself is the tampering signal (journal precedent).
    if (QFileInfo(m_tombstoneFile).isSymLink()) { failClosed(); return; }
    if (!QFileInfo::exists(m_tombstoneFile)) return;
    QFile file(m_tombstoneFile);
    if (!file.open(QIODevice::ReadOnly)) { failClosed(); return; }
    const auto entries = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    file.close();
    QSet<QString> surviving;
    for (const auto &entry : entries) {
        QString id;
        switch (reconcileReauthIntentEntry(entry, &id)) {
        case ReauthIntentVerdict::Malformed:
            failClosed();
            return;
        case ReauthIntentVerdict::Retired:
            continue;
        case ReauthIntentVerdict::Survives:
            surviving.insert(id);
        }
    }
    // Entries retired or pruned no longer belong to the tombstone. A failed
    // rewrite leaves the residue, which reconciles to the same set on the
    // next startup - no gate is lost either way.
    if (surviving.size() != entries.size()) forcePersistReauthTombstones(surviving);
}

void SessionVault::startNext()
{
    if (m_running || m_queue.empty()) return;
    m_running = true;
    auto operation = std::move(m_queue.front());
    m_queue.pop_front();
    // The stack local owns the operation for the whole run: it is what the
    // re-entrant save's weak handle can lock (exordy findings 3/5), and the
    // last owner on a terminal completion, so the operation's captured
    // token and callback are released the moment the operation is done.
    (*operation)();
}

void SessionVault::complete(Completion done, const QString &error)
{
    m_running = false;
    // Schedule first: a consumer callback is allowed to destroy this vault.
    QTimer::singleShot(0, this, &SessionVault::startNext);
    if (done) done(error);
}

void SessionVault::save(SavedAccount account, QByteArray refreshToken, Completion done)
{
    account = normalizedAccount(std::move(account));
    if (account.id.isEmpty() || refreshToken.isEmpty() || !m_storageError.isEmpty()) {
        const auto error = m_storageError.isEmpty() ? tr("The saved account identity or credential is invalid.") : m_storageError;
        QTimer::singleShot(0, this, [done, error] { if (done) done(error); });
        return;
    }
    const auto revision = m_revisions.value(account.id);
    // exordy 4747707384 (round 3): the start stamp proves when this save's
    // credentials began; the commit below compares it against the mark.
    const auto startSeq = ++m_opSeq;
    // Round 12 (exordy 4754663852/4754663862/4754663870): the fence release
    // must not dispatch performSaveWrite from its callback - that bypassed
    // the serialized queue (released saves wrote concurrently and could
    // finish out of order, storing an older credential last) and skipped the
    // dispatch-time revision re-check (a save released after a forget wrote
    // its credential back into the store). The queue entry below is therefore
    // what parks AND what a release re-enters: every dispatch re-acquires the
    // queue slot and re-runs the revision and fence checks first.
    auto operation = std::make_shared<std::function<void()>>();
    // exordy findings 3/5: the operation keeps only a WEAK handle to its own
    // shared object. The queue owns it while scheduled, the fence waiter owns
    // it while parked, and startNext()'s stack frame owns it while running -
    // a strong self-capture here was a cycle that pinned refreshToken and the
    // completion callback for the process lifetime, past completion and even
    // past the account being forgotten.
    *operation = [this, account, refreshToken, done, revision, startSeq,
                  weakOperation = std::weak_ptr<std::function<void()>>(operation)] {
        if (m_revisions.value(account.id) != revision) {
            complete(done, tr("The saved-account operation was superseded."));
            return;
        }
        // Round 9 (exordy 4751835728/4751835744): a fallback destruction in
        // flight for this id fences the write. The direct removal re-checks
        // its guards at dispatch time but deletes asynchronously, so a save
        // released by the queued copy alone could commit and then be deleted
        // by the still-in-flight direct copy. The save parks here and its
        // write is dispatched only when the last removal share completes.
        if (m_destroyFences.value(account.id, 0) > 0) {
            // Round 11 (exordy 4754038848/4754038878): parking must NOT hold
            // the queue slot. The queued removal that owns the fence's second
            // share may have been enqueued behind this save; holding the head
            // would deadlock the vault - the removal could never release what
            // this save waits for. Release the slot like complete() does but
            // without running the caller's callback: it runs only when the
            // last share of THIS account's fence completes.
            m_fenceWaiters[account.id].append([this, held = weakOperation.lock()] { if (held) enqueueOperation(held); });
            m_running = false;
            QTimer::singleShot(0, this, &SessionVault::startNext);
            return;
        }
        performSaveWrite(account, refreshToken, done, revision, startSeq);
    };
    enqueueOperation(operation);
}

void SessionVault::performSaveWrite(const SavedAccount &account, const QByteArray &refreshToken,
                                    Completion done, quint64 revision, quint64 startSeq)
{
    if (!m_backend) { complete(done, secretErrorText(SessionSecretStore::Error::Unavailable)); return; }
    const QPointer<SessionVault> guard(this);
    m_backend->write(account.id, refreshToken, [guard, account, done, revision, startSeq](SessionSecretStore::Error error) {
            if (!guard) return;
            if (guard->m_revisions.value(account.id) != revision) {
                guard->complete(done, tr("The saved-account operation was superseded."));
                return;
            }
            if (error != SessionSecretStore::Error::None) { guard->complete(done, secretErrorText(error)); return; }
            auto updated = guard->m_accounts;
            auto committed = account;
            // exordy 4747312522: a fresh credential save is a completed
            // sign-in - whatever reauth requirement was pending is met, but
            // only for a save that provably began after the mark
            // (exordy 4747707384/4747707389, round 3). A save that was
            // already in flight when the marking failed carries pre-mark
            // credentials, so the requirement stays pending; the healthy
            // write above already re-armed the retry, which records it.
            const auto markSeq = guard->m_pendingReauthMarkSeq.value(account.id);
            const bool satisfiesRequirement = markSeq == 0 || startSeq > markSeq;
            if (guard->m_accounts.contains(account.id)) {
                // #1070 findings 1/4: save() owns identity and credential
                // only. The reauth ledger fields belong to the vault's ledger
                // API; a save built from identity fields with fresh defaults
                // must never erase a persisted mark or expiry stamps.
                const auto existing = guard->m_accounts.value(account.id);
                committed.reauthRequired = existing.reauthRequired;
                committed.expiresAtMs = existing.expiresAtMs;
                committed.authorizedAtMs = existing.authorizedAtMs;
                committed.authSeq = existing.authSeq;
            }
            // Round 7 (exordy findings 1/3/5): a save that answers the
            // requirement (or meets no requirement at all) is a durable
            // authorization proof and advances the ledger's sequence; a
            // pre-mark save carries pre-mark credentials and must not
            // produce evidence that could retire the requirement it crosses.
            if (satisfiesRequirement) committed.authSeq = guard->durableAuthSeq() + 1;
            updated.insert(account.id, committed);
            const auto metadataError = guard->writeMetadata(updated, guard->currentAccountId());
            if (metadataError.isEmpty()) {
                guard->m_accounts = updated;
                guard->m_forgetting.remove(account.id);
                if (markSeq != 0 && startSeq > markSeq) {
                    guard->m_pendingReauthMarks.remove(account.id);
                    guard->m_pendingReauthMarkSeq.remove(account.id);
                    // Round 4/5: the satisfied requirement leaves the journal too.
                    guard->m_reauthIntentIds.remove(account.id);
                    guard->m_reauthIntentStamps.remove(account.id);
                    guard->m_reauthIntentSeqs.remove(account.id);
                    guard->m_reauthReRecordAttempts.remove(account.id);
                    guard->persistReauthIntents(guard->m_reauthIntentIds);
                }
                emit guard->accountsChanged();
            }
            if (!guard) return;
            if (!metadataError.isEmpty() && !guard->m_accounts.contains(account.id) && guard->m_backend) {
                guard->m_backend->remove(account.id, [guard, done, metadataError](SessionSecretStore::Error) {
                    if (guard) guard->complete(done, metadataError);
                });
                return;
            }
            guard->complete(done, metadataError);
        });
}

void SessionVault::load(const QString &id, Loaded done)
{
    const auto revision = m_revisions.value(id);
    enqueue([this, id, done, revision] {
        // exordy 4749671536 (PR #1107 round 5): while the storage is in an
        // error state its contents - ledger or journal - cannot be trusted,
        // so no saved-token resume may complete on top of it.
        if (!m_storageError.isEmpty()) {
            complete([done](QString message) { done({}, {}, message); }, m_storageError);
            return;
        }
        const auto account = m_accounts.value(id);
        if (!done) { complete({}, {}); return; }
        if (account.id.isEmpty() || m_forgetting.contains(id) || normalizedAccount(account).id != id
            || revision != m_revisions.value(id)) {
            complete([done](QString error) { done({}, {}, error); }, tr("The saved account is no longer available."));
            return;
        }
        if (!m_backend) {
            complete([done](QString error) { done({}, {}, error); }, secretErrorText(SessionSecretStore::Error::Unavailable));
            return;
        }
        const QPointer<SessionVault> guard(this);
        m_backend->read(id, [guard, id, revision, done](QByteArray token, SessionSecretStore::Error error) {
            if (!guard) return;
            if (guard->m_revisions.value(id) != revision || guard->m_forgetting.contains(id)) {
                guard->complete([done](QString message) { done({}, {}, message); }, tr("The saved-account operation was superseded."));
                return;
            }
            if (error == SessionSecretStore::Error::NotFound) {
                guard->m_accounts.remove(id);
                if (guard->m_currentAccountId == id) guard->m_currentAccountId.clear();
                guard->writeMetadata(guard->m_accounts, guard->currentAccountId());
                emit guard->accountsChanged();
            }
            if (!guard) return;
            if (error != SessionSecretStore::Error::None || token.isEmpty()) {
                guard->complete([done](QString message) { done({}, {}, message); },
                    secretErrorText(error == SessionSecretStore::Error::None ? SessionSecretStore::Error::NotFound : error));
                return;
            }
            // Round-2 findings 4/6: the ledger a load reports is whatever is
            // committed when its secret read completes. A mark or restore may
            // have committed while the read was in flight, so the snapshot
            // captured at enqueue time is re-read here; stale state must
            // never be handed to the caller.
            const auto fresh = guard->m_accounts.value(id);
            if (guard->m_revisions.value(id) != revision || guard->m_forgetting.contains(id)
                || fresh.id.isEmpty() || normalizedAccount(fresh).id != id) {
                guard->complete([done](QString message) { done({}, {}, message); },
                    tr("The saved account is no longer available."));
                return;
            }
            // exordy 4747312522 (PR #1107): a requirement that could not be
            // recorded yet must still block the saved-token resume; the durable
            // mark itself stays in the ledger for its guard re-check contract.
            if (guard->m_pendingReauthMarks.contains(id)) {
                guard->complete([done](QString message) { done({}, {}, message); },
                    tr("Your session has expired. Sign in again."));
                return;
            }
            guard->complete([done, fresh, token](QString message) { done(fresh, token, message); }, {});
        });
    });
}

void SessionVault::forget(const QString &id, Completion done)
{
    if (!validId(id)) {
        QTimer::singleShot(0, this, [done] { if (done) done(tr("The saved account identity is invalid.")); });
        return;
    }
    ++m_revisions[id];
    m_forgetting.insert(id);
    m_pendingReauthMarks.remove(id);
    m_pendingReauthMarkSeq.remove(id);
    // exordy 4749671541 (round 5): the durable intent is NOT retired here -
    // the row and its credential are removed by the queued step below, and
    // only once the row is genuinely gone may the requirement leave the
    // journal. A removal failure keeps the intent, so a restart still gates
    // the still-resumable row.
    if (m_currentAccountId == id) m_currentAccountId.clear();
    const QPointer<SessionVault> guard(this);
    emit accountsChanged();
    if (!guard) return;
    enqueue([this, id, done] {
        m_accounts.remove(id);
        const auto metadataError = writeMetadata(m_accounts, currentAccountId());
        if (metadataError.isEmpty()) {
            // The row is gone from the durable ledger: nothing can resume it
            // any more, so its unrecorded requirement retires now.
            m_reauthIntentIds.remove(id);
            m_reauthIntentStamps.remove(id);
            m_reauthReRecordAttempts.remove(id);
            persistReauthIntents(m_reauthIntentIds);
        }
        if (!m_backend) { complete(done, metadataError.isEmpty() ? secretErrorText(SessionSecretStore::Error::Unavailable) : metadataError); return; }
        const QPointer<SessionVault> guard(this);
        m_backend->remove(id, [guard, done, metadataError](SessionSecretStore::Error error) {
            if (!guard) return;
            guard->complete(done, !metadataError.isEmpty() ? metadataError
                : error == SessionSecretStore::Error::NotFound ? QString{} : secretErrorText(error));
        });
    });
}

} // namespace workspace
