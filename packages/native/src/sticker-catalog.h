#pragma once

#include <QHash>
#include <QObject>
#include <QSize>
#include <QStringList>
#include <QVariantMap>

namespace workspace {

class ApiClient;

// Issue #1118: batch catalog resolution for sticker messages in history.
// Reference oracle workspace_ui 593a1206: features/sticker-message/
// sticker-message.ui.tsx (frame sizes) and shared/api/messenger-stickers.api.ts
// (getStickersPage: GET /stickers/ with repeated uuid= params, max 100 ids,
// page_limit=100; the collection payload is a top-level JSON array of cards).
// Per-uuid state machine: Unknown -> Pending -> Ready(dto) | Unavailable.
// A confirmed miss is a well-formed batch reply that omits the uuid; transport
// and malformed-reply errors restore Unknown so a later pass retries, while
// already-Ready cards keep their data (reference: transient errors keep the
// cached card). Replies from a superseded session generation are dropped.
class StickerCatalog final : public QObject {
    Q_OBJECT
public:
    enum class State { Unknown, Pending, Ready, Unavailable };
    Q_ENUM(State)

    // Reference sticker-catalog.api.ts / getStickersPage caps one batch at
    // 100 uuids; the native client sends page_limit=100 per its design doc.
    static constexpr int BatchLimit = 100;
    static constexpr int PageLimit = 100;

    explicit StickerCatalog(ApiClient *api, QObject *parent = nullptr);

    // Frame geometry oracle (sticker-message.ui.tsx:21-46):
    // DEFAULT 160, MIN 112, MAX 240; scale = min(1, 240 / max(w, h));
    // each side max(112, round(side * scale)). Missing, zero or negative
    // dims (the reference treats unknown/non-finite the same) yield 160x160.
    static QSize framedSize(int width, int height);

    State state(const QString &uuid) const;
    QVariantMap card(const QString &uuid) const;

    // Queue uuids for resolution. Ready/Unavailable are terminal for this
    // ledger (a confirmed miss is authoritative, same as the reference);
    // Pending coalesces duplicate requests within one pump.
    void resolve(const QStringList &uuids);
    // Re-open a Pending entry whose batch never settled (window layer retry).
    void forgetPending(const QString &uuid);

Q_SIGNALS:
    void resolved(const QString &uuid);
    void changed();

private:
    void dispatch(const QStringList &uuids);
    // Issue #1152: uuid -> request generation that made it Pending. Entries tagged
    // with a generation older than the caller's are retired back to Unknown at
    // the auth seam; a late reply from a retired generation must never touch an
    // entry already re-tagged under a newer generation.
    void retireSuperseded(quint64 generation);

    ApiClient *m_api;
    QHash<QString, State> m_states;
    QHash<QString, quint64> m_pendingGeneration;
    QHash<QString, QVariantMap> m_cards;
};

} // namespace workspace
