#include "sticker-catalog.h"

#include "api-client.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QUrlQuery>

#include <cmath>

namespace workspace {

namespace {
QString normalizeUuid(const QString &uuid)
{
    return uuid.trimmed().toLower();
}
} // namespace

StickerCatalog::StickerCatalog(ApiClient *api, QObject *parent)
    : QObject(parent), m_api(api)
{
    // Issue #1152: a token renewal aborts in-flight lookups and their callbacks
    // die behind the generation fence below, so the superseded Pending rows must
    // be retired at the auth seam itself - otherwise every later pump coalesces
    // against them and the sticker stays "Loading stickers..." for the whole
    // session. Unknown is recoverable: the next resolve requeues under the new
    // generation (Ready/Unavailable entries are untouched here, unlike the
    // pre-#1071 whole-ledger reset that would drop confirmed cards).
    connect(m_api, &ApiClient::sessionChanged, this,
        [this](quint64 generation, bool) { retireSuperseded(generation); });
}

void StickerCatalog::retireSuperseded(quint64 generation)
{
    bool retired = false;
    for (auto it = m_pendingGeneration.begin(); it != m_pendingGeneration.end();) {
        if (it.value() < generation && m_states.value(it.key()) == State::Pending) {
            m_states.insert(it.key(), State::Unknown);
            it = m_pendingGeneration.erase(it);
            retired = true;
        } else {
            ++it;
        }
    }
    if (retired)
        emit changed();
}

QSize StickerCatalog::framedSize(int width, int height)
{
    // #1168 reference DEFAULT/MAX at 44e8de28: scale = min(1, 240 / max(w, h))
    // applies to BOTH sides and the old MIN_FRAME_SIZE 112 clamp is deleted -
    // the frame follows the sticker's own aspect ratio. Unknown dims keep the
    // DEFAULT_FRAME_SIZE square only.
    constexpr int kDefault = 160;
    constexpr int kMax = 240;
    if (width <= 0 || height <= 0)
        return QSize(kDefault, kDefault);
    const double scale = qMin(1.0, static_cast<double>(kMax) / static_cast<double>(qMax(width, height)));
    // round() on the reference side is round-half-up on positive values.
    const auto side = [scale](int value) {
        return qMax(1, static_cast<int>(std::llround(static_cast<double>(value) * scale)));
    };
    return QSize(side(width), side(height));
}

StickerCatalog::State StickerCatalog::state(const QString &uuid) const
{
    return m_states.value(normalizeUuid(uuid), State::Unknown);
}

QVariantMap StickerCatalog::card(const QString &uuid) const
{
    return m_cards.value(normalizeUuid(uuid));
}

void StickerCatalog::resolve(const QStringList &uuids)
{
    QStringList wanted;
    for (const QString &raw : uuids) {
        const QString uuid = normalizeUuid(raw);
        if (uuid.isEmpty())
            continue;
        const State current = m_states.value(uuid, State::Unknown);
        if (current != State::Unknown)
            continue; // Ready/Unavailable are authoritative; Pending coalesces.
        m_states.insert(uuid, State::Pending);
        wanted.append(uuid);
    }
    if (wanted.isEmpty())
        return;
    emit changed();
    for (int offset = 0; offset < wanted.size(); offset += BatchLimit)
        dispatch(wanted.mid(offset, BatchLimit));
}

void StickerCatalog::forgetPending(const QString &uuid)
{
    const QString id = normalizeUuid(uuid);
    if (m_states.value(id, State::Unknown) == State::Pending) {
        m_states.insert(id, State::Unknown);
        m_pendingGeneration.remove(id);
        emit changed();
    }
}

void StickerCatalog::dispatch(const QStringList &uuids)
{
    Q_ASSERT(!uuids.isEmpty());
    Q_ASSERT(uuids.size() <= BatchLimit);
    QUrlQuery query;
    for (const QString &uuid : uuids)
        query.addQueryItem(QStringLiteral("uuid"), uuid);
    query.addQueryItem(QStringLiteral("page_limit"), QString::number(PageLimit));
    const quint64 generation = m_api->generation();
    for (const QString &uuid : uuids)
        m_pendingGeneration.insert(uuid, generation); // #1152 fence tag
    QPointer<StickerCatalog> self(this);
    m_api->request("GET", QStringLiteral("/api/workspace/v1/messenger/stickers/"), QJsonValue(), query,
        [self, uuids, generation](const ApiResult &result) {
            if (!self || generation != self->m_api->generation()) {
                // Superseded session: drop like the reference revision fence.
                // #1152: also retire rows still tagged with THIS generation
                // (their abort/rejection can arrive after sessionChanged's
                // sweep); entries re-tagged under a newer generation stay.
                if (self)
                    self->retireSuperseded(generation + 1);
                return;
            }
            if (!result.ok() || !result.data.isArray()) {
                // Transient or malformed reply: only entries still Pending fall
                // back to Unknown so a later pass can retry; Ready is untouched.
                for (const QString &uuid : uuids) {
                    if (self->m_states.value(uuid, State::Unknown) == State::Pending) {
                        self->m_states.insert(uuid, State::Unknown);
                        self->m_pendingGeneration.remove(uuid);
                    }
                }
                emit self->changed();
                return;
            }
            QSet<QString> delivered;
            const QJsonArray items = result.data.toArray();
            for (const QJsonValue &value : items) {
                const QJsonObject item = value.toObject();
                const QString uuid = normalizeUuid(item.value(QStringLiteral("id")).toString());
                if (uuid.isEmpty() || !uuids.contains(uuid))
                    continue; // the batch only settles what it asked for
                QVariantMap card;
                for (const QString &key : item.keys())
                    card.insert(key, item.value(key).toVariant());
                self->m_cards.insert(uuid, card);
                self->m_states.insert(uuid, State::Ready);
                self->m_pendingGeneration.remove(uuid);
                delivered.insert(uuid);
                emit self->resolved(uuid);
            }
            // A well-formed batch reply that omits a requested uuid is the
            // reference's confirmed miss (isStickerUnavailableError shape).
            for (const QString &uuid : uuids) {
                if (!delivered.contains(uuid) && self->m_states.value(uuid, State::Unknown) == State::Pending) {
                    self->m_states.insert(uuid, State::Unavailable);
                    self->m_pendingGeneration.remove(uuid);
                }
            }
            emit self->changed();
        });
}

} // namespace workspace
