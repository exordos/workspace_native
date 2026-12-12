#include "sticker-media.h"

#include "api-client.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QNetworkReply>
#include <QPointer>
#include <QSaveFile>
#include <QUuid>

namespace workspace {

namespace {
QString normalizeUuid(const QString &uuid)
{
    return uuid.trimmed().toLower();
}
} // namespace

StickerMediaStore::StickerMediaStore(ApiClient *api, QString cacheDir, QObject *parent)
    : QObject(parent), m_api(api), m_dir(QDir(cacheDir).absolutePath()),
      m_fileNamespace(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
    QDir().mkpath(m_dir);
    // One directory has one filesystem identity in the shared registry:
    // resolve symlinks and dot segments (a symlinked alias of a live
    // store's directory is that same directory, and keying the registry
    // by the raw path let an alias bypass shared ownership and sweep a
    // sibling's Ready previews). Fall back to the absolute path only if
    // canonicalization fails, e.g. a concurrently removed directory.
    if (const QString canonical = QDir(m_dir).canonicalPath(); !canonical.isEmpty())
        m_dir = canonical;
    // Register before the sweep so a sibling runtime already on this dir has
    // its live files protected by reclaimStaleFiles' shared-ownership check.
    liveStoresForDir()[m_dir].insert(this);
    reclaimStaleFiles();
    if (m_api) {
        connect(m_api, &ApiClient::sessionChanged, this, [this](quint64, bool sameOwnerRenewal) {
            if (!sameOwnerRenewal)
                clearPreviews();
        });
    }
}

StickerMediaStore::~StickerMediaStore()
{
    auto &siblings = liveStoresForDir()[m_dir];
    siblings.remove(this);
    if (siblings.isEmpty())
        liveStoresForDir().remove(m_dir);
    for (const auto &entry : std::as_const(m_entries))
        if (entry.state == State::Ready)
            QFile::remove(entry.path);
}

void StickerMediaStore::clearPreviews()
{
    // An already-loaded QML frame must never resolve to the next account's
    // file even when the new server uses the same sticker UUID.
    m_fileNamespace = QUuid::createUuid().toString(QUuid::WithoutBraces);
    for (const auto &entry : std::as_const(m_entries))
        if (entry.state == State::Ready)
            QFile::remove(entry.path);
    m_entries.clear();
    m_decodedSizes.clear();
    m_decodedOrder.clear();
    m_lru.clear();
    m_totalBytes = 0;
    emit changed();
}

StickerMediaStore::State StickerMediaStore::state(const QString &uuid) const
{
    return m_entries.value(normalizeUuid(uuid)).state;
}

void StickerMediaStore::setCacheDir(const QString &dir)
{
    const QString requested = QDir(dir).absolutePath();
    if (requested == m_dir)
        return; // already the taken dir: a takeover sweep here could only
                // delete files this very store still serves
    QDir().mkpath(requested);
    // Same single-identity rule as the constructor: taking the directory
    // through a symlink alias means the store is already on that directory,
    // and a genuinely different directory registers under one key only.
    const QString canonical = QDir(requested).canonicalPath();
    const QString target = canonical.isEmpty() ? requested : canonical;
    if (target == m_dir)
        return; // same filesystem identity reached through the alias: the
                // early-return protection must not be bypassed by spelling
    // The abandoned directory stops being ours the moment we redirect, so a
    // later store constructed over it legitimately reclaims its residue.
    // Retire the previews still served from there instead of leaving Ready
    // entries whose bytes a sibling sweep is free to delete: a store must
    // never report Ready for paths it no longer owns.
    clearPreviews();
    if (auto taken = liveStoresForDir().find(m_dir); taken != liveStoresForDir().end()) {
        taken->remove(this);
        if (taken->isEmpty())
            liveStoresForDir().erase(taken);
    }
    m_dir = target;
    liveStoresForDir()[m_dir].insert(this);
    reclaimStaleFiles();
}

// #1154: previews are runtime-only by contract - a clean teardown removes
// every Ready file (destructor) and every account switch removes the whole
// set (clearPreviews). What neither path can reach is the residue of a store
// instance that died abnormally (crash or kill): its files sit in the cache
// directory unindexed, invisible to the entry/byte budgets of every later
// lifetime. The store owns its cache directory, so taking the directory (at
// construction or via setCacheDir) reclaims that residue: depth-0 entries
// only - subdirectories are never traversed (a foreign tree inside the cache
// dir is not ours to delete), and a symlink is removed as a link, never
// followed to its target outside the directory. Shared ownership: each
// workspace runtime constructs its own controller over the same process
// CacheLocation, so a takeover sweep must never delete a file a live sibling
// store still serves - such an entry stays Ready and would never re-download
// the removed bytes. The sweep therefore skips every path a registered live
// sibling on this dir currently owns.
void StickerMediaStore::reclaimStaleFiles()
{
    QSet<QString> liveOwned;
    if (const auto siblings = liveStoresForDir().constFind(m_dir);
        siblings != liveStoresForDir().constEnd()) {
        for (StickerMediaStore *sibling : *siblings)
            if (sibling != this)
                liveOwned.unite(sibling->ownedPaths());
    }
    const QFileInfoList artifacts = QDir(m_dir).entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo &artifact : artifacts) {
        if (artifact.isDir() && !artifact.isSymLink())
            continue;
        if (liveOwned.contains(artifact.absoluteFilePath()))
            continue;
        QFile::remove(artifact.absoluteFilePath());
    }
}

