#include "sticker-picker-catalog.h"
#include "sticker-media.h"

#include <QJsonArray>
#include <QPointer>
#include <QUrlQuery>

namespace workspace {

namespace {
// The reference gate (messenger-stickers.api.ts getStickersPage): a trimmed
// query longer than 200 code points raises client-side and never requests.
constexpr int kMaxQueryCodePoints = 200;
} // namespace

StickerPickerCatalog::StickerPickerCatalog(ApiClient *api, QObject *parent)
    : QObject(parent), m_api(api)
{
}

QString StickerPickerCatalog::firstPageKey(bool favorite)
{
    return favorite ? QStringLiteral("fav") : QStringLiteral("all");
}

bool StickerPickerCatalog::parseSticker(const QJsonValue &value, const QUrl &serverBase,
                                        QVariantMap *out)
{
    // Strict mirror of isWorkspaceStickerDto: a malformed row fails the whole
    // page (the reference parseStrictDtoList throws on the first bad item).
    if (!value.isObject())
        return false;
    const auto item = value.toObject();
    const auto media = item.value("media").toObject();
    const QUuid uuid(item.value("id").toString());
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces)
            != item.value("id").toString().toLower())
        return false;
    if (!item.value("title").isString() || !item.value("alt_text").isString())
        return false;
    if (!item.value("emoji").isArray() || !item.value("tags").isArray())
        return false;
    const auto category = item.value("category").toString();
    if (category != QLatin1String("gif") && category != QLatin1String("sticker"))
        return false;
    const auto format = media.value("format").toString();
    if (format != QLatin1String("gif") && format != QLatin1String("webp")
            && format != QLatin1String("png"))
        return false;
    if (!media.value("url").isString())
        return false;
    for (const QString key : {QStringLiteral("width"), QStringLiteral("height")}) {
        if (media.contains(key)) {
            const int dimension = media.value(key).toInt();
            if (!media.value(key).isDouble() || dimension <= 0)
                return false;
        }
    }
    if (!item.value("is_favorite").isBool())
        return false;
    QStringList emoji, tags;
    for (const auto entry : item.value("emoji").toArray())
        if (!entry.isString())
            return false;
        else
            emoji << entry.toString();
    for (const auto entry : item.value("tags").toArray())
        if (!entry.isString())
            return false;
        else
            tags << entry.toString();
    out->clear();
    out->insert("uuid", item.value("id").toString());
    out->insert("title", item.value("title").toString());
    out->insert("alt", item.value("alt_text").toString());
    out->insert("emoji", emoji);
    out->insert("tags", tags);
    out->insert("category", category);
    out->insert("format", format);
    const auto url = serverBase.resolved(QUrl(media.value("url").toString()));
    // Only the canonical download endpoint on this workspace gets the
    // existing authenticated transport. A foreign preview stays unauthenticated.
    QUrl canonical = serverBase;
    canonical.setPath(QStringLiteral("/api/workspace/v1/messenger/stickers/%1/actions/download")
        .arg(uuid.toString(QUuid::WithoutBraces)));
    out->insert("authenticatedPreview", url == canonical);
    if (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http"))
        out->insert("url", url.toString());
    out->insert("width", media.contains("width") ? media.value("width").toInt() : 0);
    out->insert("height", media.contains("height") ? media.value("height").toInt() : 0);
    out->insert("favorite", item.value("is_favorite").toBool());
    return true;
}

void StickerPickerCatalog::useMediaStore(StickerMediaStore *store)
{
    m_mediaStore = store;
    connect(store, &StickerMediaStore::changed, this, [this] {
        ++m_previewRevision;
        emit previewChanged();
    });
}

QVariantMap StickerPickerCatalog::previewRow(const QString &uuid) const
{
    for (const auto &entry : m_rows) {
        const auto row = entry.toMap();
        if (row.value("uuid").toString() == uuid)
            return row;
    }
    return {};
}

