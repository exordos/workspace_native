#pragma once

#include <QHash>
#include <QList>
#include <QSet>
#include <QSize>
#include <QObject>
#include <QString>

namespace workspace {

class ApiClient;

// Issue #1118: authenticated sticker media downloads with a bounded runtime
// preview cache. Reference oracle workspace_ui 593a1206
// features/sticker-media/sticker-media.ui.tsx + model/stickers/sticker.model.ts:
// media goes ONLY through GET /stickers/{uuid}/actions/download over the
// authenticated transport (a foreign media.url must never receive the bearer
// token - the caller validates the url before asking this store), downloads
// start lazily when a sticker bubble becomes visible, a failed download can be
// retried, and the preview cache is keyed by sticker uuid and capped at
// 64 entries / 32 MiB (reference caps). Failed is transient by contract:
// a retry re-dispatches (the reference shows the retry control on failure).
class StickerMediaStore final : public QObject {
    Q_OBJECT
public:
    static constexpr int MaxEntries = 64;
    static constexpr qint64 MaxTotalBytes = 32LL * 1024 * 1024;
    // A single download larger than the whole cache budget is rejected
    // outright (nothing could ever evict enough to admit it).
    static constexpr qint64 MaxEntryBytes = MaxTotalBytes;

    enum class State { Idle, Downloading, Ready, Failed };
    Q_ENUM(State)

    StickerMediaStore(ApiClient *api, QString cacheDir, QObject *parent = nullptr);
    ~StickerMediaStore() override;

    State state(const QString &uuid) const;
    // Test seam: redirect the cache dir (window/controller fixtures keep a
    // private tmp dir so downloads never touch the real user cache).
    void setCacheDir(const QString &dir);
    // Absolute local file path once Ready, empty otherwise.
    QString localPath(const QString &uuid) const;
    // Kick off (Idle/Unknown) or retry (Failed) a download. Downloading and
    // Ready are no-ops so every visible delegate can call this freely.
    // `format` is the sanitized catalog media.format (file extension).
    void request(const QString &uuid, const QString &format);

    // #1168 slice 2 (reference rememberPreview in sticker-media.ui.tsx): when
    // the catalog card carries no width/height, the paint path reports the
    // decoded pixel size once so later frame reads size from that metadata.
    // A valid report announces changed() so the projection re-renders.
    void rememberDecodedSize(const QString &uuid, int width, int height);
    QSize decodedSize(const QString &uuid) const;
    // Test seam: how many decoded-size records the store currently keeps.
    int decodedSizeRecordsForTest() const { return m_decodedSizes.size(); }

Q_SIGNALS:
    void changed();

private:
    struct Entry {
        State state = State::Idle;
        QString path;
        qint64 bytes = 0;
    };

    void beginDownload(const QString &uuid, const QString &format);
    // #1154: reclaim depth-0 artifacts a previous (killed) store lifetime
    // left in this cache directory; called whenever the store takes a dir.
    // Shared ownership: each workspace runtime constructs its own store over
    // the same CacheLocation, so the sweep skips files any live sibling on
    // this dir still serves (their Ready entries never re-download).
    void reclaimStaleFiles();
    // Absolute paths of this store's live Ready files (reclaim-safe set).
    QSet<QString> ownedPaths() const;
    // Process-wide live-store registry keyed by absolute cache dir. Main
    // thread only, like every other member of this store.
    static QHash<QString, QSet<StickerMediaStore *>> &liveStoresForDir();
    // Drop least-recently-ready entries until the incoming payload fits
    // (reference LRU shape; Downloading entries are never evicted).
    void evictToFit(qint64 incomingBytes);
    void touchLru(const QString &uuid);
    void clearPreviews();
    static QString sanitizeFormat(const QString &format);

    ApiClient *m_api;
    QString m_dir;
    QString m_fileNamespace;
    QHash<QString, Entry> m_entries;
    QHash<QString, QSize> m_decodedSizes; // #1168 slice 2 rememberPreview
    QList<QString> m_decodedOrder; // report order: oldest first, capped at MaxEntries
    QList<QString> m_lru; // oldest first; only Ready entries participate
    qint64 m_totalBytes = 0;
};

} // namespace workspace
