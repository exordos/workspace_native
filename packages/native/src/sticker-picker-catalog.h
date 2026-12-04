#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include "api-client.h"

namespace workspace {

class StickerMediaStore;

// Workspace sticker catalog store (#1116,
// docs/NATIVE_DESKTOP_STICKER_CATALOG_PICKER.md). Clones the reference
// sticker.model.ts store semantics: first-page cache per favorite filter
// without a search term, a revision counter that drops superseded replies,
// optimistic favorite flips with rollback, and a 200 code-point query cap
// that never dispatches a request.
// Issue #1167 (docs/NATIVE_DESKTOP_STICKER_CATALOG_PICKER.md "Update #1167"):
// the reference picker dropped the category axis (upstream 1082953a) - one
// merged sticker + GIF list, so the cache key carries the favorite axis only.
class StickerPickerCatalog final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList rows READ rows NOTIFY catalogChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY catalogChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY catalogChanged)
    Q_PROPERTY(bool loadError READ loadError NOTIFY catalogChanged)
    Q_PROPERTY(bool loadErrorIsAppend READ loadErrorIsAppend NOTIFY catalogChanged)
    Q_PROPERTY(bool queryTooLong READ queryTooLong NOTIFY catalogChanged)
    Q_PROPERTY(QString mutationError READ mutationError NOTIFY catalogChanged)
    Q_PROPERTY(QStringList pendingFavorites READ pendingFavorites NOTIFY catalogChanged)
    Q_PROPERTY(bool hasNext READ hasNext NOTIFY catalogChanged)
    Q_PROPERTY(int revision READ revision NOTIFY catalogChanged)
    Q_PROPERTY(int previewRevision READ previewRevision NOTIFY previewChanged)

public:
    explicit StickerPickerCatalog(ApiClient *api, QObject *parent = nullptr);

    QVariantList rows() const { return m_rows; }
    bool loading() const { return m_loading; }
    bool loadingMore() const { return m_loadingMore; }
    bool loadError() const { return m_loadError; }
    bool loadErrorIsAppend() const { return m_loadErrorIsAppend; }
    bool queryTooLong() const { return m_queryTooLong; }
    QString mutationError() const { return m_mutationError; }
    QStringList pendingFavorites() const { return m_pendingFavorites; }
    bool hasNext() const { return !m_nextMarker.isEmpty(); }
    int revision() const { return m_revision; }
    int previewRevision() const { return m_previewRevision; }

    // favorite maps to the favorite=true filter; the list is the merged
    // sticker + GIF catalog (#1167, no category axis upstream).
    Q_INVOKABLE void loadCatalog(bool favorite);
    // A non-empty term searches the server (the reference debounces in the UI);
    // an empty term falls back to the plain filter combination load.
    Q_INVOKABLE void search(const QString &query);
    Q_INVOKABLE void loadMore();
    // Re-runs whichever request failed: the reference retry button calls
    // loadMore() again when the failure came from a paged load.
    Q_INVOKABLE void retryLoad();
    Q_INVOKABLE void toggleFavorite(const QString &uuid);
    Q_INVOKABLE void cancelLoad();
    Q_INVOKABLE void reset();
    // Built-in media uses the API client (Bearer never reaches an arbitrary
    // URL); the cache's local URL updates independently of selector rows.
    Q_INVOKABLE void requestPreview(const QString &uuid);
    Q_INVOKABLE QUrl previewSource(const QString &uuid, int revision) const;
    void useMediaStore(StickerMediaStore *store);

    // Re-scoping to another account/project drops every cached page so a
    // reply from the old runtime can never update the current view.
    void setOwnerKey(const QString &ownerKey);

signals:
    void catalogChanged();
    void previewChanged();

private:
    struct Page {
        QVariantList rows;
        QString nextMarker;
    };
    void requestPage(bool favorite, const QString &query,
                     const QString &marker, bool append);
    static bool parseSticker(const QJsonValue &value, const QUrl &serverBase,
                             QVariantMap *out);
    static QString firstPageKey(bool favorite);
    QVariantMap previewRow(const QString &uuid) const;

    ApiClient *m_api = nullptr;
    StickerMediaStore *m_mediaStore = nullptr;
    int m_previewRevision = 0;
    QString m_ownerKey;
    QString m_query;
    bool m_favorite = false;
    QVariantList m_rows;
    QString m_nextMarker;
    QHash<QString, Page> m_firstPages;
    QStringList m_pendingFavorites;
    QString m_mutationError;
    bool m_loading = false;
    bool m_loadingMore = false;
    bool m_loadError = false;
    bool m_loadErrorIsAppend = false;
    bool m_queryTooLong = false;
    int m_revision = 0;
    ApiClient::RequestId m_pageRequest;
};

} // namespace workspace