void StickerPickerCatalog::requestPreview(const QString &uuid)
{
    const auto row = previewRow(uuid);
    if (m_mediaStore && row.value("authenticatedPreview").toBool())
        m_mediaStore->request(uuid, row.value("format").toString());
}

QUrl StickerPickerCatalog::previewSource(const QString &uuid, int revision) const
{
    Q_UNUSED(revision);
    const auto row = previewRow(uuid);
    if (!row.value("authenticatedPreview").toBool())
        return QUrl(row.value("url").toString());
    const auto path = m_mediaStore ? m_mediaStore->localPath(uuid) : QString();
    return path.isEmpty() ? QUrl() : QUrl::fromLocalFile(path);
}

void StickerPickerCatalog::requestPage(bool favorite, const QString &query,
                                 const QString &marker, bool append)
{
    QUrlQuery params;
    if (!query.isEmpty())
        params.addQueryItem("q", query);
    if (favorite)
        params.addQueryItem("favorite", "true");
    // #1167: the reference picker sends no category - one merged sticker + GIF
    // list (sticker-picker.ui.tsx at 44e8de28 dropped the category Select).
    params.addQueryItem("page_limit", "50");
    if (!marker.isEmpty())
        params.addQueryItem("page_marker", marker);
    // No conditional requests: personalized pages must revalidate visibility.
    const int revision = m_revision;
    const QUrl serverBase = m_api->server();
    QPointer<StickerPickerCatalog> self(this);
    m_pageRequest = m_api->request("GET", "/api/workspace/v1/messenger/stickers/",
        QJsonValue(), params, [self, revision, favorite, query, append, serverBase](const ApiResult &reply) {
            if (!self || revision != self->m_revision)
                return; // superseded load or reset: the reference drops it the same way
            self->m_loading = false;
            self->m_loadingMore = false;
            if (!reply.ok()) {
                self->m_loadError = true;
                self->m_loadErrorIsAppend = append;
                self->catalogChanged();
                return;
            }
            if (!reply.data.isArray()) {
                self->m_loadError = true;
                self->m_loadErrorIsAppend = append;
                self->catalogChanged();
                return;
            }
            QVariantList parsed;
            for (const auto entry : reply.data.toArray()) {
                QVariantMap row;
                if (!parseSticker(entry, serverBase, &row)) {
                    self->m_loadError = true;
                    self->m_loadErrorIsAppend = append;
                    self->catalogChanged();
                    return;
                }
                parsed.append(row);
            }
            self->m_loadError = false;
            self->m_loadErrorIsAppend = false;
            const QString next = QString::fromUtf8(reply.nextMarker);
            if (append)
                self->m_rows.append(parsed);
            else
                self->m_rows = parsed;
            self->m_nextMarker = next;
            if (!append && query.isEmpty())
                self->m_firstPages.insert(firstPageKey(favorite),
                    Page{self->m_rows, next});
            self->catalogChanged();
        });
}

void StickerPickerCatalog::loadCatalog(bool favorite)
{
    ++m_revision;
    m_api->cancelRequest(m_pageRequest);
    m_query.clear();
    m_favorite = favorite;
    m_loading = true;
    m_loadingMore = false;
    m_loadError = false;
    m_loadErrorIsAppend = false;
    m_queryTooLong = false;
    // Immediate cache publish, then the background refresh (reference: the
    // picker renders firstPages[...] while load() revalidates).
    const auto cached = m_firstPages.constFind(firstPageKey(favorite));
    if (cached != m_firstPages.constEnd()) {
        m_rows = cached->rows;
        m_nextMarker = cached->nextMarker;
    } else {
        // #1155: rows and the next marker belong to the selected filter.
        // A cold filter must not inherit the previous filter's rows (they
        // stayed clickable under the loading overlay and could be sent for
        // the wrong filter) nor its pagination cursor (load more would have
        // combined the new filter with the old marker after a failure). The
        // reference shows pending/error with in-place retry for a cold
        // filter, so retire both until this filter's own reply lands.
        m_rows.clear();
        m_nextMarker.clear();
    }
    catalogChanged();
    requestPage(favorite, QString(), QString(), false);
}

