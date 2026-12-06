#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
Q_MOC_INCLUDE("QNetworkReply")
class QWebSocket;
class QHttpMultiPart;

namespace workspace {

struct ApiResult {
    QJsonValue data;
    int status = 0;
    QByteArray nextMarker;
    QString error;
    // Kept on canonical HTTP errors too: draft conflicts carry the current
    // snapshot and its strong revision. Never retained for cancelled requests.
    QByteArray etag{};
    // Seconds parsed from the Retry-After response header (0 when absent).
    int retryAfterSeconds = 0;
    // True only when the request never completed at the transport level
    // (connection refused/reset/closed, or it timed out without completing):
    // reachability failed, not the server.
    bool transportFailed = false;
    bool completedAfterTokenRenewal = false;
    QByteArray mutationId{};

    bool ok() const { return status >= 200 && status < 300 && error.isEmpty(); }
};

class ApiClient final : public QObject {
    Q_OBJECT

public:
    enum class TokenRenewal { Cancel, AwaitReply };
    using Callback = std::function<void(const ApiResult &)>;

    // Opaque C++-only identity for one JSON request. No reply pointer, origin or
    // credential is exposed. The default identity never cancels a request.
    class RequestId {
    public:
        RequestId() = default;
        bool isValid() const { return m_serial != 0; }
        bool operator==(const RequestId &other) const { return m_serial == other.m_serial; }
        bool operator!=(const RequestId &other) const { return !(*this == other); }
    private:
        friend class ApiClient;
        explicit RequestId(quint64 serial) : m_serial(serial) {}
        quint64 m_serial = 0;
    };

    explicit ApiClient(QObject *parent = nullptr, bool allowLoopbackHttpForTests = false);
    ~ApiClient() override;

    bool setServer(const QUrl &origin, QString *error = nullptr);
    bool canSetServer(const QUrl &origin) const { return originAllowed(origin); }
    QUrl server() const { return m_server; }
    void setAccessToken(const QByteArray &token, bool sameOwnerRenewal = false);
    void clearSession();
    quint64 generation() const { return m_generation; }
    bool openRealtimeSocket(QWebSocket *socket, const QUrlQuery &cursor);
    // C++ transfer entrypoints keep credentials and the destination origin inside
    // this transport. Callers own streaming limits, completion and reply cleanup.
    // A successful upload reparents body to its reply; failure leaves it untouched.
    QNetworkReply *startFileUpload(QHttpMultiPart *body);
    QNetworkReply *startFileMetadata(const QString &uuid);
    QNetworkReply *startFileDownload(const QString &uuid);
    // #1118: sticker media rides the same authenticated binary transport as
    // file downloads but its own contracted route
    // (/stickers/{uuid}/actions/download). Same credential scoping; caller
    // owns the returned reply.
    QNetworkReply *startStickerDownload(const QString &uuid);
    // Issue #134: multipart avatar upload to the user avatar invoke endpoint.
    // Same credential scoping as the file transfers: token and destination stay
    // inside this transport. The caller owns the returned reply.
    QNetworkReply *startUserAvatarUpload(const QString &userUuid, const QByteArray &bytes,
        const QString &fileName, const QString &contentType);
    QNetworkReply *startChannelAvatarUpload(const QString &streamUuid, const QByteArray &bytes,
        const QString &fileName, const QString &contentType);
    // Issue #1181 (docs/NATIVE_DESKTOP_STICKER_IMPORT.md): multipart ZIP upload
    // to /stickers/actions/import_archive/invoke, field name `archive` per the
    // reference importStickerArchive. Same credential scoping as the avatar
    // uploads; the caller owns the returned reply.
    QNetworkReply *startStickerImportUpload(const QByteArray &bytes,
        const QString &fileName, const QString &contentType);
    // Issue #1182 (docs/NATIVE_DESKTOP_STICKER_EDITOR.md): single-card reads
    // and metadata writes for the sticker admin editor. GET/PUT
    // /stickers/{uuid} exactly as the reference stickerPath (the UUID is
    // lower-cased before hitting the wire). Same credential scoping; the
    // caller owns the returned reply.
    QNetworkReply *startStickerFetch(const QString &uuid);
    QNetworkReply *startStickerUpdate(const QString &uuid, const QByteArray &jsonBody);
    // #1183: hard delete for the sticker admin editor (reference
    // deleteSticker -> messengerDeleteJson(stickerPath(id))).
    QNetworkReply *startStickerDelete(const QString &uuid);
    // Shared transport for the card requests above: guards + credential
    // scoping in one place so GET/PUT/DELETE can never drift apart.
    QNetworkReply *startStickerCardRequest(const QString &verb, const QString &uuid,
        const QByteArray &jsonBody);

    RequestId request(const QByteArray &method, const QString &path, const QJsonValue &body,
                 const QUrlQuery &query, Callback callback, bool isPublic = false,
                 const QMap<QByteArray, QByteArray> &headers = {},
                 TokenRenewal renewal = TokenRenewal::Cancel);
    bool cancelRequest(RequestId id);

signals:
    void sessionChanged(quint64 generation, bool sameOwnerRenewal);
    void requestDispatched(QNetworkReply *reply);

private:
    friend class Session;
    struct Pending;
    QNetworkReply *startAvatarUpload(const QString &collection, const QString &uuid,
        const QByteArray &bytes, const QString &fileName, const QString &contentType);
    bool originAllowed(const QUrl &origin) const;
    void invalidateRequests(bool sameOwnerRenewal = false);
    void finish(QNetworkReply *reply);
    void reject(Callback callback, const QString &message);
    QNetworkReply *startFileRequest(const QString &uuid, QHttpMultiPart *body, bool metadata);

    QNetworkAccessManager *m_network;
    QUrl m_server;
    QByteArray m_accessToken;
    quint64 m_generation = 0;
    bool m_allowLoopbackHttpForTests;
    QHash<QNetworkReply *, Pending *> m_pending;
    QHash<quint64, QNetworkReply *> m_requestReplies;
    QSet<QWebSocket *> m_sockets;
    QSet<QNetworkReply *> m_transfers;
};

} // namespace workspace