QSet<QString> StickerMediaStore::ownedPaths() const
{
    QSet<QString> owned;
    for (const auto &entry : m_entries)
        if (entry.state == State::Ready)
            owned.insert(entry.path);
    return owned;
}

QHash<QString, QSet<StickerMediaStore *>> &StickerMediaStore::liveStoresForDir()
{
    static QHash<QString, QSet<StickerMediaStore *>> registry;
    return registry;
}

QString StickerMediaStore::localPath(const QString &uuid) const
{
    const auto entry = m_entries.value(normalizeUuid(uuid));
    return entry.state == State::Ready ? entry.path : QString();
}

QString StickerMediaStore::sanitizeFormat(const QString &format)
{
    // The catalog media.format becomes the cache file extension; keep it to a
    // short alphanumeric token so the path can never escape the cache dir.
    QString clean;
    for (const QChar ch : format.toLower())
        if ((ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
            || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9')))
            clean.append(ch);
    return clean.isEmpty() ? QStringLiteral("png") : clean.left(8);
}

void StickerMediaStore::request(const QString &uuid, const QString &format)
{
    const QString id = normalizeUuid(uuid);
    if (id.isEmpty() || !m_api)
        return;
    const State current = m_entries.value(id).state;
    if (current == State::Downloading || current == State::Ready)
        return; // lazy-start coalescing; Ready is the reference's cacheMode reuse
    m_entries[id].state = State::Downloading;
    emit changed();
    beginDownload(id, sanitizeFormat(format));
}

void StickerMediaStore::beginDownload(const QString &uuid, const QString &format)
{
    QNetworkReply *reply = m_api->startStickerDownload(uuid);
    if (!reply) {
        m_entries[uuid].state = State::Failed;
        emit changed();
        return;
    }
    QPointer<StickerMediaStore> self(this);
    connect(reply, &QNetworkReply::finished, this, [self, reply, uuid, format, scope = m_fileNamespace] {
        reply->deleteLater();
        if (!self || scope != self->m_fileNamespace)
            return;
        const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && code == 200;
        QByteArray bytes = ok ? reply->readAll() : QByteArray();
        if (!ok || bytes.isEmpty() || bytes.size() > MaxEntryBytes) {
            // Reference: failed downloads keep the retry affordance, never a
            // partial or error body in the cache.
            if (self->m_entries.value(uuid).state == State::Downloading)
                self->m_entries[uuid].state = State::Failed;
            emit self->changed();
            return;
        }
        // A healthy status and nonempty bytes do not prove the asset is
        // decodable: validate the payload with QImageReader before the cache
        // write so a corrupt body takes the same Failed (retryable) path as
        // a failed download and no corrupt file is ever left behind.
        QImageReader probe;
        QBuffer probeBuffer(&bytes);
        probeBuffer.open(QIODevice::ReadOnly);
        probe.setDevice(&probeBuffer);
        if (!probe.canRead() || probe.read().isNull()) {
            if (self->m_entries.value(uuid).state == State::Downloading)
                self->m_entries[uuid].state = State::Failed;
            emit self->changed();
            return;
        }
        self->evictToFit(bytes.size());
        const QString path = QDir(self->m_dir).filePath(scope + QLatin1Char('-') + uuid + QLatin1Char('.') + format);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            self->m_entries[uuid].state = State::Failed;
            emit self->changed();
            return;
        }
        auto &entry = self->m_entries[uuid];
        entry.state = State::Ready;
        entry.path = path;
        entry.bytes = bytes.size();
        self->m_totalBytes += bytes.size();
        self->touchLru(uuid);
        // The budget may have been reclaimed from above while this reply was
        // in flight; trim from the oldest Ready entries (this one is newest).
        while ((self->m_totalBytes > MaxTotalBytes || self->m_lru.size() > MaxEntries)
               && self->m_lru.size() > 1) {
            const QString victim = self->m_lru.takeFirst();
            const auto dropped = self->m_entries.take(victim);
            // Decoded-size metadata leaves with its preview (see evictToFit).
            self->m_decodedSizes.remove(victim);
            self->m_decodedOrder.removeAll(victim);
            self->m_totalBytes -= dropped.bytes;
            QFile::remove(dropped.path);
        }
        emit self->changed();
    });
}

void StickerMediaStore::evictToFit(qint64 incomingBytes)
{
    while ((!m_lru.isEmpty() && m_totalBytes + incomingBytes > MaxTotalBytes)
           || m_lru.size() >= MaxEntries) {
        const QString victim = m_lru.takeFirst();
        const auto dropped = m_entries.take(victim);
        // exordy #1176: decoded-size metadata lives WITH its preview entry
        // (reference stores the preview inside cachedStickers and
        // rememberSticker drops the pair together).
        m_decodedSizes.remove(victim);
        m_decodedOrder.removeAll(victim);
        m_totalBytes -= dropped.bytes;
        QFile::remove(dropped.path);
    }
}

void StickerMediaStore::touchLru(const QString &uuid)
{
    m_lru.removeAll(uuid);
    m_lru.append(uuid);
}

// #1168 slice 2 (reference rememberPreview): a decoded size reported by the
// paint path is remembered per sticker, and its announcement drives the
// sticker-revision bump that re-renders the frame projection. Degenerate
// reports (missing uuid or non-positive side) are ignored so a layout pass
// with an unmeasured image can never wipe a remembered size.
void StickerMediaStore::rememberDecodedSize(const QString &uuid, int width, int height)
{
    if (uuid.isEmpty() || width <= 0 || height <= 0)
        return;
    const QString id = normalizeUuid(uuid);
    const QSize size(width, height);
    if (m_decodedSizes.value(id) == size) {
        // Re-report keeps the record (the frame is still using it) without a
        // redundant announcement, but renews it in the LRU order.
        m_decodedOrder.removeAll(id);
        m_decodedOrder.append(id);
        return;
    }
    m_decodedSizes.insert(id, size);
    m_decodedOrder.removeAll(id);
    m_decodedOrder.append(id);
    // exordy #1176 rounds 2/3: on overflow a record whose preview is gone or
    // never renders ("stale" - an orphan after eviction, a sizing report for
    // an uncached sticker, or an entry stuck in Failed/Downloading) is always
    // evicted BEFORE any record backed by a Ready preview, so a stale report
    // can never displace a live preview's size. With no stale records left
    // the least-recently reported record leaves.
    while (m_decodedOrder.size() > MaxEntries) {
        QString victim;
        for (const QString &candidate : std::as_const(m_decodedOrder)) {
            const auto found = m_entries.constFind(candidate);
            if (found == m_entries.constEnd() || found->state != State::Ready) {
                victim = candidate;
                break;
            }
        }
        if (victim.isEmpty())
            victim = m_decodedOrder.first();
        m_decodedOrder.removeAll(victim);
        m_decodedSizes.remove(victim);
    }
    emit changed();
}

QSize StickerMediaStore::decodedSize(const QString &uuid) const
{
    return m_decodedSizes.value(normalizeUuid(uuid));
}

} // namespace workspace