void StickerPickerCatalog::search(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        loadCatalog(m_favorite);
        return;
    }
    int codePoints = 0;
    for (int i = 0; i < trimmed.size(); ++i)
        if (!trimmed.at(i).isLowSurrogate())
            ++codePoints; // one per BMP unit, astral pairs count once via the high half
    if (codePoints > kMaxQueryCodePoints) {
        // Reference raises before dispatch: no request at all this run.
        ++m_revision;
        m_api->cancelRequest(m_pageRequest);
        m_loading = false;
        m_loadingMore = false;
        m_queryTooLong = true;
        catalogChanged();
        return;
    }
    ++m_revision;
    m_api->cancelRequest(m_pageRequest);
    m_query = trimmed;
    m_loading = true;
    m_loadingMore = false;
    m_loadError = false;
    m_loadErrorIsAppend = false;
    m_queryTooLong = false;
    catalogChanged();
    requestPage(m_favorite, trimmed, QString(), false);
}

void StickerPickerCatalog::loadMore()
{
    if (m_nextMarker.isEmpty() || m_loadingMore || m_loading)
        return;
    ++m_revision;
    m_loadingMore = true;
    catalogChanged();
    requestPage(m_favorite, m_query, m_nextMarker, true);
}

void StickerPickerCatalog::retryLoad()
{
    if (m_loadErrorIsAppend)
        loadMore();
    else if (m_query.isEmpty())
        loadCatalog(m_favorite);
    else
        search(m_query);
}

void StickerPickerCatalog::toggleFavorite(const QString &uuid)
{
    if (uuid.isEmpty() || m_pendingFavorites.contains(uuid))
        return; // pendingFavorites suppresses double stars
    int index = -1;
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).toMap().value("uuid").toString() == uuid) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return;
    const QVariantMap row = m_rows.at(index).toMap();
    const bool target = !row.value("favorite").toBool();
    QVariantMap updated = row;
    updated.insert("favorite", target);
    m_rows[index] = updated; // optimistic flip
    m_pendingFavorites.append(uuid);
    m_mutationError.clear();
    catalogChanged();
    const QString path = QStringLiteral("/api/workspace/v1/messenger/stickers/%1/actions/%2/invoke")
                             .arg(uuid.toLower(), target ? QStringLiteral("star") : QStringLiteral("unstar"));
    QPointer<StickerPickerCatalog> self(this);
    m_api->request("POST", path, QJsonObject{}, QUrlQuery(),
        [self, uuid, index, target](const ApiResult &reply) {
            if (!self)
                return;
            self->m_pendingFavorites.removeAll(uuid);
            if (!reply.ok()) {
                QVariantMap rollback = self->m_rows.value(index).toMap();
                if (rollback.value("uuid").toString() == uuid) {
                    rollback.insert("favorite", !target);
                    self->m_rows[index] = rollback;
                }
                self->m_mutationError = reply.error.isEmpty()
                    ? QStringLiteral("favorite-action-failed") : reply.error;
            }
            self->catalogChanged();
        });
}

void StickerPickerCatalog::cancelLoad()
{
    ++m_revision;
    m_api->cancelRequest(m_pageRequest);
    m_loading = false;
    m_loadingMore = false;
    catalogChanged();
}

void StickerPickerCatalog::reset()
{
    ++m_revision;
    m_api->cancelRequest(m_pageRequest);
    m_firstPages.clear();
    m_rows.clear();
    m_nextMarker.clear();
    m_query.clear();
    m_pendingFavorites.clear();
    m_mutationError.clear();
    m_loading = false;
    m_loadingMore = false;
    m_loadError = false;
    m_loadErrorIsAppend = false;
    m_queryTooLong = false;
    catalogChanged();
}

void StickerPickerCatalog::setOwnerKey(const QString &ownerKey)
{
    if (ownerKey == m_ownerKey)
        return;
    m_ownerKey = ownerKey;
    reset();
}

} // namespace workspace
