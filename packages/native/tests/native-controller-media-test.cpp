#include "image-decode-fixtures.h"
#include "native-chat-crypto.h"
#include "support/heif-test-fixtures.h"
#include "support/native-test-harness.h"
#include "support/controller-media-fixtures.h"
#include "support/controller-identity-fixtures.h"
#include "sticker-catalog.h"
#include "sticker-media.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>
#include <atomic>
#include <memory>

class ControllerMediaTest final : public NativeControllerTestHarness {
    Q_OBJECT
private slots:
    void mediaViewerSlotsStageBytesAndMarkFailures()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes("PNG");
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            const auto path = request.target.path();
            if (path.contains(mvFileB))
                return Response{QJsonObject{}, 500};
            if (path.endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QCOMPARE(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(1).toMap().value("state").toString(), QStringLiteral("load-error"), 4000);
        const auto ready = viewer->items().at(0).toMap();
        const QUrl url(ready.value("url").toString());
        QVERIFY(url.isLocalFile());
        QFile staged(url.toLocalFile());
        QVERIFY(staged.open(QIODevice::ReadOnly));
        QCOMPARE(staged.readAll(), bytes);
        QCOMPARE(ready.value("name").toString(), QStringLiteral("m1.png"));
        QCOMPARE(viewer->items().at(1).toMap().value("url").toString(), QString());
    }

    void mediaViewerRetiredSessionIgnoresLateSlotCompletions()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes("PNG");
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        QList<std::function<void()>> releasedA, releasedB;
        fixture.files = [&](const Request &request) {
            const auto path = request.target.path();
            if (path.endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/png";
                return result;
            }
            const auto isB = path.contains(mvFileB);
            Response result{QJsonObject{{"uuid", isB ? mvFileB : mvFileA}, {"stream_uuid", streamId},
                {"name", isB ? QStringLiteral("b.png") : QStringLiteral("a.png")},
                {"content_type", "image/png"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
            auto &sink = isB ? releasedB : releasedA;
            result.defer = [&sink](std::function<void()> send) { sink.append(std::move(send)); };
            return result;
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList firstRows;
        firstRows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(firstRows, mvFileA));
        QTRY_VERIFY_WITH_TIMEOUT(!releasedA.isEmpty(), 2000);
        // Retire the session while its metadata response is still held...
        viewer->close();
        QVERIFY(!viewer->open());
        // ...and open a new session on another file before releasing it.
        QVariantList secondRows;
        secondRows << mediaViewerRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(secondRows, mvFileB));
        QCOMPARE(viewer->count(), 1);
        while (!releasedA.isEmpty())
            releasedA.takeFirst()();
        QTest::qWait(250);
        // A completion from the retired session must not touch the new slots.
        QCOMPARE(viewer->count(), 1);
        QCOMPARE(viewer->index(), 0);
        QCOMPARE(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("loading"));
        QTRY_VERIFY_WITH_TIMEOUT(!releasedB.isEmpty(), 2000);
        while (!releasedB.isEmpty())
            releasedB.takeFirst()();
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        QCOMPARE(viewer->items().at(0).toMap().value("name").toString(), QStringLiteral("b.png"));
    }

    void mediaViewerClosesWhenSessionOrConversationEnds()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QVERIFY(viewer->open());
        fixture.controller.logout();
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->open(), 2000);
    }

    // The gallery accepts image and video media references in document order
    // (workspace-message-list-media.lib.ts:20-31,44-66) and each slot carries
    // its media kind (workspace-media-viewer-item.lib.ts:22-26,48).
    void mediaViewerGalleryCarriesImageAndVideoSlotsInDocumentOrder()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA)
             << mediaViewerVideoRow("m2", mvFileB)
             << mediaViewerRow("m3", mvFileA)
             << mediaViewerVideoRow("m4", mvFileC);
        QVERIFY(viewer->openFromMessages(rows, mvFileB));
        QVERIFY(viewer->open());
        QCOMPARE(viewer->count(), 3);
        QCOMPARE(viewer->index(), 1);
        const auto items = viewer->items();
        QCOMPARE(items.at(0).toMap().value("uuid").toString(), mvFileA);
        QCOMPARE(items.at(0).toMap().value("kind").toString(), QStringLiteral("image"));
        QCOMPARE(items.at(1).toMap().value("uuid").toString(), mvFileB);
        QCOMPARE(items.at(1).toMap().value("kind").toString(), QStringLiteral("video"));
        QCOMPARE(items.at(2).toMap().value("uuid").toString(), mvFileC);
        QCOMPARE(items.at(2).toMap().value("kind").toString(), QStringLiteral("video"));
        // Opening on a video uuid anchors the start index on the video slot.
        QVERIFY(viewer->openFromMessages(rows, mvFileC));
        QCOMPARE(viewer->count(), 3);
        QCOMPARE(viewer->index(), 2);
        viewer->close();
    }

    // Issue #1157 (part of #1101): a decrypted encrypted row joins the gallery
    // through its decrypted text and the entry keeps the owning stream/key
    // identity (workspace_ui 9c27376 workspace-message-list-media.lib.ts:47-84;
    // the reference encryptedSource { streamUuid, keyUuid } is :75-80).
    void mediaViewerGalleryCarriesDecryptedChatEntriesWithIdentity()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        auto decrypted = mediaViewerRow("m2", mvFileB, QStringLiteral("e2ee"));
        decrypted.insert("decrypted", true);
        decrypted.insert("encryptionKeyUuid", chatKey);
        rows << decrypted;
        auto locked = mediaViewerRow("m3", mvFileC, QStringLiteral("e2ee"));
        locked.insert("decrypted", false);
        locked.insert("encryptionKeyUuid", chatKey);
        rows << locked;
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        // The decrypted row's image joins in document order; the locked row's
        // file stays out of the gallery (presentation gate, lib.ts:52-60).
        QCOMPARE(viewer->count(), 2);
        const auto plain = viewer->items().at(0).toMap();
        QCOMPARE(plain.value("uuid").toString(), mvFileA);
        QVERIFY(!plain.contains(QStringLiteral("keyUuid")));
        QVERIFY(!plain.contains(QStringLiteral("streamUuid")));
        const auto encrypted = viewer->items().at(1).toMap();
        QCOMPARE(encrypted.value("uuid").toString(), mvFileB);
        QCOMPARE(encrypted.value("keyUuid").toString(), chatKey);
        QCOMPARE(encrypted.value("streamUuid").toString(), streamId);
        // The locked file is not part of the collected gallery, so opening
        // on it is refused and the session stays untouched.
        QVERIFY(!viewer->openFromMessages(rows, mvFileC));
        QCOMPARE(viewer->count(), 2);
        viewer->close();
    }

    // Issue #1157 acceptance 3: the plain-chat gallery shape is byte-unchanged -
    // no identity fields are added when no encrypted row contributed.
    void mediaViewerGalleryPlainEntriesCarryNoIdentityFields()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerVideoRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QCOMPARE(viewer->count(), 2);
        const QStringList expected{"kind", "name", "state", "url", "uuid"};
        const auto items = viewer->items();
        for (const auto &entry : items) {
            QStringList keys = entry.toMap().keys();
            keys.sort();
            QCOMPARE(keys, expected);
        }
        viewer->close();
    }

    // Revocation contract: an entry lives only while its decrypted contribution
    // is still presented by the live row list. When the projection clears - key
    // material deleted or chat access revoked - the announced message commit
    // retires the staged gallery session with it.
    void mediaViewerEncryptedEntriesRetireWhenProjectionVanishes()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        auto decrypted = mediaViewerRow("m2", mvFileB, QStringLiteral("e2ee"));
        decrypted.insert("decrypted", true);
        decrypted.insert("encryptionKeyUuid", chatKey);
        rows << decrypted;
        QVERIFY(viewer->openFromMessages(rows, mvFileB));
        QCOMPARE(viewer->count(), 2);
        // Commit a different page: the fixture projects no chat key, so the
        // live rows present no decrypted contribution after this commit -
        // the shape the key-deletion and revoke paths announce.
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET")
                return {QJsonArray{ message(QStringLiteral("projection cleared")) }};
            return {message(QStringLiteral("answer")), 201};
        };
        QSignalSpy announce(viewer, &MediaViewerModel::mediaViewerChanged);
        fixture.controller.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{ return viewer->count() == 0; })(), 4000);
        QVERIFY(announce.count() >= 1);
    }

    // exo-review #1166 (medium): a key-material change in the selected stream
    // (a grant for ANOTHER key) first clears every prepared projection and
    // announces while re-preparation is still queued, so the live e2ee rows
    // transiently project "preparing"/"unavailable". That window is no proof
    // the slot's key or access is gone: only a confirmed loss - the row
    // vanished, or the key fact publishes as missing/locked - retires the
    // staged gallery (docs/NATIVE_DESKTOP_MEDIA_VIEWER.md retirement contract).
    void mediaViewerEncryptedEntriesSurviveTransientRepreparation()
    {
        Fixture fixture;
        fixture.encrypted = true;
        // The durable key vault identifies the account through an https origin
        // (SessionVault::accountId), so the session logs in through the
        // loopback TLS wrapper and the vault lease owner matches the session.
        LoopbackKeyTls tls{fixture.server.serverPort()};
        QVERIFY(tls.isListening());
        fixture.controller.login(tls.origin().toString(), "synthetic-user", "synthetic-password", "");
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.projects().size() == 1; }, 2000));
        fixture.controller.openProject(projectId);
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.streams().size() == 1; }, 2000));
        fixture.controller.selectStream(streamId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.topics().isEmpty(); }, 2000));
        fixture.controller.selectTopic(topicId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.busy(); }, 2000));
        QTemporaryDir vaultDir;
        QVERIFY(vaultDir.isValid());
        ControllerMemorySecrets secrets;
        NativeChatKeyVault vault(vaultDir.path(), &secrets);
        const auto cleanup = qScopeGuard([&] {
            fixture.controller.useChatKeys(nullptr);
            vault.close();
        });
        NativeChatKeyVault::Failure openFailure = NativeChatKeyVault::Failure::Unavailable;
        vault.open(tls.origin(), projectId, userId, "Synthetic gallery key device",
            [&openFailure](NativeChatKeyVault::Failure failure) { openFailure = failure; });
        QVERIFY(QTest::qWaitFor([&] { return openFailure != NativeChatKeyVault::Failure::Unavailable; }, 2000));
        QCOMPARE(openFailure, NativeChatKeyVault::Failure::None);
        fixture.controller.useChatKeys(&vault);
        // The gallery key: vault material plus a real ciphertext for the
        // encrypted media row, so the projection can reach "ready" both before
        // and after the grant event below.
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        const QByteArray chatKeyBytes(32, char(7));
        QCOMPARE(vault.put(vault.lease(), {streamId, chatKey}, chatKeyBytes, 0),
            NativeChatKeyVault::Failure::None);
        const auto sealed = NativeChatCrypto::encryptMessage(chatKeyBytes,
            mediaViewerRow("m2", mvFileB).value("displayContent").toString().toUtf8(), {streamId, chatKey});
        QVERIFY(static_cast<bool>(sealed));
        auto cipher = message(QString(), QStringLiteral("77777777-7777-4777-8777-777777777777"));
        QJsonObject cipherPayload;
        cipherPayload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
        cipherPayload.insert(QStringLiteral("key_uuid"), chatKey);
        cipherPayload.insert(QStringLiteral("content"), QString::fromLatin1(sealed.bytes.toBase64()));
        cipher["payload"] = cipherPayload;
        const auto plainBody = QStringLiteral(
            "Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=3)\n\nTail").arg(mvFileA);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET")
                return {QJsonArray{message(plainBody), cipher}};
            return {message(QStringLiteral("answer")), 201};
        };
        fixture.controller.refresh();
        // Premise one: the live projection presents the decrypted contribution.
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee") && row.value("decrypted").toBool())
                    return true;
            }
            return false;
        })(), 4000);
        auto *viewer = fixture.controller.mediaViewer();
        QVERIFY(viewer->openFromMessages(fixture.controller.messages(), mvFileB));
        QCOMPARE(viewer->count(), 2);
        // Premise two: the grant is announced while the e2ee row projects a
        // transient state (the clear happens before re-preparation completes).
        // The witness list is shared_ptr-captured: the connection can observe a
        // late messagesChanged pass during this case's own teardown (the chat
        // runtime reset re-announces), and a by-reference capture would dangle
        // once the locals are gone.
        const auto announcedStates = std::make_shared<QStringList>();
        const auto watch = QObject::connect(&fixture.controller, &NativeController::messagesChanged,
            &fixture.controller, [announcedStates, controller = &fixture.controller] {
                for (const auto &entry : controller->messages()) {
                    const auto row = entry.toMap();
                    if (row.value("kind").toString() == QLatin1String("e2ee"))
                        *announcedStates << row.value("encryptionState").toString();
                }
            });
        const QString otherKey{"eeeeeeee-0000-4000-8000-00000000ee99"};
        QCOMPARE(vault.put(vault.lease(), {streamId, otherKey}, QByteArray(32, char(9)), 0),
            NativeChatKeyVault::Failure::None);
        QVERIFY2(announcedStates->contains(QStringLiteral("preparing"))
            || announcedStates->contains(QStringLiteral("unavailable")),
            qPrintable(QStringLiteral("no transient announcement observed: %1").arg(announcedStates->join(QLatin1Char(',')))));
        // The re-preparation settles: the vault still holds chatKey, so the
        // row is decrypted again...
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            bool settled = false;
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee"))
                    settled = row.value("decrypted").toBool();
            }
            return settled;
        })(), 4000);
        // ...and the gallery never left: a grant for another key is not a loss.
        QVERIFY(viewer->open());
        QCOMPARE(viewer->count(), 2);
        // Confirmed loss still retires: deleting the gallery key from the vault
        // publishes the row as "missing" once re-preparation settles, and the
        // staged bytes must not stay browsable past that confirmation.
        QCOMPARE(vault.remove(vault.lease(), {streamId, chatKey}), NativeChatKeyVault::Failure::None);
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->open(), 4000);
    }

    // exordy round 2 (findings 1/2/4): a REJECTED preparation window projects
    // "unavailable" for as long as the window fingerprint stands, so grace must
    // never hang on that state alone. The vault is the revocation oracle: the
    // grace survives only while the slot's key material is confirmed present.
    void mediaViewerRevokedKeyRetiresRejectedPreparationWindow()
    {
        Fixture fixture;
        fixture.encrypted = true;
        LoopbackKeyTls tls{fixture.server.serverPort()};
        QVERIFY(tls.isListening());
        fixture.controller.login(tls.origin().toString(), "synthetic-user", "synthetic-password", "");
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.projects().size() == 1; }, 2000));
        fixture.controller.openProject(projectId);
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.streams().size() == 1; }, 2000));
        fixture.controller.selectStream(streamId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.topics().isEmpty(); }, 2000));
        fixture.controller.selectTopic(topicId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.busy(); }, 2000));
        QTemporaryDir vaultDir;
        QVERIFY(vaultDir.isValid());
        ControllerMemorySecrets secrets;
        NativeChatKeyVault vault(vaultDir.path(), &secrets);
        const auto cleanup = qScopeGuard([&] {
            fixture.controller.useChatKeys(nullptr);
            vault.close();
        });
        NativeChatKeyVault::Failure openFailure = NativeChatKeyVault::Failure::Unavailable;
        vault.open(tls.origin(), projectId, userId, "Synthetic gallery key device",
            [&openFailure](NativeChatKeyVault::Failure failure) { openFailure = failure; });
        QVERIFY(QTest::qWaitFor([&] { return openFailure != NativeChatKeyVault::Failure::Unavailable; }, 2000));
        QCOMPARE(openFailure, NativeChatKeyVault::Failure::None);
        fixture.controller.useChatKeys(&vault);
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        const QByteArray chatKeyBytes(32, char(7));
        QCOMPARE(vault.put(vault.lease(), {streamId, chatKey}, chatKeyBytes, 0),
            NativeChatKeyVault::Failure::None);
        const auto sealed = NativeChatCrypto::encryptMessage(chatKeyBytes,
            mediaViewerRow("m2", mvFileB).value("displayContent").toString().toUtf8(), {streamId, chatKey});
        QVERIFY(static_cast<bool>(sealed));
        auto cipher = message(QString(), QStringLiteral("77777777-7777-4777-8777-777777777777"));
        QJsonObject cipherPayload;
        cipherPayload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
        cipherPayload.insert(QStringLiteral("key_uuid"), chatKey);
        cipherPayload.insert(QStringLiteral("content"), QString::fromLatin1(sealed.bytes.toBase64()));
        cipher["payload"] = cipherPayload;
        const auto plainBody = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=3)\n\nTail").arg(mvFileA);
        // A page of more than 500 encrypted rows makes the preparation window
        // exceed its row cap (scheduleChatPreparation rejects it without ever
        // decrypting), which pins every unprepared row - the gallery key's row
        // included - on the persistent "unavailable" projection.
        const QString fillerKey{"eeeeeeee-0000-4000-8000-00000000ee55"};
        QJsonArray filler;
        for (int i = 0; i < 501; ++i) {
            const auto fillerUuid = QStringLiteral("f0000000-0000-4000-8000-%1").arg(i, 12, 10, QLatin1Char('0'));
            auto row = message(QString(), fillerUuid);
            QJsonObject payload;
            payload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
            payload.insert(QStringLiteral("key_uuid"), fillerKey);
            payload.insert(QStringLiteral("content"), QStringLiteral("eHg="));
            row["payload"] = payload;
            filler.append(row);
        }
        bool expanded = false;
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") {
                QJsonArray rows{message(plainBody), cipher};
                if (expanded) {
                    for (const auto &row : filler)
                        rows.append(row);
                }
                return {rows};
            }
            return {message(QStringLiteral("answer")), 201};
        };
        fixture.controller.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee") && row.value("decrypted").toBool())
                    return true;
            }
            return false;
        })(), 4000);
        auto *viewer = fixture.controller.mediaViewer();
        QVERIFY(viewer->openFromMessages(fixture.controller.messages(), mvFileB));
        QCOMPARE(viewer->count(), 2);
        expanded = true;
        fixture.controller.refresh();
        // Premise: the window settles rejected and the gallery row projects
        // "unavailable" for real (not a transient pass).
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee")
                    && row.value("encryptionKeyUuid").toString() == chatKey
                    && row.value("encryptionState").toString() == QLatin1String("unavailable"))
                    return true;
            }
            return false;
        })(), 4000);
        // The rejection alone is no proof of loss: the material still lives in
        // the vault, so the gallery stays browsable.
        QVERIFY(viewer->open());
        // The revocation is. Key deletion must retire the session even though
        // the row can never leave "unavailable" while the window stands.
        QCOMPARE(vault.remove(vault.lease(), {streamId, chatKey}), NativeChatKeyVault::Failure::None);
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->open(), 4000);
    }

    // exordy round 2 (finding 3): retention must validate the slot's own key
    // contribution. A sibling row that presents the same file under another
    // live key says nothing about the slot's revoked key.
    void mediaViewerRevokedKeyRetiresDespiteSameFileUnderAnotherKey()
    {
        Fixture fixture;
        fixture.encrypted = true;
        LoopbackKeyTls tls{fixture.server.serverPort()};
        QVERIFY(tls.isListening());
        fixture.controller.login(tls.origin().toString(), "synthetic-user", "synthetic-password", "");
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.projects().size() == 1; }, 2000));
        fixture.controller.openProject(projectId);
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.streams().size() == 1; }, 2000));
        fixture.controller.selectStream(streamId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.topics().isEmpty(); }, 2000));
        fixture.controller.selectTopic(topicId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.busy(); }, 2000));
        QTemporaryDir vaultDir;
        QVERIFY(vaultDir.isValid());
        ControllerMemorySecrets secrets;
        NativeChatKeyVault vault(vaultDir.path(), &secrets);
        const auto cleanup = qScopeGuard([&] {
            fixture.controller.useChatKeys(nullptr);
            vault.close();
        });
        NativeChatKeyVault::Failure openFailure = NativeChatKeyVault::Failure::Unavailable;
        vault.open(tls.origin(), projectId, userId, "Synthetic gallery key device",
            [&openFailure](NativeChatKeyVault::Failure failure) { openFailure = failure; });
        QVERIFY(QTest::qWaitFor([&] { return openFailure != NativeChatKeyVault::Failure::Unavailable; }, 2000));
        QCOMPARE(openFailure, NativeChatKeyVault::Failure::None);
        fixture.controller.useChatKeys(&vault);
        const QString galleryKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        const QString siblingKey{"eeeeeeee-0000-4000-8000-00000000ee06"};
        const QByteArray galleryBytes(32, char(7));
        const QByteArray siblingBytes(32, char(11));
        QCOMPARE(vault.put(vault.lease(), {streamId, galleryKey}, galleryBytes, 0),
            NativeChatKeyVault::Failure::None);
        QCOMPARE(vault.put(vault.lease(), {streamId, siblingKey}, siblingBytes, 0),
            NativeChatKeyVault::Failure::None);
        const auto sharedText = mediaViewerRow("m2", mvFileB).value("displayContent").toString();
        const auto sealedGallery = NativeChatCrypto::encryptMessage(galleryBytes, sharedText.toUtf8(), {streamId, galleryKey});
        QVERIFY(static_cast<bool>(sealedGallery));
        const auto sealedSibling = NativeChatCrypto::encryptMessage(siblingBytes, sharedText.toUtf8(), {streamId, siblingKey});
        QVERIFY(static_cast<bool>(sealedSibling));
        const auto makeCipherRow = [&](const QString &uuid, const QString &keyUuid, const QByteArray &sealedBytes) {
            auto row = message(QString(), uuid);
            QJsonObject payload;
            payload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
            payload.insert(QStringLiteral("key_uuid"), keyUuid);
            payload.insert(QStringLiteral("content"), QString::fromLatin1(sealedBytes.toBase64()));
            row["payload"] = payload;
            return row;
        };
        // Document order pins the gallery slot's identity: the FIRST contribution
        // for the file wins the dedupe, so the slot belongs to galleryKey.
        const auto galleryRow = makeCipherRow(QStringLiteral("77777777-7777-4777-8777-777777777777"), galleryKey, sealedGallery.bytes);
        const auto siblingRow = makeCipherRow(QStringLiteral("88888888-8888-4888-9888-888888888888"), siblingKey, sealedSibling.bytes);
        const auto plainBody = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=3)\n\nTail").arg(mvFileA);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET")
                return {QJsonArray{message(plainBody), galleryRow, siblingRow}};
            return {message(QStringLiteral("answer")), 201};
        };
        fixture.controller.refresh();
        // Premise: both encrypted rows reach the decrypted projection.
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            int decrypted = 0;
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee") && row.value("decrypted").toBool())
                    ++decrypted;
            }
            return decrypted == 2;
        })(), 4000);
        auto *viewer = fixture.controller.mediaViewer();
        QVERIFY(viewer->openFromMessages(fixture.controller.messages(), mvFileB));
        QCOMPARE(viewer->count(), 2);
        bool slotUnderGalleryKey = false;
        for (const auto &item : viewer->items()) {
            const auto map = item.toMap();
            if (map.value("uuid").toString() == mvFileB)
                slotUnderGalleryKey = map.value("keyUuid").toString() == galleryKey;
        }
        QVERIFY2(slotUnderGalleryKey, "the mvFileB slot must belong to the gallery key");
        // Revoke the slot's key while the sibling's key - presenting the very
        // same file - stays live. The sibling contribution must not carry the
        // revoked slot.
        QCOMPARE(vault.remove(vault.lease(), {streamId, galleryKey}), NativeChatKeyVault::Failure::None);
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->open(), 4000);
        // The sibling row keeps rendering: only the revoked slot was the loss.
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee")
                    && row.value("encryptionKeyUuid").toString() == siblingKey
                    && row.value("decrypted").toBool())
                    return true;
            }
            return false;
        })(), 4000);
    }

    // The transient grace is scoped to the slot's own SOURCE ROW, not to the
    // bare key. A sibling row sharing the
    // slot's key can sit in a rejected preparation window indefinitely, and its
    // vault-held material must never keep a VANISHED source row's staged slot
    // alive: only a live contribution or the mid-preparation presence of the
    // contributing row itself proves the slot is not lost.
    void mediaViewerRevokedKeyRetiresWhenSameKeySiblingOutlivesSourceRow()
    {
        Fixture fixture;
        fixture.encrypted = true;
        LoopbackKeyTls tls{fixture.server.serverPort()};
        QVERIFY(tls.isListening());
        fixture.controller.login(tls.origin().toString(), "synthetic-user", "synthetic-password", "");
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.projects().size() == 1; }, 2000));
        fixture.controller.openProject(projectId);
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.streams().size() == 1; }, 2000));
        fixture.controller.selectStream(streamId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.topics().isEmpty(); }, 2000));
        fixture.controller.selectTopic(topicId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.busy(); }, 2000));
        QTemporaryDir vaultDir;
        QVERIFY(vaultDir.isValid());
        ControllerMemorySecrets secrets;
        NativeChatKeyVault vault(vaultDir.path(), &secrets);
        const auto cleanup = qScopeGuard([&] {
            fixture.controller.useChatKeys(nullptr);
            vault.close();
        });
        NativeChatKeyVault::Failure openFailure = NativeChatKeyVault::Failure::Unavailable;
        vault.open(tls.origin(), projectId, userId, "Synthetic gallery key device",
            [&openFailure](NativeChatKeyVault::Failure failure) { openFailure = failure; });
        QVERIFY(QTest::qWaitFor([&] { return openFailure != NativeChatKeyVault::Failure::Unavailable; }, 2000));
        QCOMPARE(openFailure, NativeChatKeyVault::Failure::None);
        fixture.controller.useChatKeys(&vault);
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        const QByteArray chatKeyBytes(32, char(7));
        QCOMPARE(vault.put(vault.lease(), {streamId, chatKey}, chatKeyBytes, 0),
            NativeChatKeyVault::Failure::None);
        const auto sealedGallery = NativeChatCrypto::encryptMessage(chatKeyBytes,
            mediaViewerRow("m2", mvFileB).value("displayContent").toString().toUtf8(), {streamId, chatKey});
        QVERIFY(static_cast<bool>(sealedGallery));
        // The sibling shares the gallery key but contributes no media of its
        // own; while the preparation window stands rejected it projects
        // "unavailable", and its key material is still in the vault.
        const auto sealedSibling = NativeChatCrypto::encryptMessage(chatKeyBytes,
            QStringLiteral("Sibling note under the same key").toUtf8(), {streamId, chatKey});
        QVERIFY(static_cast<bool>(sealedSibling));
        const auto makeCipherRow = [&](const QString &uuid, const QByteArray &sealedBytes) {
            auto row = message(QString(), uuid);
            QJsonObject payload;
            payload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
            payload.insert(QStringLiteral("key_uuid"), chatKey);
            payload.insert(QStringLiteral("content"), QString::fromLatin1(sealedBytes.toBase64()));
            row["payload"] = payload;
            return row;
        };
        const auto sourceRow = makeCipherRow(
            QStringLiteral("77777777-7777-4777-8777-777777777777"), sealedGallery.bytes);
        const auto siblingRow = makeCipherRow(
            QStringLiteral("88888888-8888-4888-9888-888888888888"), sealedSibling.bytes);
        const auto plainBody = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=3)\n\nTail").arg(mvFileA);
        // Same rejection mechanism: more than 500
        // encrypted rows exceed the row cap and pin every unprepared row -
        // the sibling included - on the persistent "unavailable" projection.
        // The source row is ABSENT from this second page.
        const QString fillerKey{"eeeeeeee-0000-4000-8000-00000000ee55"};
        QJsonArray filler;
        for (int i = 0; i < 501; ++i) {
            const auto fillerUuid = QStringLiteral("f0000000-0000-4000-8000-%1").arg(i, 12, 10, QLatin1Char('0'));
            auto row = message(QString(), fillerUuid);
            QJsonObject payload;
            payload.insert(QStringLiteral("kind"), QStringLiteral("e2ee"));
            payload.insert(QStringLiteral("key_uuid"), fillerKey);
            payload.insert(QStringLiteral("content"), QStringLiteral("eHg="));
            row["payload"] = payload;
            filler.append(row);
        }
        bool sourceVanished = false;
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") {
                if (sourceVanished) {
                    QJsonArray rows{message(plainBody), siblingRow};
                    for (const auto &row : filler)
                        rows.append(row);
                    return {rows};
                }
                return {QJsonArray{message(plainBody), sourceRow}};
            }
            return {message(QStringLiteral("answer")), 201};
        };
        fixture.controller.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() == QLatin1String("e2ee") && row.value("decrypted").toBool())
                    return true;
            }
            return false;
        })(), 4000);
        auto *viewer = fixture.controller.mediaViewer();
        QVERIFY(viewer->openFromMessages(fixture.controller.messages(), mvFileB));
        QCOMPARE(viewer->count(), 2);
        sourceVanished = true;
        fixture.controller.refresh();
        // Premise: the source row is gone from the live window and a
        // SAME-KEY sibling is pinned "unavailable" by the rejected window,
        // while the vault still holds the key. Pre-fix this shape kept the
        // staged slot alive indefinitely on bare-key grace.
        QTRY_VERIFY_WITH_TIMEOUT(([&]{
            bool siblingUnavailable = false;
            bool sourceGone = true;
            for (const auto &entry : fixture.controller.messages()) {
                const auto row = entry.toMap();
                if (row.value("kind").toString() != QLatin1String("e2ee"))
                    continue;
                const auto id = row.value(QStringLiteral("id")).toString();
                if (id == QStringLiteral("88888888-8888-4888-9888-888888888888")
                    && row.value("encryptionKeyUuid").toString() == chatKey
                    && row.value("encryptionState").toString() == QLatin1String("unavailable"))
                    siblingUnavailable = true;
                if (id == QStringLiteral("77777777-7777-4777-8777-777777777777"))
                    sourceGone = false;
            }
            return siblingUnavailable && sourceGone;
        })(), 6000);
        // The sibling's vault-held key is not proof that THIS slot's source
        // row is recoverable: the source vanished, so this is a confirmed loss
        // and the whole session must retire.
        QTRY_VERIFY_WITH_TIMEOUT(!viewer->open(), 4000);
    }

    // Issue #1158 acceptance 3 (regression pin): a non-encrypted viewer
    // session is unaffected by key invalidation traffic. The viewer subscribes
    // the vault forwarding (NativeController::secretKeysChanged) and the
    // message announcements, but the invalidation re-scan is gated to
    // encrypted sessions; a key deletion - the shape that provably retires the
    // encrypted sessions above - must leave a plain gallery untouched.
    void mediaViewerPlainGallerySurvivesKeyInvalidationTraffic()
    {
        Fixture fixture;
        fixture.encrypted = true;
        LoopbackKeyTls tls{fixture.server.serverPort()};
        QVERIFY(tls.isListening());
        fixture.controller.login(tls.origin().toString(), "synthetic-user", "synthetic-password", "");
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.projects().size() == 1; }, 2000));
        fixture.controller.openProject(projectId);
        QVERIFY(QTest::qWaitFor([&] { return fixture.controller.streams().size() == 1; }, 2000));
        fixture.controller.selectStream(streamId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.topics().isEmpty(); }, 2000));
        fixture.controller.selectTopic(topicId);
        QVERIFY(QTest::qWaitFor([&] { return !fixture.controller.busy(); }, 2000));
        QTemporaryDir vaultDir;
        QVERIFY(vaultDir.isValid());
        ControllerMemorySecrets secrets;
        NativeChatKeyVault vault(vaultDir.path(), &secrets);
        const auto cleanup = qScopeGuard([&] {
            fixture.controller.useChatKeys(nullptr);
            vault.close();
        });
        NativeChatKeyVault::Failure openFailure = NativeChatKeyVault::Failure::Unavailable;
        vault.open(tls.origin(), projectId, userId, "Synthetic invalidation device",
            [&openFailure](NativeChatKeyVault::Failure failure) { openFailure = failure; });
        QVERIFY(QTest::qWaitFor([&] { return openFailure != NativeChatKeyVault::Failure::Unavailable; }, 2000));
        QCOMPARE(openFailure, NativeChatKeyVault::Failure::None);
        fixture.controller.useChatKeys(&vault);
        const QString chatKey{"eeeeeeee-0000-4000-8000-00000000ee04"};
        QCOMPARE(vault.put(vault.lease(), {streamId, chatKey}, QByteArray(32, char(7)), 0),
            NativeChatKeyVault::Failure::None);
        // A purely plain gallery: no encrypted contribution, no identity
        // fields on the slots.
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerVideoRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QCOMPARE(viewer->count(), 2);
        // The pinned contract compares slot identity (id + kind) in order, so
        // the regression pin cannot pass on a gallery whose slots were merely
        // replaced or reordered by the traffic.
        const auto slotIdentity = [&viewer] {
            QStringList identity;
            for (const auto &entry : viewer->items()) {
                const auto slot = entry.toMap();
                identity << QStringLiteral("%1:%2")
                                .arg(slot.value(QStringLiteral("uuid")).toString(),
                                    slot.value(QStringLiteral("kind")).toString());
            }
            return identity;
        };
        const QStringList identityBefore = slotIdentity();
        const QStringList expectedIdentity{
            mvFileA + QStringLiteral(":image"), mvFileB + QStringLiteral(":video")};
        QCOMPARE(identityBefore, expectedIdentity);
        // Invalidation traffic: the key deletion (proven to close encrypted
        // sessions in the cases above) plus a message commit and the session
        // announcements it carries. The plain gallery may settle its own slot
        // downloads but must never retire.
        QCOMPARE(vault.remove(vault.lease(), {streamId, chatKey}), NativeChatKeyVault::Failure::None);
        // Observe the commit half of the traffic instead of sleeping: the
        // refresh must actually land a history commit (revision advance)
        // before the survival asserts run, or the message-announcement leg
        // would slip past unchecked behind a delayed or failed request.
        const qulonglong revisionBefore = fixture.controller.historyCommitRevision();
        fixture.controller.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.historyCommitRevision() > revisionBefore, 6000);
        QVERIFY(viewer->open());
        QCOMPARE(slotIdentity(), identityBefore);
    }

    // Non-clicked video slots do not preload on open
    // (workspace-media-viewer.hook.ts:205-212); they start when navigation
    // reaches them (the lazyLoadRef contract, hook :137-151,260-283).
    void mediaViewerVideoSlotsLoadLazilyWhenNavigationReachesThem()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes("PNG");
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        int videoRequests = 0;
        fixture.files = [&](const Request &request) {
            const auto path = request.target.path();
            if (path.contains(mvFileB))
                ++videoRequests;
            if (path.endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/png";
                return result;
            }
            const auto isB = path.contains(mvFileB);
            return Response{QJsonObject{{"uuid", isB ? mvFileB : mvFileA}, {"stream_uuid", streamId},
                {"name", isB ? QStringLiteral("clip.mp4") : QStringLiteral("m1.png")},
                {"content_type", isB ? "video/mp4" : "image/png"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerVideoRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QCOMPARE(viewer->count(), 2);
        QCOMPARE(viewer->items().at(1).toMap().value("state").toString(), QStringLiteral("loading"));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        // The image slot loaded; the video slot is untouched until reached.
        QTest::qWait(250);
        QCOMPARE(videoRequests, 0);
        QCOMPARE(viewer->items().at(1).toMap().value("state").toString(), QStringLiteral("loading"));
        viewer->next();
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(1).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        QVERIFY(videoRequests > 0);
        const auto video = viewer->items().at(1).toMap();
        QCOMPARE(video.value("kind").toString(), QStringLiteral("video"));
        QCOMPARE(video.value("name").toString(), QStringLiteral("clip.mp4"));
        const QUrl url(video.value("url").toString());
        QVERIFY(url.isLocalFile());
        viewer->close();
    }

    // The video onError path replaces the slot with display-error and clears
    // the url while the uuid stays downloadable
    // (media-viewer-overlay.ui.tsx:75-90).
    void mediaViewerMarkDisplayErrorFollowsTheReferenceReplaceContract()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes("PNG");
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        // Out-of-range indexes and a closed session are no-ops.
        viewer->markSlotDisplayError(4);
        QCOMPARE(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"));
        viewer->markSlotDisplayError(0);
        const auto failed = viewer->items().at(0).toMap();
        QCOMPARE(failed.value("state").toString(), QStringLiteral("display-error"));
        QCOMPARE(failed.value("url").toString(), QString());
        QCOMPARE(failed.value("uuid").toString(), mvFileA);
        // A slot that is not ready keeps its state (the reference guards the
        // current item before replacing it).
        viewer->markSlotDisplayError(0);
        QCOMPARE(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("display-error"));
        viewer->close();
        viewer->markSlotDisplayError(0);
        QCOMPARE(viewer->count(), 0);
    }

    // Issue #638 sec 4.2: a HEIC image slot renders its staged original into
    // a decoded PNG on the render thread (QML Image cannot read ISO-BMFF);
    // the display URL points at the render, the staged original stays on
    // disk for download-by-uuid, and the metadata name is reported.
    void mediaViewerHeifSlotDisplaysDecodedRender()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(),
            QStringLiteral("ready"), 8000);
        const auto ready = viewer->items().at(0).toMap();
        QCOMPARE(ready.value("name").toString(), QStringLiteral("photo.heic"));
        QCOMPARE(ready.value("uuid").toString(), mvFileA); // download-by-uuid stays enabled
        const QUrl display(ready.value("url").toString());
        QVERIFY(display.isLocalFile());
        QVERIFY(display.toLocalFile().endsWith(QStringLiteral("slot-0-heif.png"))); // render, not the original
        const QImage image(display.toLocalFile());
        QVERIFY(!image.isNull());
        QCOMPARE(image.size(), QSize(48, 32));
        QCOMPARE(image.pixelColor(24, 16), QColor(0x46, 0x82, 0xb4));
        viewer->close();
    }

    // A corrupt HEIC container lands on display-error with the uuid kept
    // (file-card parity: download stays the reference's escape hatch), never
    // on load-error and never ready.
    void mediaViewerCorruptHeifSlotReplacesWithDisplayErrorKeepingUuid()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicTruncatedFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(),
            QStringLiteral("display-error"), 8000);
        const auto failed = viewer->items().at(0).toMap();
        QCOMPARE(failed.value("url").toString(), QString());
        QCOMPARE(failed.value("uuid").toString(), mvFileA);
        viewer->close();
    }

    // #670 review finding 2: the viewer HEIC render is bounded by the same
    // decode timeout as message previews. A stalled render settles the slot as
    // display-error (the uuid stays downloadable, file-card parity) while the
    // worker is still stuck, and the late successful render is discarded -
    // one settle per slot. The gate + shortened timeout make the 15 s path
    // deterministic (6x margin: 50 ms watchdog vs a >=300 ms guaranteed stall).
    void mediaViewerStalledHeifRenderTimesOutToDisplayError()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        MediaViewerModel::setHeifRenderGateForTests([] { QThread::msleep(300); });
        const auto restore = qScopeGuard([] { MediaViewerModel::setHeifRenderGateForTests(nullptr); });
        viewer->setHeifRenderTimeoutMsForTests(50);
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(),
            QStringLiteral("display-error"), 2000); // settles while the render is still stalled
        QTest::qWait(450); // the stalled render completes (successfully) after the timeout
        const auto settled = viewer->items().at(0).toMap();
        QCOMPARE(settled.value("state").toString(), QStringLiteral("display-error")); // late render discarded
        QCOMPARE(settled.value("url").toString(), QString());
        QCOMPARE(settled.value("uuid").toString(), mvFileA); // download-by-uuid stays enabled
        viewer->close();
    }

    // #688: destroying the viewer while the serial HEIC decode is stuck must
    // complete within a bounded time. The watchdog cannot interrupt an
    // in-flight libheif call (#670 accounting precedent), so the model must
    // abandon the worker thread instead of waiting on it without a bound.
    // Deterministic stall: the render gate guarantees >=5 s inside the decode
    // seam; a pre-fix destructor blocks on it and trips the bound.
    void mediaViewerStuckHeicDecodeShutdownIsBounded()
    {
        static std::atomic<bool> gateEntered{false};
        gateEntered.store(false);
        auto fixture = std::make_unique<Fixture>();
        FileClient files(&fixture->api);
        fixture->controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture->files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture->start());
        auto *viewer = fixture->controller.mediaViewer();
        MediaViewerModel::setHeifRenderGateForTests([] {
            gateEntered.store(true);
            QThread::msleep(5000); // uncatchable decode: longer than any shutdown bound
        });
        const auto restore = qScopeGuard([] { MediaViewerModel::setHeifRenderGateForTests(nullptr); });
        viewer->setHeifRenderTimeoutMsForTests(50); // slot settles while the render stays stuck
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_VERIFY_WITH_TIMEOUT(gateEntered.load(), 3000); // the worker is inside the stalled decode
        QElapsedTimer clock;
        clock.start();
        fixture.reset(); // destroys the controller and with it the viewer's destructor
        const qint64 teardownMs = clock.elapsed();
        QVERIFY2(teardownMs < 3000,
            qPrintable(QStringLiteral("shutdown took %1 ms with a stuck decode; "
                                      "expected the bounded abandon (<=2 s bound + margin)")
                           .arg(teardownMs)));
    }

    // #670 re-review: the render watchdog measures from the moment the serial
    // worker STARTS the render, never from the download. A slot queued behind
    // a stalled render must not burn its timeout in the queue: it stays
    // loading while queued and settles ready once its own render runs.
    void mediaViewerQueuedHeifRenderKeepsItsTimeoutUntilWorkerStart()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                if (request.target.path().contains(mvFileB))
                    QThread::msleep(150); // slot B joins the serial render queue after A has begun
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            const auto uuid = request.target.path().contains(mvFileB) ? mvFileB : mvFileA;
            return Response{QJsonObject{{"uuid", uuid}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        int calls = 0;
        MediaViewerModel::setHeifRenderGateForTests([&calls] { if (++calls == 1) QThread::msleep(300); });
        const auto restore = qScopeGuard([] { MediaViewerModel::setHeifRenderGateForTests(nullptr); });
        viewer->setHeifRenderTimeoutMsForTests(100);
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        // Slot A: its render started and stalled, so it times out ~100 ms later.
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(),
            QStringLiteral("display-error"), 2000);
        // Slot B spent all of that queued behind the stalled worker. Its own
        // render begins when A's stall ends and succeeds within its timeout,
        // so it must end ready (at the previous head the download-armed timer
        // expired while B was still queued and pinned display-error).
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(1).toMap().value("state").toString(),
            QStringLiteral("ready"), 3000);
        viewer->close();
    }

    // #670 re-review round: the queue itself is bounded. The watchdog cannot
    // kill the serial worker, so a render stuck mid-decode must not strand
    // later slots in loading forever: a slot that never gets worker start
    // settles display-error on its own queue bound (uuid stays downloadable,
    // file-card parity), and its late render is discarded by the fences.
    void mediaViewerQueuedHeifRenderBehindStuckWorkerBoundsToDisplayError()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            const auto uuid = request.target.path().contains(mvFileB) ? mvFileB : mvFileA;
            return Response{QJsonObject{{"uuid", uuid}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        // The serial worker is stuck for 600 ms inside slot A's render; B's
        // own render (once it finally starts) is fast.
        int calls = 0;
        MediaViewerModel::setHeifRenderGateForTests([&calls] { if (++calls == 1) QThread::msleep(600); });
        const auto restore = qScopeGuard([] { MediaViewerModel::setHeifRenderGateForTests(nullptr); });
        viewer->setHeifRenderTimeoutMsForTests(50);
        viewer->setHeifQueueTimeoutMsForTests(80);
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        // Slot A: started and stalled, its render watchdog settles it.
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(),
            QStringLiteral("display-error"), 2000);
        // Slot B: queued behind the stuck worker, never started - the queue
        // bound must settle it (~80 ms) long before the worker frees (~600 ms).
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(1).toMap().value("state").toString(),
            QStringLiteral("display-error"), 400);
        QTest::qWait(700); // the worker frees, B's late render runs and must be discarded
        const auto settled = viewer->items().at(1).toMap();
        QCOMPARE(settled.value("state").toString(), QStringLiteral("display-error")); // late render discarded
        QCOMPARE(settled.value("url").toString(), QString());
        QCOMPARE(settled.value("uuid").toString(), mvFileB); // download-by-uuid stays enabled
        viewer->close();
    }

    // #670 re-review round 3 (finding 4656047886): a healthy queue must not
    // expire late slots just because earlier healthy renders were being
    // processed. The bound measures worker STALL (gap between worker starts),
    // re-armed by every start - not each slot's absolute wait. Here three
    // renders are healthy (200 ms each, under the 800 ms render bound) but the
    // full drain (~600 ms) exceeds the 300 ms queue bound: the previous
    // per-slot absolute timer settled B and C to display-error before their
    // turn although the worker never stalled.
    void mediaViewerHealthyQueueDrainDoesNotExpireQueuedSlots()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = bytes;
                result.rawContentType = "image/heic";
                return result;
            }
            const QString uuid = request.target.path().contains(mvFileB) ? mvFileB
                : request.target.path().contains(mvFileC) ? mvFileC : mvFileA;
            return Response{QJsonObject{{"uuid", uuid}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        // Every render is healthy: 200 ms, far below the 800 ms render bound.
        MediaViewerModel::setHeifRenderGateForTests([] { QThread::msleep(200); });
        const auto restore = qScopeGuard([] { MediaViewerModel::setHeifRenderGateForTests(nullptr); });
        viewer->setHeifRenderTimeoutMsForTests(800);
        viewer->setHeifQueueTimeoutMsForTests(300); // shorter than the full drain
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA) << mediaViewerRow("m2", mvFileB)
             << mediaViewerRow("m3", mvFileC);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        // A stall-bound settles nothing here: worker starts at ~0/200/400 ms
        // keep re-arming the clock; every slot must render ready even though
        // B and C waited longer than the 300 ms queue bound.
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(2).toMap().value("state").toString(),
            QStringLiteral("ready"), 2500);
        QCOMPARE(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"));
        QCOMPARE(viewer->items().at(1).toMap().value("state").toString(), QStringLiteral("ready"));
        viewer->close();
    }

    // --- Issue #79: copy image to clipboard (docs/NATIVE_DESKTOP_CLIPBOARD_IMAGE.md) ---
    // Mirrors the Electron clipboard:writeImage handler measured at workspace_ui
    // 61dacef7 (main.ts:1054-1067, cap main.ts:50): over-cap payloads are
    // rejected before decoding, undecodable buffers never touch the clipboard,
    // and every failure is silent - no toast, clipboard left unchanged.

    static void setClipboardImageSentinel()
    {
        QImage sentinel(2, 2, QImage::Format_RGB32);
        sentinel.fill(0xffff0000u);
        QGuiApplication::clipboard()->setImage(sentinel);
    }

    static bool clipboardSentinelIntact()
    {
        const QImage image = QGuiApplication::clipboard()->image();
        return image.size() == QSize(2, 2) && image.pixelColor(0, 0) == QColor(0xff, 0, 0);
    }

    static QByteArray clipboardCopyFixturePng()
    {
        for (const auto &fixture : NativeDecodeFixtures)
            if (QString::fromLatin1(fixture.format) == QLatin1String("png"))
                return QByteArray::fromBase64(QByteArray(fixture.base64));
        return {};
    }

    // Fix round R1 observable: reset the process peak-RSS high-water mark
    // (writing 5 to /proc/self/clear_refs) so a copy path that pulls an
    // oversized file whole into memory shows up as a measurable jump.
    static void resetPeakResidentMemory()
    {
        QFile clear(QStringLiteral("/proc/self/clear_refs"));
        if (clear.open(QIODevice::WriteOnly)) {
            clear.write("5");
            clear.close();
        }
    }

    static qint64 peakResidentBytes()
    {
        QFile status(QStringLiteral("/proc/self/status"));
        if (!status.open(QIODevice::ReadOnly))
            return 0;
        const auto lines = QString::fromLatin1(status.readAll()).split(QLatin1Char('\n'));
        for (const auto &line : lines)
            if (line.startsWith(QLatin1String("VmHWM:")))
                return line.sliced(6).trimmed().split(QLatin1Char(' ')).first().toLongLong() * 1024;
        return 0;
    }

    void copyMessageImageWritesImageBytesToClipboard()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray png = clipboardCopyFixturePng();
        QVERIFY(!png.isEmpty());
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = png;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        const auto body = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=%2)\n\nTail")
            .arg(mvFileA).arg(png.size());
        const auto note = message(body, messageId);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") return {QJsonArray{note}};
            return {message("answer", returnedId), 201};
        };
        QVERIFY(fixture.start());
        QGuiApplication::clipboard()->clear();
        QVERIFY(fixture.controller.copyMessageImage(messageId));
        QTRY_VERIFY_WITH_TIMEOUT(!QGuiApplication::clipboard()->image().isNull(), 4000);
        // The locally generated fixture decodes to a solid 8x4 image.
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(8, 4));
    }

    void copyMessageImageUndecodableBytesLeaveClipboardUnchanged()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray junk("definitely not an image");
        int downloadHits = 0;
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(junk, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                ++downloadHits;
                Response result;
                result.rawBody = junk;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", junk.size()}, {"hash", sha}}};
        };
        const auto body = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=%2)\n\nTail")
            .arg(mvFileA).arg(junk.size());
        const auto note = message(body, messageId);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") return {QJsonArray{note}};
            return {message("answer", returnedId), 201};
        };
        QVERIFY(fixture.start());
        setClipboardImageSentinel();
        QVERIFY(fixture.controller.copyMessageImage(messageId));
        // The corrupt write must fail quietly: clipboard sentinel intact, no
        // error notice raised anywhere (reference shows no toast).
        QTRY_VERIFY_WITH_TIMEOUT(downloadHits >= 1, 4000);
        QTest::qWait(750);
        QVERIFY(clipboardSentinelIntact());
        QVERIFY(fixture.controller.error().isEmpty());
    }

    void copyMessageImageWithoutImageReferenceIsSilentNoop()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        fixture.files = [&](const Request &) { return Response{QJsonObject{}, 500}; };
        const auto note = message("plain text only, no media", messageId);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") return {QJsonArray{note}};
            return {message("answer", returnedId), 201};
        };
        QVERIFY(fixture.start());
        QGuiApplication::clipboard()->setText("sentinel text");
        QVERIFY(!fixture.controller.copyMessageImage(messageId));
        QVERIFY(!fixture.controller.copyMessageImage(QStringLiteral("00000000-0000-4000-8000-0000000000ff")));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("sentinel text"));
        // No media reference means no download attempt on the reference path.
        for (const auto &request : fixture.server.requests)
            QVERIFY(!request.target.path().contains("/files/"));
    }

    void clipboardImageBytesRejectsOversizedAndEmptyPayloads()
    {
        setClipboardImageSentinel();
        // A decodable png plus one byte over the 64 MiB cap: rejected before
        // any decode happens (main.ts:1084 order of checks).
        const QByteArray overCap = clipboardCopyFixturePng()
            + QByteArray(NativeController::ClipboardImageBytesLimit, '\0');
        QVERIFY(overCap.size() > NativeController::ClipboardImageBytesLimit);
        QVERIFY(!NativeController::clipboardImageBytes(overCap));
        QVERIFY(clipboardSentinelIntact());
        // Exactly at the cap passes the size gate but still fails to decode.
        QVERIFY(!NativeController::clipboardImageBytes(QByteArray(NativeController::ClipboardImageBytesLimit, 'x')));
        QVERIFY(clipboardSentinelIntact());
        // Empty payload behaves like nativeImage.isEmpty().
        QVERIFY(!NativeController::clipboardImageBytes(QByteArray()));
        QVERIFY(clipboardSentinelIntact());
        // The valid fixture passes and replaces the clipboard content.
        QVERIFY(NativeController::clipboardImageBytes(clipboardCopyFixturePng()));
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(8, 4));
    }

    // Fix round R1 (cid=4577117364, cid=4577117373): the shared bounded reader
    // behind both copy paths hands over at most cap + 1 bytes no matter how
    // much the source could still deliver.
    void clipboardBoundedReadStopsAtCapPlusOne()
    {
        class CountingDevice final : public QIODevice {
        public:
            explicit CountingDevice(qint64 total) : m_total(total) { open(QIODevice::ReadOnly); }
            qint64 provided() const { return m_provided; }
        protected:
            qint64 readData(char *data, qint64 maxLength) override
            {
                const qint64 count = qMin(maxLength, m_total - m_position);
                for (qint64 i = 0; i < count; ++i)
                    data[i] = '\x7f';
                m_position += count;
                m_provided += count;
                return count;
            }
            qint64 writeData(const char *, qint64 maxLength) override { return maxLength; }
            qint64 size() const override { return m_total; }
        private:
            qint64 m_total = 0, m_position = 0, m_provided = 0;
        };
        setClipboardImageSentinel();
        CountingDevice oversized(NativeController::ClipboardImageBytesLimit * 3);
        const auto bytes = NativeController::readClipboardBounded(oversized);
        QCOMPARE(bytes.size(), NativeController::ClipboardImageBytesLimit + 1);
        QCOMPARE(oversized.provided(), NativeController::ClipboardImageBytesLimit + 1);
        // The over-cap source is rejected by the shared write path having
        // cost only the cap plus one byte; the clipboard stays intact.
        QVERIFY(!NativeController::clipboardImageBytes(bytes));
        QVERIFY(clipboardSentinelIntact());
        // A payload exactly at the cap is handed over whole and untouched.
        CountingDevice exactlyAtCap(NativeController::ClipboardImageBytesLimit);
        QCOMPARE(NativeController::readClipboardBounded(exactlyAtCap).size(), NativeController::ClipboardImageBytesLimit);
        QCOMPARE(exactlyAtCap.provided(), NativeController::ClipboardImageBytesLimit);
    }

    void mediaViewerCopyWritesStagedImageBytes()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray png = clipboardCopyFixturePng();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = png;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        QVERIFY(viewer->copyCurrentImage());
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(8, 4));
    }

    void mediaViewerCopyRejectsFailedAndVideoSlots()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        fixture.files = [&](const Request &) { return Response{QJsonObject{}, 500}; };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        setClipboardImageSentinel();
        // Closed viewer: nothing to copy.
        QVERIFY(!viewer->copyCurrentImage());
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("load-error"), 4000);
        QVERIFY(!viewer->copyCurrentImage());
        QVERIFY(clipboardSentinelIntact());
        viewer->close();
        // Video slots never offer the copy action (showCopy is image-only).
        QVariantList videoRows;
        videoRows << mediaViewerVideoRow("m2", mvFileB);
        QVERIFY(viewer->openFromMessages(videoRows, mvFileB));
        QVERIFY(!viewer->copyCurrentImage());
        QVERIFY(clipboardSentinelIntact());
        viewer->close();
    }

    // Fix round R1 (cid=4577117364, cid=4577117373): the copy paths must bound
    // the bytes they read. A staged file over the 64 MiB clipboard cap is
    // rejected quietly, but reading it with readAll() first materialises the
    // whole payload - the test grows the staged slot file into a 200 MiB sparse
    // file (near-zero disk cost) and asserts peak RSS stays bounded, which an
    // unbounded readAll() cannot pass.
    void mediaViewerCopyRejectsOversizedStagedFileWithoutLoadingItWhole()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray png = clipboardCopyFixturePng();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                Response result;
                result.rawBody = png;
                result.rawContentType = "image/png";
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        auto *viewer = fixture.controller.mediaViewer();
        QVariantList rows;
        rows << mediaViewerRow("m1", mvFileA);
        QVERIFY(viewer->openFromMessages(rows, mvFileA));
        QTRY_COMPARE_WITH_TIMEOUT(viewer->items().at(0).toMap().value("state").toString(), QStringLiteral("ready"), 4000);
        const auto staged = QUrl(viewer->items().at(0).toMap().value("url").toString()).toLocalFile();
        {
            QFile file(staged);
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.resize(200 * 1024 * 1024));
        }
        setClipboardImageSentinel();
        resetPeakResidentMemory();
        const auto baseline = peakResidentBytes();
        // Over the cap: rejected silently, clipboard untouched, and the read is
        // bounded - the whole 200 MiB must never be loaded.
        QVERIFY(!viewer->copyCurrentImage());
        const auto growth = peakResidentBytes() - baseline;
        // The bound itself: a correct copy reads at most 64 MiB + 1 byte, so a
        // generous 96 MiB growth ceiling separates it from a 200 MiB readAll().
        QVERIFY2(growth < 96LL * 1024 * 1024,
            qPrintable(QStringLiteral("peak RSS grew by %1 MiB").arg(growth / (1024 * 1024))));
        QVERIFY(clipboardSentinelIntact());
        QVERIFY(fixture.controller.error().isEmpty());
        viewer->close();
    }

    // Fix round R1 (cid=4577117378): the download completion is bound to the
    // session that started it. A completion that lands after the identity is
    // switched must be discarded; it may not put the old session's image on the
    // system clipboard. The switch goes through Session::selectProject (the
    // same-token account-switch boundary), so the in-flight download still
    // completes after the identity moved on.
    void copyMessageImageCompletionAfterSessionEndIsDiscarded()
    {
        const QString otherProject = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
        bool secondProject = false;
        Fixture fixture;
        fixture.authentication = [&](const Request &request) {
            auto response = sessionResponse(request);
            if (request.target.path() == "/api/core/v1/iam/projects/")
                response.data = QJsonArray{QJsonObject{{"uuid", projectId}, {"name", "First project"}, {"status", "ACTIVE"}},
                    QJsonObject{{"uuid", otherProject}, {"name", "Second project"}, {"status", "ACTIVE"}}};
            if (secondProject && request.target.path().endsWith("/actions/introspect")) {
                auto raw = response.data.toObject();
                raw["project_id"] = otherProject;
                response.data = raw;
            }
            return response;
        };
        fixture.streams = [&](const Request &) {
            if (secondProject) return Response{QJsonArray{}};
            return Response{QJsonArray{QJsonObject{{"uuid", streamId}, {"project_id", projectId},
                {"name", "Native channel"}, {"encryption", false}}}};
        };
        fixture.topics = [&](const Request &) {
            if (secondProject) return Response{QJsonArray{}};
            return Response{QJsonArray{QJsonObject{{"uuid", topicId}, {"project_id", projectId},
                {"stream_uuid", streamId}, {"name", "Native topic"}}}};
        };
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray png = clipboardCopyFixturePng();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        int downloadRequests = 0;
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                ++downloadRequests;
                Response result;
                result.rawBody = png;
                result.rawContentType = "image/png";
                result.delay = 500; // the completion lands after the identity switch
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "m1.png"},
                {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        const auto body = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=%2)\n\nTail")
            .arg(mvFileA).arg(png.size());
        const auto note = message(body, messageId);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") return {QJsonArray{note}};
            return {message("answer", returnedId), 201};
        };
        fixture.controller.login(fixture.server.origin().toString(), "synthetic-user", "synthetic-password", "");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.projects().size(), 2, 2000);
        fixture.controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.authenticated(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.streams().size() == 1, 2000);
        fixture.controller.selectStream(streamId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.topics().isEmpty(), 2000);
        fixture.controller.selectTopic(topicId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.busy(), 2000);
        setClipboardImageSentinel();
        QVERIFY(fixture.controller.copyMessageImage(messageId));
        QTRY_VERIFY_WITH_TIMEOUT(downloadRequests >= 1, 4000);
        secondProject = true;
        fixture.session.selectProject(otherProject);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.authenticated(), 2000);
        // Let the delayed completion fire; it belongs to the retired identity.
        QTest::qWait(1500);
        // A stale completion must not put the previous session's image on the system clipboard.
        QVERIFY(clipboardSentinelIntact());
    }

    // Fix round R2 (cid=4577609973, cid=4577609975): the owner key alone is not
    // a completion fence. A project switch away and back re-creates the very
    // same creationOwnerKey, so a download dispatched before the detour would
    // pass the R1 fence after its session already retired and write its image
    // into the current clipboard. The controller now also fences on a session
    // generation that advances on every retirement boundary, and this test
    // stages the in-flight download with the mock's defer gate (no sleeps):
    // the response is delivered only after the session has returned to the
    // first project, and the reply's finish proves the delivery landed - so a
    // still-intact sentinel means the completion was discarded, not lost.
    void copyMessageImageCompletionAfterProjectRoundTripIsDiscarded()
    {
        const QString otherProject = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
        bool secondProject = false;
        std::function<void()> releaseDownload;
        Fixture fixture;
        fixture.authentication = [&](const Request &request) {
            auto response = sessionResponse(request);
            if (request.target.path() == "/api/core/v1/iam/projects/")
                response.data = QJsonArray{QJsonObject{{"uuid", projectId}, {"name", "First project"}, {"status", "ACTIVE"}},
                    QJsonObject{{"uuid", otherProject}, {"name", "Second project"}, {"status", "ACTIVE"}}};
            if (secondProject && request.target.path().endsWith("/actions/introspect")) {
                auto raw = response.data.toObject();
                raw["project_id"] = otherProject;
                response.data = raw;
            }
            return response;
        };
        fixture.streams = [&](const Request &) {
            if (secondProject) return Response{QJsonArray{}};
            return Response{QJsonArray{QJsonObject{{"uuid", streamId}, {"project_id", projectId},
                {"name", "Native channel"}, {"encryption", false}}}};
        };
        fixture.topics = [&](const Request &) {
            if (secondProject) return Response{QJsonArray{}};
            return Response{QJsonArray{QJsonObject{{"uuid", topicId}, {"project_id", projectId},
                {"stream_uuid", streamId}, {"name", "Native topic"}}}};
        };
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray png = clipboardCopyFixturePng();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        int downloadRequests = 0;
        fixture.files = [&](const Request &request) {
            if (request.target.path().endsWith("/actions/download")) {
                ++downloadRequests;
                Response result;
                result.rawBody = png;
                result.rawContentType = "image/png";
                // Hold only the in-flight copy dispatched below; the post-return
                // proof copy answers immediately.
                if (downloadRequests == 1)
                    result.defer = [&releaseDownload](std::function<void()> send) { releaseDownload = std::move(send); };
                return result;
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId},
                {"name", "m1.png"}, {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        const auto body = QStringLiteral("Head\n\n![m1.png](urn:image:%1?name=m1.png&content_type=image%2Fpng&size=%2)\n\nTail")
            .arg(mvFileA).arg(png.size());
        const auto note = message(body, messageId);
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") return {QJsonArray{note}};
            return {message("answer", returnedId), 201};
        };
        // Never leave the mock socket with an undelivered deferred gate if an
        // assertion below aborts the test.
        auto releaseOnExit = qScopeGuard([&] { if (releaseDownload) releaseDownload(); });
        fixture.controller.login(fixture.server.origin().toString(), "synthetic-user", "synthetic-password", "");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.controller.projects().size(), 2, 2000);
        fixture.controller.openProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.authenticated(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.streams().size() == 1, 2000);
        fixture.controller.selectStream(streamId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.topics().isEmpty(), 2000);
        fixture.controller.selectTopic(topicId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.busy(), 2000);
        setClipboardImageSentinel();
        QVERIFY(fixture.controller.copyMessageImage(messageId));
        QTRY_VERIFY_WITH_TIMEOUT(downloadRequests >= 1, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(bool(releaseDownload), 2000);
        // Track the in-flight download reply so the deferred delivery can be
        // proven (not assumed) once released.
        QPointer<QNetworkReply> inFlight;
        for (auto *reply : fixture.api.findChildren<QNetworkReply *>())
            if (!reply->isFinished() && reply->url().path().endsWith("/actions/download")) inFlight = reply;
        QVERIFY(inFlight);
        QVERIFY(!inFlight->isFinished());
        // Detour to the second project and back: the owner key the completion
        // sees at the end is identical to the one captured at dispatch.
        secondProject = true;
        fixture.session.selectProject(otherProject);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.authenticated(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.busy(), 2000);
        secondProject = false;
        fixture.session.selectProject(projectId);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.authenticated(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.streams().size() == 1, 2000);
        // Deliver the retired operation's response now.
        releaseDownload();
        releaseDownload = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(inFlight.isNull() || inFlight->isFinished(), 4000);
        // The response landed but the completion belongs to a retired session
        // generation: the clipboard keeps the sentinel even though the owner
        // key matches again.
        QVERIFY(clipboardSentinelIntact());
        // Non-vacuity: a fresh copy under the current generation still writes
        // the image through the very same pipeline. First let the returned
        // session re-open the conversation the message lives in.
        fixture.controller.selectStream(streamId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.topics().isEmpty(), 2000);
        fixture.controller.selectTopic(topicId);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller.messages().isEmpty(), 4000);
        QGuiApplication::clipboard()->clear();
        QVERIFY(fixture.controller.copyMessageImage(messageId));
        QTRY_VERIFY_WITH_TIMEOUT(!QGuiApplication::clipboard()->image().isNull(), 4000);
        QCOMPARE(QGuiApplication::clipboard()->image().size(), QSize(8, 4));
    }

    // Issue #680: a ready HEIC composer attachment must expose a decoded
    // preview produced by the bounded libheif decoder (reference parity:
    // docs/NATIVE_DESKTOP_HEIC_PREVIEWS.md sec 4.3). The tile can only render
    // what Qt's image reader understands, so the controller stages a decoded
    // PNG; the row keeps the ORIGINAL local path for sending either way.
    void composerReadyHeifAttachmentExposesDecodedPreview()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.method == "POST") {
                // Echo the multipart part type back (mirrors the backend), like the
                // FileClient-level HEIC test: the client compares the echo against its
                // own sniffed content type before accepting ready.
                QByteArray contentType("application/octet-stream");
                const auto lowered = request.rawBody.toLower();
                const auto namePos = lowered.indexOf("filename=\"photo.heic\"");
                if (namePos >= 0) {
                    const auto start = lowered.indexOf("content-type: ", namePos);
                    if (start >= 0) contentType = request.rawBody.mid(start + 14, request.rawBody.indexOf('\n', start) - start - 14);
                }
                return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                    {"content_type", QString::fromLatin1(contentType).trimmed()}, {"size_bytes", bytes.size()}, {"hash", sha}}, 201};
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("photo.heic");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(bytes);
        input.close();
        fixture.controller.attachFiles({QUrl::fromLocalFile(source)});
        QVariantMap ready;
        const auto readyRow = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() == "ready") { ready = row; return true; }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyRow(), 5000);
        QCOMPARE(ready.value("image").toBool(), true);
        // Sending keeps reading the original bytes through the row's path.
        QCOMPARE(QUrl(ready.value("path").toString()).toLocalFile(), source);
        QString preview;
        const auto previewReady = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() != "ready") continue;
                preview = row.value("preview").toString();
                return !preview.isEmpty();
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(previewReady(), 8000);
        const QUrl previewUrl(preview);
        QVERIFY2(previewUrl.isLocalFile(), qPrintable(preview));
        const QImage image(previewUrl.toLocalFile());
        QVERIFY2(!image.isNull(), qPrintable(previewUrl.toLocalFile()));
        QCOMPARE(image.size(), QSize(48, 32));
        QCOMPARE(image.pixelColor(24, 16), QColor(0x46, 0x82, 0xb4));
    }

    // exordy round-2 finding (#680): preview selection classified by the file
    // NAME while decode scheduling consulted the echoed upload metadata. A PNG
    // renamed to photo.heic got neither its own preview (the name said HEIC)
    // nor a staged decode (the echo said image/png). Both decisions must
    // consult the same stored upload metadata.
    void composerReadyPngRenamedToHeicKeepsOriginalPreview()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        QImage stamp(QSize(8, 4), QImage::Format_ARGB32);
        stamp.fill(QColor(0x12, 0x34, 0x56));
        QByteArray png;
        {
            QBuffer buffer(&png);
            QVERIFY(buffer.open(QIODevice::WriteOnly));
            QVERIFY(stamp.save(&buffer, "PNG"));
        }
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.method == "POST") {
                // The backend classifies the stored bytes, not the filename:
                // echo the part's sniffed content type back.
                QByteArray contentType("application/octet-stream");
                const auto lowered = request.rawBody.toLower();
                const auto namePos = lowered.indexOf("filename=\"photo.heic\"");
                if (namePos >= 0) {
                    const auto start = lowered.indexOf("content-type: ", namePos);
                    if (start >= 0) contentType = request.rawBody.mid(start + 14, request.rawBody.indexOf('\n', start) - start - 14);
                }
                return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                    {"content_type", QString::fromLatin1(contentType).trimmed()}, {"size_bytes", png.size()}, {"hash", sha}}, 201};
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/png"}, {"size_bytes", png.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("photo.heic");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(png);
        input.close();
        const int baseline = NativeController::uploadPreviewDecodeStartsForTest();
        fixture.controller.attachFiles({QUrl::fromLocalFile(source)});
        QVariantMap ready;
        const auto readyRow = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() == "ready") { ready = row; return true; }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyRow(), 5000);
        // The echo says PNG: the original IS renderable, so the row must
        // expose it directly instead of waiting for a decode nobody scheduled.
        QCOMPARE(QUrl(ready.value("preview").toString()).toLocalFile(), source);
        // And no HEIC decode was ever scheduled for this row.
        QCOMPARE(NativeController::uploadPreviewDecodeStartsForTest(), baseline);
    }

    // A corrupt container still uploads (the reference skips local probing for
    // HEIC and never caches a transport failure as content): the row stays
    // ready with an empty preview so the tile falls back to the file icon.
    void composerCorruptHeifAttachmentKeepsFileCardFallback()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicTruncatedFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.method == "POST") {
                // Echo the multipart part type back (mirrors the backend), like the
                // FileClient-level HEIC test: the client compares the echo against its
                // own sniffed content type before accepting ready.
                QByteArray contentType("application/octet-stream");
                const auto lowered = request.rawBody.toLower();
                const auto namePos = lowered.indexOf("filename=\"broken.heic\"");
                if (namePos >= 0) {
                    const auto start = lowered.indexOf("content-type: ", namePos);
                    if (start >= 0) contentType = request.rawBody.mid(start + 14, request.rawBody.indexOf('\n', start) - start - 14);
                }
                return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "broken.heic"},
                    {"content_type", QString::fromLatin1(contentType).trimmed()}, {"size_bytes", bytes.size()}, {"hash", sha}}, 201};
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "broken.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("broken.heic");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(bytes);
        input.close();
        fixture.controller.attachFiles({QUrl::fromLocalFile(source)});
        QVariantMap ready;
        const auto readyRow = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() == "ready") { ready = row; return true; }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyRow(), 5000);
        // Generous window for the decode attempt to have run and failed.
        QTest::qWait(1500);
        QCOMPARE(ready.value("name").toString(), QStringLiteral("broken.heic"));
        QCOMPARE(ready.value("preview").toString(), QString());
    }

    // Removing the attachment drops its decoded preview: the staged file is
    // deleted with the row, and a late decode completion cannot resurrect it.
    void composerHeifPreviewDroppedWithTheAttachment()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.method == "POST") {
                // Echo the multipart part type back (mirrors the backend), like the
                // FileClient-level HEIC test: the client compares the echo against its
                // own sniffed content type before accepting ready.
                QByteArray contentType("application/octet-stream");
                const auto lowered = request.rawBody.toLower();
                const auto namePos = lowered.indexOf("filename=\"photo.heic\"");
                if (namePos >= 0) {
                    const auto start = lowered.indexOf("content-type: ", namePos);
                    if (start >= 0) contentType = request.rawBody.mid(start + 14, request.rawBody.indexOf('\n', start) - start - 14);
                }
                return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                    {"content_type", QString::fromLatin1(contentType).trimmed()}, {"size_bytes", bytes.size()}, {"hash", sha}}, 201};
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("photo.heic");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(bytes);
        input.close();
        fixture.controller.attachFiles({QUrl::fromLocalFile(source)});
        QVariantMap ready;
        const auto readyRow = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() == "ready") { ready = row; return true; }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyRow(), 5000);
        QString preview;
        const auto previewReady = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() != "ready") continue;
                preview = row.value("preview").toString();
                return !preview.isEmpty();
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(previewReady(), 8000);
        const auto staged = QUrl(preview).toLocalFile();
        QVERIFY(QFile::exists(staged));
        fixture.controller.removeUpload(ready.value("id").toString());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.uploadEntries().isEmpty(), 2000);
        QVERIFY(!QFile::exists(staged));
    }

    // exordy review finding on #695: removing a HEIC attachment must cancel
    // its in-flight decode cooperatively. watcher->cancel() cannot stop a
    // running decode, so the worker observes a per-attachment token at every
    // stage boundary and inside libheif through cancel_decoding. The barrier
    // seam parks the worker inside its flight window, which makes the cancel
    // point deterministic instead of timing-sensitive.
    void composerHeifRemovalCancelsInFlightDecode()
    {
        Fixture fixture;
        FileClient files(&fixture.api);
        fixture.controller.useFiles(&files);
        const QByteArray bytes = heicFixture();
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        fixture.files = [&](const Request &request) {
            if (request.method == "POST") {
                QByteArray contentType("application/octet-stream");
                const auto lowered = request.rawBody.toLower();
                const auto namePos = lowered.indexOf("filename=\"photo.heic\"");
                if (namePos >= 0) {
                    const auto start = lowered.indexOf("content-type: ", namePos);
                    if (start >= 0) contentType = request.rawBody.mid(start + 14, request.rawBody.indexOf('\n', start) - start - 14);
                }
                return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                    {"content_type", QString::fromLatin1(contentType).trimmed()}, {"size_bytes", bytes.size()}, {"hash", sha}}, 201};
            }
            return Response{QJsonObject{{"uuid", mvFileA}, {"stream_uuid", streamId}, {"name", "photo.heic"},
                {"content_type", "image/heic"}, {"size_bytes", bytes.size()}, {"hash", sha}}};
        };
        QVERIFY(fixture.start());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("photo.heic");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        input.write(bytes);
        input.close();
        const int baseline = NativeController::uploadPreviewDecodeStartsForTest();
        QSemaphore workerReached;
        QSemaphore keepWorker;
        // A mid-test VERIFY abort must never leave the barrier installed: it
        // references stack semaphores the next test's worker would dangle on.
        const auto barrierGuard = qScopeGuard([&] {
            NativeController::setUploadPreviewBarrierForTest({});
            keepWorker.release();
        });
        NativeController::setUploadPreviewBarrierForTest([&] {
            workerReached.release();
            keepWorker.acquire();
        });
        fixture.controller.attachFiles({QUrl::fromLocalFile(source)});
        QVariantMap ready;
        const auto readyRow = [&] {
            for (const auto &value : fixture.controller.uploadEntries()) {
                const auto row = value.toMap();
                if (row.value("status").toString() == "ready") { ready = row; return true; }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(readyRow(), 5000);
        // The preview worker is in flight now, parked at the barrier right
        // before the decode stage.
        QVERIFY(workerReached.tryAcquire(1, 5000));
        // Remove the row while the worker is inside its flight window.
        fixture.controller.removeUpload(ready.value("id").toString());
        QTRY_VERIFY_WITH_TIMEOUT(fixture.controller.uploadEntries().isEmpty(), 2000);
        keepWorker.release();
        // With the worker unblocked, no entry into the decode stage may ever
        // be observed: the token stopped the job at its first checkpoint.
        QTest::qWait(1000);
        NativeController::setUploadPreviewBarrierForTest({});
        QCOMPARE(NativeController::uploadPreviewDecodeStartsForTest(), baseline);
    }

    // ---- issue #1118: sticker catalog batch resolution ----
    // Reference oracle: workspace_ui 593a1206 shared/api/messenger-stickers.api.ts
    // (getStickersPage: repeated uuid= params, page_limit cap 100, top-level
    // array payload) and features/sticker-message/sticker-message.ui.tsx:21-46
    // (frame size clamp formula).

    static QJsonObject stickerCard(const QString &uuid, int width = 64, int height = 64)
    {
        return QJsonObject{{"id", uuid},
            {"title", "card"},
            {"alt_text", "alt"},
            {"emoji", QJsonArray{"x"}},
            {"tags", QJsonArray{"fun"}},
            {"category", "fun"},
            {"media", QJsonObject{{"format", "png"},
                {"url", "/api/workspace/v1/messenger/stickers/" + uuid + "/actions/download"},
                {"width", width}, {"height", height}}},
            {"is_favorite", false}};
    }

    void stickerCatalogBatchResolvesReadyAndConfirmedMiss()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        const QString hitId = QStringLiteral("33333333-3333-4333-8333-333333333333");
        const QString missId = QStringLiteral("99999999-9999-4999-8999-999999999999");
        int calls = 0;
        QStringList batchIds;
        QStringList pageLimits;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                ++calls;
                const QUrlQuery query(request.target.query());
                const auto items = query.queryItems();
                for (const auto &item : items) {
                    if (item.first == QLatin1String("uuid"))
                        batchIds << item.second;
                    else if (item.first == QLatin1String("page_limit"))
                        pageLimits << item.second;
                }
                QJsonArray payload;
                if (batchIds.contains(hitId))
                    payload << stickerCard(hitId);
                return Response{payload};
            }
            return fallback(request);
        };
        StickerCatalog catalog(&fixture.api);
        // Upper-cased input proves uuid normalization (reference lowercases ids).
        catalog.resolve({hitId.toUpper(), missId});
        QCOMPARE(catalog.state(hitId), StickerCatalog::State::Pending);
        QCOMPARE(catalog.state(missId), StickerCatalog::State::Pending);
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(hitId), StickerCatalog::State::Ready, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(missId), StickerCatalog::State::Unavailable, 4000);
        QCOMPARE(calls, 1);
        const QStringList expectedIds{hitId, missId};
        QCOMPARE(batchIds, expectedIds);
        const QStringList expectedLimits{QStringLiteral("100")};
        QCOMPARE(pageLimits, expectedLimits);
        const QVariantMap card = catalog.card(hitId);
        QCOMPARE(card.value("id").toString(), hitId);
        QCOMPARE(card.value("media").toMap().value("width").toInt(), 64);
        // Terminal states never re-dispatch for the same uuids.
        catalog.resolve({hitId, missId});
        QTest::qWait(100);
        QCOMPARE(calls, 1);
    }

    void stickerCatalogChunksBatchesAtOneHundredIds()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QStringList sizes;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                const QUrlQuery query(request.target.query());
                int uuids = 0;
                const auto items = query.queryItems();
                for (const auto &item : items)
                    if (item.first == QLatin1String("uuid"))
                        ++uuids;
                sizes << QString::number(uuids);
                return Response{QJsonArray{}};
            }
            return fallback(request);
        };
        StickerCatalog catalog(&fixture.api);
        QStringList wanted;
        for (int i = 0; i < 150; ++i)
            wanted << QStringLiteral("77770000-0000-4000-8000-%1").arg(i, 12, 16, QLatin1Char('0'));
        catalog.resolve(wanted);
        QTRY_COMPARE_WITH_TIMEOUT(sizes.size(), 2, 4000);
        QCOMPARE(sizes.at(0), QStringLiteral("100"));
        QCOMPARE(sizes.at(1), QStringLiteral("50"));
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(wanted.last()), StickerCatalog::State::Unavailable, 4000);
        QCOMPARE(catalog.state(wanted.first()), StickerCatalog::State::Unavailable);
    }

    void stickerCatalogTransientFailureRestoresUnknownAndKeepsReadyCard()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        const QString keepId = QStringLiteral("22222222-2222-4222-8222-222222222222");
        const QString retryId = QStringLiteral("88888888-8888-4888-8888-888888888888");
        int calls = 0;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                ++calls;
                if (calls == 1)
                    return Response{QJsonArray{stickerCard(keepId, 512, 1024)}};
                if (calls == 2)
                    return Response{QJsonObject{}, 500}; // server-side failure
                return Response{QJsonArray{stickerCard(retryId)}};
            }
            return fallback(request);
        };
        StickerCatalog catalog(&fixture.api);
        catalog.resolve({keepId});
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(keepId), StickerCatalog::State::Ready, 4000);
        catalog.resolve({retryId});
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(retryId), StickerCatalog::State::Unknown, 4000);
        // Transient failure keeps the already-resolved card and its media.
        QCOMPARE(catalog.state(keepId), StickerCatalog::State::Ready);
        QCOMPARE(catalog.card(keepId).value("media").toMap().value("width").toInt(), 512);
        // A later pass retries the Unknown entry and settles it.
        catalog.resolve({retryId});
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(retryId), StickerCatalog::State::Ready, 4000);
    }

    // Issue #1152: a token renewal aborts an in-flight catalog lookup and the
    // generation fence drops its callback, so if the superseded Pending rows are
    // not retired at the auth seam every later pump coalesces against them and
    // the sticker stays "Loading stickers..." forever. The ledger must retire
    // the old-generation entries back to Unknown (a renew of the same account
    // keeps the session, so a retry is legitimate), the next resolve requeues
    // under the new generation, and a late reply from the retired generation
    // must never overwrite a card the new generation already settled.
    void stickerCatalogSameAccountRenewalRetiresStaleLookup()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        const QString id = QStringLiteral("6b100000-0000-4b10-8b10-000000000b10");
        int calls = 0;
        std::function<void()> releaseFirst;
        const auto gate = qScopeGuard([&]{ if (releaseFirst) releaseFirst(); });
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                    && request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")) {
                ++calls;
                if (calls == 1) {
                    // The superseded card (300 px) is held past the renewal.
                    Response held{QJsonArray{stickerCard(id, 300, 300)}};
                    held.defer = [&releaseFirst](std::function<void()> send)
                        { releaseFirst = std::move(send); };
                    return held;
                }
                return {QJsonArray{stickerCard(id, 64, 64)}}; // the renewed answer
            }
            return fallback(request);
        };
        StickerCatalog catalog(&fixture.api);
        catalog.resolve({id});
        QCOMPARE(catalog.state(id), StickerCatalog::State::Pending);
        // The mock server is a real HTTP hop: the GET lands on a later loop
        // pass, so the dispatch count is polled, never sampled (sibling
        // sticker pins use the same shape).
        QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 4000);
        QTRY_VERIFY(([&]{ return releaseFirst != nullptr; })());
        // Same-account renewal: the generation advances and the held lookup dies.
        fixture.api.setAccessToken("synthetic-renewed-catalog", true);
        // The superseded Pending row must fall back to Unknown (recoverable) at
        // the auth seam, never to a terminal miss.
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(id), StickerCatalog::State::Unknown, 4000);
        // The next conversation pump requeues the lookup under the new generation.
        catalog.resolve({id});
        QTRY_COMPARE_WITH_TIMEOUT(calls, 2, 4000);
        QTRY_COMPARE_WITH_TIMEOUT(catalog.state(id), StickerCatalog::State::Ready, 4000);
        QCOMPARE(catalog.card(id).value("media").toMap().value("width").toInt(), 64);
        // Releasing the superseded generation's reply must not overwrite the
        // settled card, flip the state or trigger another dispatch.
        releaseFirst();
        releaseFirst = nullptr;
        QTest::qWait(250);
        QCOMPARE(catalog.state(id), StickerCatalog::State::Ready);
        QCOMPARE(catalog.card(id).value("media").toMap().value("width").toInt(), 64);
        QCOMPARE(calls, 2);
    }

    void stickerCatalogFrameSizeMatchesReferenceFormula()
    {
        // #1168 reference sticker-message.ui.tsx @44e8de28: stickerFrameSize =
        // scale = min(1, 240 / max(w, h)) applied to BOTH sides, the old
        // MIN_FRAME_SIZE 112 clamp is deleted; only unknown dims use the
        // 160x160 default. The 240x96 row is the e2e/stickers.spec.ts pin.
        QCOMPARE(StickerCatalog::framedSize(64, 64), QSize(64, 64));
        QCOMPARE(StickerCatalog::framedSize(512, 1024), QSize(120, 240));
        QCOMPARE(StickerCatalog::framedSize(0, 0), QSize(160, 160));
        QCOMPARE(StickerCatalog::framedSize(-5, 40), QSize(160, 160));
        QCOMPARE(StickerCatalog::framedSize(112, 112), QSize(112, 112));
        QCOMPARE(StickerCatalog::framedSize(200, 200), QSize(200, 200));
        QCOMPARE(StickerCatalog::framedSize(500, 300), QSize(240, 144));
        QCOMPARE(StickerCatalog::framedSize(1000, 100), QSize(240, 24));
        QCOMPARE(StickerCatalog::framedSize(240, 240), QSize(240, 240));
        QCOMPARE(StickerCatalog::framedSize(300, 300), QSize(240, 240));
        QCOMPARE(StickerCatalog::framedSize(240, 96), QSize(240, 96));
    }

    // #1118 acceptance #3 at the store level: a failed preview download lands
    // in Failed (retry affordance), and the retry dispatches again and paints.
    void stickerMediaStoreFailedFirstAttemptRecoversOnRetry()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString uuid = QStringLiteral("f5000000-0000-4000-8000-000000000001");
        // #1153: the Ready path now demands a payload that actually decodes,
        // so this pin carries the shared valid PNG fixture instead of
        // placeholder bytes.
        const QByteArray payload = clipboardCopyFixturePng();
        QVERIFY(!payload.isEmpty());
        const QString route = QStringLiteral("/api/workspace/v1/messenger/stickers/")
            + uuid + QStringLiteral("/actions/download");
        int queries = 0;
        QList<QByteArray> authSeen;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET" && request.target.path() == route) {
                ++queries;
                authSeen << request.headers.value("authorization"); // mock lowercases header names
                if (queries == 1)
                    return Response{QJsonObject{}, 503};
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        StickerMediaStore store(&fixture.api, cache.filePath("previews"));
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Idle);
        store.request(uuid, QStringLiteral("png"));
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Downloading);
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Failed, 4000);
        QCOMPARE(queries, 1);
        // Failed is retryable (reference retry control): re-request dispatches.
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Ready, 4000);
        QCOMPARE(queries, 2);
        for (const auto &auth : authSeen)
            QVERIFY(auth.startsWith("Bearer ")); // authenticated transport (acceptance #5)
        const QString path = store.localPath(uuid);
        QVERIFY(path.startsWith(cache.filePath("previews")));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), payload);
        file.close();
        // Ready is the reference's cacheMode reuse: no further traffic.
        store.request(uuid, QStringLiteral("png"));
        QTest::qWait(100);
        QCOMPARE(queries, 2);
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Ready);
        // Keep the existing preview on same-account renewal, but a new
        // authenticated scope must remove it and fetch its own bytes.
        fixture.api.setAccessToken("renewed-sticker-token", true);
        QCOMPARE(store.localPath(uuid), path);
        fixture.api.setAccessToken("other-sticker-token");
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Idle);
        QVERIFY(!QFile::exists(path));
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Ready, 4000);
        QCOMPARE(queries, 3);
        QCOMPARE(authSeen.last(), QByteArray("Bearer other-sticker-token"));
        QVERIFY(store.localPath(uuid) != path);
    }

    // #1153: a normal HTTP status and nonempty bytes do not prove the asset
    // is usable. A corrupt 200 payload must NOT settle as Ready (the frame
    // would keep the loading placeholder while Qt reports a terminal
    // Image.Error and never offers Retry); it lands in the same recoverable
    // Failed state as a failed download, leaves no corrupt file in the cache,
    // and a retry fetches a valid payload that paints.
    void stickerMediaStoreCorruptPayloadBecomesRetryableFailure()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString uuid = QStringLiteral("f5000000-0000-4000-8000-000000000003");
        const QString route = QStringLiteral("/api/workspace/v1/messenger/stickers/")
            + uuid + QStringLiteral("/actions/download");
        int queries = 0;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET" && request.target.path() == route) {
                ++queries;
                Response result;
                result.rawBody = queries == 1
                    ? QByteArray("NOT-A-PNG-CORRUPT-BODY")
                    : clipboardCopyFixturePng();
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        StickerMediaStore store(&fixture.api, cache.filePath("previews"));
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Failed, 4000);
        QCOMPARE(queries, 1);
        // The corrupt bytes never reach the cache: the preview dir is empty.
        QDir dir(cache.filePath("previews"));
        QCOMPARE(dir.entryList(QDir::Files).size(), 0);
        QVERIFY(store.localPath(uuid).isEmpty());
        // Failed is retryable (reference retry affordance): the second
        // attempt dispatches, decodes and paints without any reset.
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Ready, 4000);
        QCOMPARE(queries, 2);
        const QString path = store.localPath(uuid);
        QVERIFY(!path.isEmpty());
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), clipboardCopyFixturePng());
    }

    void stickerMediaStoreCoalescesInFlightAndSanitizesFormat()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString uuid = QStringLiteral("f5000000-0000-4000-8000-000000000002");
        const QString route = QStringLiteral("/api/workspace/v1/messenger/stickers/")
            + uuid + QStringLiteral("/actions/download");
        int queries = 0;
        std::function<void()> releaseDownload;
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET" && request.target.path() == route) {
                ++queries;
                Response result;
                result.rawBody = clipboardCopyFixturePng(); // #1153 valid PNG
                result.rawContentType = "image/png";
                result.defer = [&](std::function<void()> send) { releaseDownload = send; };
                return result;
            }
            return fallback(request);
        };
        StickerMediaStore store(&fixture.api, cache.filePath("previews"));
        // A path-traversal-shaped format can never escape the cache dir.
        store.request(uuid, QStringLiteral("../../etc/passwd"));
        store.request(uuid, QStringLiteral("png")); // coalesces while Downloading
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(queries, 1, 4000);
        for (int i = 0; i < 40 && !releaseDownload; ++i)
            QTest::qWait(50);
        QVERIFY(releaseDownload);
        releaseDownload();
        releaseDownload = nullptr;
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuid), StickerMediaStore::State::Ready, 4000);
        const QString path = store.localPath(uuid);
        QVERIFY(path.startsWith(cache.filePath("previews")));
        QVERIFY(!path.contains(".."));
        // Sanitization keeps alphanumerics only, capped at 8 chars: the
        // traversal-shaped format becomes "etcpassw", nothing else survives.
        QVERIFY(path.endsWith(QStringLiteral(".etcpassw")));
        QTest::qWait(100);
        QCOMPARE(queries, 1);
    }

    // #1154: the on-disk budget must bound every file this cache owns across
    // store lifetimes. A store instance killed abnormally (crash, kill) never
    // runs its destructor, so its Ready preview files sit in the persistent
    // cache directory unindexed - neither counted nor evicted - for every
    // later lifetime. A store takes ownership of its cache directory at
    // construction and reclaims that directory's depth-0 artifacts then,
    // without ever traversing subdirectories or following a link out of it.
    void stickerMediaStoreReclaimsStaleFilesAcrossLifetimes()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString dirPath = cache.filePath(QStringLiteral("previews"));
        QDir().mkpath(dirPath);
        const QByteArray payload = clipboardCopyFixturePng();
        QVERIFY(!payload.isEmpty());
        // Three files left behind by a previous store instance that died:
        // live-shape names (namespace-sticker.ext) with decodable content.
        for (int i = 1; i <= 3; ++i) {
            const QString stalePath = QDir(dirPath).filePath(
                QStringLiteral("0dead000-0000-4000-8000-00000000000%1-"
                               "f5000000-0000-4000-8000-00000000000f.png")
                    .arg(i));
            QFile stale(stalePath);
            QVERIFY(stale.open(QIODevice::WriteOnly));
            stale.write(payload);
            stale.close();
        }
        // Artifacts the reclaim must NOT touch: a nested directory with a
        // file inside it (reclaim never traverses) and a symlink whose
        // target lives outside the cache directory (removed as a link,
        // never followed).
        const QString nestedDir = QDir(dirPath).filePath(QStringLiteral("nested"));
        QDir().mkpath(nestedDir);
        const QString outside = cache.filePath(QStringLiteral("outside.png"));
        {
            QFile outsideFile(outside);
            QVERIFY(outsideFile.open(QIODevice::WriteOnly));
            outsideFile.write(payload);
            outsideFile.close();
        }
        const QString nestedCopy = QDir(nestedDir).filePath(QStringLiteral("keep.png"));
        QVERIFY(QFile::copy(outside, nestedCopy));
        const QString linkPath = QDir(dirPath).filePath(QStringLiteral("link.png"));
        QVERIFY(QFile::link(outside, linkPath));

        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        const QString batchA = QStringLiteral("f5000000-0000-4000-8000-000000000011");
        const QString batchB = QStringLiteral("f5000000-0000-4000-8000-000000000012");
        {
            StickerMediaStore store(&fixture.api, dirPath);
            // Construction reclaims the dead instance's depth-0 artifacts
            // before any download starts: only the foreign subdirectory
            // remains, and the link's outside target survived.
            const QStringList survived =
                QDir(dirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
            QCOMPARE(survived, QStringList{QStringLiteral("nested")});
            QVERIFY(QFile::exists(nestedCopy));
            QVERIFY(QFile::exists(outside));
            QVERIFY(!QFile::exists(linkPath));
            // Disjoint batch A lands on the reclaimed directory.
            store.request(batchA, QStringLiteral("png"));
            QTRY_COMPARE_WITH_TIMEOUT(
                store.state(batchA), StickerMediaStore::State::Ready, 4000);
            QVERIFY(QFile::exists(store.localPath(batchA)));
        }
        {
            StickerMediaStore store(&fixture.api, dirPath);
            // Clean teardown removed batch A's preview; the second lifetime
            // finds nothing left to reclaim and its disjoint batch lands
            // within the same on-disk bounds.
            const QStringList survived =
                QDir(dirPath).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
            QCOMPARE(survived, QStringList{QStringLiteral("nested")});
            store.request(batchB, QStringLiteral("png"));
            QTRY_COMPARE_WITH_TIMEOUT(
                store.state(batchB), StickerMediaStore::State::Ready, 4000);
            QCOMPARE(QDir(dirPath).entryList(QDir::Files).size(), 1);
        }
    }

    // The takeover sweep must be shared-ownership safe. Each
    // workspace runtime constructs its own controller over the same process
    // CacheLocation, so a new store may reclaim only provably unowned
    // residue: a file a live store still serves stays on disk (its Ready
    // entry never re-downloads), everything else is still taken.
    void stickerMediaStoreOverlappingRuntimesShareTheDirectory()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString dirPath = cache.filePath(QStringLiteral("previews"));
        QDir().mkpath(dirPath);
        const QByteArray payload = clipboardCopyFixturePng();
        QVERIFY(!payload.isEmpty());
        // Residue of an earlier crashed runtime: unindexed, it must still be
        // reclaimed by the SECOND runtime's takeover sweep. It is written
        // only after runtime A is live: writing it earlier let A's own
        // construction sweep consume it, which made the takeover
        // reclamation assertion pass vacuously.
        const QString strayPath = QDir(dirPath).filePath(
            QStringLiteral("8dead800-0000-4000-8000-00000000000b-"
                           "f5000000-0000-4000-8000-00000000000f.png"));
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        const QString firstUuid = QStringLiteral("f5000000-0000-4000-8000-000000000011");
        const QString secondUuid = QStringLiteral("f5000000-0000-4000-8000-000000000012");
        StickerMediaStore runtimeA(&fixture.api, dirPath);
        runtimeA.request(firstUuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            runtimeA.state(firstUuid), StickerMediaStore::State::Ready, 4000);
        const QString firstPath = runtimeA.localPath(firstUuid);
        QVERIFY(QFile::exists(firstPath));
        // The crashed runtime's residue lands only now, while A is live, so
        // the reclamation below can only be B's takeover sweep.
        {
            QFile stray(strayPath);
            QVERIFY(stray.open(QIODevice::WriteOnly));
            stray.write(payload);
            stray.close();
        }
        QVERIFY(QFile::exists(strayPath));
        QString secondPath;
        {
            // A second runtime takes the same directory while A is live.
            StickerMediaStore runtimeB(&fixture.api, dirPath);
            // The takeover reclaims the dead runtime's residue...
            QVERIFY(!QFile::exists(strayPath));
            // ...but never a file a live store still serves: A keeps
            // reporting Ready and its bytes stay on disk.
            QCOMPARE(runtimeA.state(firstUuid), StickerMediaStore::State::Ready);
            QVERIFY(QFile::exists(firstPath));
            runtimeB.request(secondUuid, QStringLiteral("png"));
            QTRY_COMPARE_WITH_TIMEOUT(
                runtimeB.state(secondUuid), StickerMediaStore::State::Ready, 4000);
            secondPath = runtimeB.localPath(secondUuid);
            QVERIFY(QFile::exists(secondPath));
            QVERIFY(QFile::exists(firstPath));
        }
        // B's clean teardown removes only its own previews; A stays intact.
        QVERIFY(!QFile::exists(secondPath));
        QVERIFY(QFile::exists(firstPath));
        // A re-downloads its own uuid after nothing else needs the directory.
        runtimeA.request(secondUuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            runtimeA.state(secondUuid), StickerMediaStore::State::Ready, 4000);
    }

    // One directory must have one filesystem identity in the shared-ownership
    // registry (#1154 review): a store opened over a symlink that points at
    // another store's directory is the SAME directory. Keyed by the raw path
    // the alias missed the live store and the takeover sweep deleted its
    // Ready preview while the owning store still served it.
    void stickerMediaStoreDirectoryAliasSharesOneIdentity()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString dirPath = cache.filePath(QStringLiteral("previews"));
        QDir().mkpath(dirPath);
        const QString aliasPath = cache.filePath(QStringLiteral("previews-alias"));
        QVERIFY2(QFile(dirPath).link(aliasPath), "could not create symlink alias");
        const QByteArray payload = clipboardCopyFixturePng();
        QVERIFY(!payload.isEmpty());
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        const QString firstUuid = QStringLiteral("f5000000-0000-4000-8000-000000000021");
        StickerMediaStore runtimeA(&fixture.api, dirPath);
        runtimeA.request(firstUuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            runtimeA.state(firstUuid), StickerMediaStore::State::Ready, 4000);
        const QString firstPath = runtimeA.localPath(firstUuid);
        QVERIFY(QFile::exists(firstPath));
        {
            // A second runtime takes the directory THROUGH THE ALIAS.
            StickerMediaStore runtimeB(&fixture.api, aliasPath);
            // The alias is the same filesystem identity: A's live preview
            // is protected by the shared registry entry, not swept.
            QCOMPARE(runtimeA.state(firstUuid), StickerMediaStore::State::Ready);
            QVERIFY(QFile::exists(firstPath));
        }
        // B's teardown removed only its own previews; A is still intact.
        QVERIFY(QFile::exists(firstPath));
    }

    // Re-taking the directory a store already owns must not sweep that
    // store's own Ready previews: the takeover sweep must never delete
    // files the retaking store still serves.
    void stickerMediaStoreSameDirectoryRetakeKeepsReadyFiles()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QString dirPath = cache.filePath(QStringLiteral("previews"));
        QDir().mkpath(dirPath);
        const QByteArray payload = clipboardCopyFixturePng();
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        const QString uuid = QStringLiteral("f5000000-0000-4000-8000-000000000013");
        StickerMediaStore store(&fixture.api, dirPath);
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            store.state(uuid), StickerMediaStore::State::Ready, 4000);
        const QString path = store.localPath(uuid);
        QVERIFY(QFile::exists(path));
        // Re-take the very same directory: nothing is foreign, nothing is
        // unowned, so the takeover sweep must not remove this store's file.
        store.setCacheDir(dirPath);
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Ready);
        QVERIFY(QFile::exists(path));
    }

    // Redirecting to a different directory must retire the previews that
    // sat in the abandoned directory: the store no longer owns that
    // location, so a store later constructed over it legitimately reclaims
    // its residue - the redirecting store may never keep reporting Ready
    // paths it no longer owns (coderabbit #1154: stale Ready entries plus
    // a sibling sweep deleting the bytes behind them).
    void stickerMediaStoreRedirectRetiresOldDirectoryPreviews()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const QByteArray payload = clipboardCopyFixturePng();
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = payload;
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        const QString oldDir = cache.filePath(QStringLiteral("previews-a"));
        const QString newDir = cache.filePath(QStringLiteral("previews-b"));
        QDir().mkpath(oldDir);
        const QString uuid = QStringLiteral("f5000000-0000-4000-8000-000000000014");
        StickerMediaStore store(&fixture.api, oldDir);
        store.request(uuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            store.state(uuid), StickerMediaStore::State::Ready, 4000);
        const QString path = store.localPath(uuid);
        QVERIFY(QFile::exists(path));
        QSignalSpy changed(&store, &StickerMediaStore::changed);
        store.setCacheDir(newDir);
        // Retirement: the abandoned preview is gone together with its Ready
        // status, and observers were notified of the cleared set.
        QCOMPARE(store.state(uuid), StickerMediaStore::State::Idle);
        QVERIFY(!QFile::exists(path));
        QVERIFY(changed.count() > 0);
        // A store constructed over the old directory now finds only clean
        // residue (nothing left to mistake for unowned files) and cannot
        // disturb the redirecting store, which serves nothing there.
        {
            StickerMediaStore sibling(&fixture.api, oldDir);
            QCOMPARE(store.state(uuid), StickerMediaStore::State::Idle);
            QVERIFY(!QFile::exists(path));
        }
    }

    // exordy #1176 round (findings 1/2): decoded-size records live WITH their
    // preview entry - the reference stores the decoded preview inside
    // cachedStickers and rememberSticker evicts the pair together
    // (sticker.model.ts:139-151 @593a1206) - and the record set is hard-capped
    // at MaxEntries so memory cannot grow over the store's lifetime.
    void stickerMediaStoreDecodedSizeEvictsAndStaysBounded()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                Response result;
                result.rawBody = clipboardCopyFixturePng(); // #1153 valid PNG
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        StickerMediaStore store(&fixture.api, cache.filePath("previews"));
        const auto uuidAt = [](int index) {
            return QStringLiteral("f5000000-0000-4000-8000-%1")
                .arg(index, 12, 10, QLatin1Char('0'));
        };
        // Fill every preview slot.
        for (int i = 1; i <= StickerMediaStore::MaxEntries; ++i)
            store.request(uuidAt(i), QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(
            store.state(uuidAt(StickerMediaStore::MaxEntries)),
            StickerMediaStore::State::Ready, 8000);
        // Two decodes are reported while their previews are alive.
        store.rememberDecodedSize(uuidAt(1), 300, 200);
        store.rememberDecodedSize(uuidAt(2), 240, 96);
        QCOMPARE(store.decodedSize(uuidAt(1)), QSize(300, 200));
        QCOMPARE(store.decodedSize(uuidAt(2)), QSize(240, 96));
        // One more download evicts the least-recently-ready preview: its
        // decoded-size record must leave with it.
        const QString extra = uuidAt(StickerMediaStore::MaxEntries + 1);
        store.request(extra, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(extra),
            StickerMediaStore::State::Ready, 8000);
        QCOMPARE(store.state(uuidAt(1)), StickerMediaStore::State::Idle);
        QCOMPARE(store.decodedSize(uuidAt(1)), QSize());
        // Sizing survives for the previews the eviction kept.
        QCOMPARE(store.decodedSize(uuidAt(2)), QSize(240, 96));
        // Stale-report pressure (exordy #1176 round 2): orphan reports (no
        // cached preview - a late report after eviction or sizing for an
        // uncached sticker) may enter the bounded set, but overflow always
        // evicts orphans before any record backed by a cached preview, so a
        // live preview's size can never be displaced to the 160x160 default.
        for (int i = 101; i <= 101 + StickerMediaStore::MaxEntries; ++i)
            store.rememberDecodedSize(uuidAt(i), 50, 50);
        QCOMPARE(store.decodedSizeRecordsForTest(), StickerMediaStore::MaxEntries);
        QCOMPARE(store.decodedSize(uuidAt(2)), QSize(240, 96));
        QVERIFY(store.decodedSize(uuidAt(101)).isEmpty());
        QVERIFY(store.decodedSize(uuidAt(102)).isEmpty());
        QCOMPARE(store.decodedSize(uuidAt(103)), QSize(50, 50));
        QCOMPARE(store.decodedSize(uuidAt(100 + StickerMediaStore::MaxEntries)),
            QSize(50, 50));
    }

    // exordy #1176 round 3: a preview entry in Failed or Downloading state is
    // as stale as an orphan - it renders no Ready pixels - so its decoded-size
    // record must be evicted BEFORE any record backed by a Ready preview.
    // Otherwise a late sizing report aimed at a Failed/Downloading sticker can
    // displace a live preview's size and re-frame that Ready sticker at the
    // 160x160 default.
    void stickerMediaStoreStalePreviewSizesEvictBeforeReady()
    {
        Fixture fixture;
        QVERIFY(fixture.start());
        QTemporaryDir cache;
        QVERIFY(cache.isValid());
        const auto fallback = fixture.server.handler;
        const auto uuidAt = [](int index) {
            return QStringLiteral("f5000000-0000-4000-8000-%1")
                .arg(index, 12, 10, QLatin1Char('0'));
        };
        const QString failedUuid = uuidAt(9001);
        const QString heldUuid = uuidAt(9002);
        std::function<void()> releaseHeld; // must never be released
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.method == "GET"
                && request.target.path().startsWith(
                    QStringLiteral("/api/workspace/v1/messenger/stickers/"))
                && request.target.path().endsWith(QStringLiteral("/actions/download"))) {
                if (request.target.path().contains(failedUuid))
                    return Response{QJsonObject{}, 503};
                if (request.target.path().contains(heldUuid)) {
                    Response result;
                    result.rawBody = clipboardCopyFixturePng(); // #1153 valid PNG
                    result.rawContentType = "image/png";
                    result.defer = [&](std::function<void()> send) { releaseHeld = send; };
                    return result;
                }
                Response result;
                result.rawBody = clipboardCopyFixturePng(); // #1153 valid PNG
                result.rawContentType = "image/png";
                return result;
            }
            return fallback(request);
        };
        StickerMediaStore store(&fixture.api, cache.filePath("previews"));
        // Preview set: one Failed entry, one held Downloading entry, and
        // MaxEntries-1 Ready previews fill every LRU slot.
        store.request(failedUuid, QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(failedUuid),
            StickerMediaStore::State::Failed, 4000);
        store.request(heldUuid, QStringLiteral("png"));
        QCOMPARE(store.state(heldUuid), StickerMediaStore::State::Downloading);
        const int readyCount = StickerMediaStore::MaxEntries - 1;
        for (int i = 1; i <= readyCount; ++i)
            store.request(uuidAt(i), QStringLiteral("png"));
        QTRY_COMPARE_WITH_TIMEOUT(store.state(uuidAt(readyCount)),
            StickerMediaStore::State::Ready, 8000);
        // Report oldest-first: the Ready survivor's record leads the order,
        // the Failed preview's record follows it, then every other Ready
        // preview. The record set sits exactly at MaxEntries, no orphans.
        const QString survivor = uuidAt(1);
        store.rememberDecodedSize(survivor, 300, 200);
        store.rememberDecodedSize(failedUuid, 64, 64);
        for (int i = 2; i <= readyCount; ++i)
            store.rememberDecodedSize(uuidAt(i), 40, 40);
        QCOMPARE(store.decodedSizeRecordsForTest(), StickerMediaStore::MaxEntries);
        // A late sizing report for the still-Downloading sticker overflows the
        // set: the Failed preview's record must take the hit, never Ready-A's.
        store.rememberDecodedSize(heldUuid, 80, 80);
        QCOMPARE(store.decodedSizeRecordsForTest(), StickerMediaStore::MaxEntries);
        QCOMPARE(store.decodedSize(survivor), QSize(300, 200));
        QVERIFY(store.decodedSize(failedUuid).isEmpty());
        QCOMPARE(store.decodedSize(heldUuid), QSize(80, 80));
    }

    // Controller wiring (#1118): sticker rows in the open conversation pump a
    // single batch catalog request, and the presentation seam exposes state,
    // frame geometry and the contracted media url to QML.

    static QString stickerBody(const QString &uuid)
    {
        return QStringLiteral("![sticker](urn:sticker:%1)").arg(uuid);
    }

    void controllerPumpsStickerHistoryRowsIntoBatchCatalog()
    {
        Fixture fixture;
        const QString hitId = QStringLiteral("44444444-4444-4444-8444-444444444444");
        const QString missId = QStringLiteral("55555555-5555-4555-8555-555555555555");
        int calls = 0;
        QStringList batchIds;
        QStringList pageLimits;
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") {
                return {QJsonArray{
                    message(stickerBody(hitId), QStringLiteral("44440000-0000-4000-8000-0000000000a1")),
                    message(stickerBody(missId), QStringLiteral("44440000-0000-4000-8000-0000000000a2")),
                    message(QStringLiteral("plain text"), QStringLiteral("44440000-0000-4000-8000-0000000000a3"))}};
            }
            return {message("answer"), 201};
        };
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                ++calls;
                const QUrlQuery query(request.target.query());
                const auto items = query.queryItems();
                for (const auto &item : items) {
                    if (item.first == QLatin1String("uuid"))
                        batchIds << item.second;
                    else if (item.first == QLatin1String("page_limit"))
                        pageLimits << item.second;
                }
                QJsonArray payload;
                payload << stickerCard(hitId); // missId omitted = confirmed miss
                return Response{payload};
            }
            return fallback(request);
        };
        QVERIFY(fixture.start());
        auto &c = fixture.controller;
        QTRY_COMPARE_WITH_TIMEOUT(c.stickerPresentation(stickerBody(hitId), c.stickerRevision())
            .value(QStringLiteral("state")).toString(), QStringLiteral("ready"), 4000);
        // One batch, with the contracted page_limit (scan order is the raw
        // store's order, so compare the resolved uuid set).
        QCOMPARE(calls, 1);
        batchIds.sort();
        QStringList expectedIds{hitId, missId};
        expectedIds.sort();
        QCOMPARE(batchIds, expectedIds);
        const QStringList expectedLimits{QStringLiteral("100")};
        QCOMPARE(pageLimits, expectedLimits);
        // #1168: Ready card 64x64 keeps its own ratio (the 112 clamp is gone)
        // and carries the contracted url.
        const QVariantMap hit = c.stickerPresentation(stickerBody(hitId), c.stickerRevision());
        QCOMPARE(hit.value(QStringLiteral("isSticker")).toBool(), true);
        QCOMPARE(hit.value(QStringLiteral("uuid")).toString(), hitId);
        QCOMPARE(hit.value(QStringLiteral("frameWidth")).toInt(), 64);
        QCOMPARE(hit.value(QStringLiteral("frameHeight")).toInt(), 64);
        QCOMPARE(hit.value(QStringLiteral("mediaUrl")).toString(),
            QStringLiteral("/api/workspace/v1/messenger/stickers/%1/actions/download").arg(hitId));
        // Confirmed miss is authoritative and renders the unavailable state.
        const QVariantMap miss = c.stickerPresentation(stickerBody(missId), c.stickerRevision());
        QCOMPARE(miss.value(QStringLiteral("state")).toString(), QStringLiteral("unavailable"));
        QVERIFY(!miss.contains(QStringLiteral("mediaUrl")));
        // Ordinary markdown is not a sticker.
        const QVariantMap plain = c.stickerPresentation(QStringLiteral("plain text"), c.stickerRevision());
        QCOMPARE(plain.value(QStringLiteral("isSticker")).toBool(), false);
        // Terminal states: a later history commit dispatches no new catalog traffic.
        QTest::qWait(100);
        c.refresh();
        QTest::qWait(400);
        QCOMPARE(calls, 1);
    }

    void controllerStickerRevisionAnnouncesArrivalsAndPinsGeometry()
    {
        Fixture fixture;
        const QString bigId = QStringLiteral("66666666-6666-4666-8666-666666666666");
        const QString noDimsId = QStringLiteral("77777777-7777-4777-8777-777777777777");
        const QString foreignId = QStringLiteral("11112222-3333-4444-8555-666677778888");
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") {
                return {QJsonArray{
                    message(stickerBody(bigId), QStringLiteral("44440000-0000-4000-8000-0000000000b1")),
                    message(stickerBody(noDimsId), QStringLiteral("44440000-0000-4000-8000-0000000000b2")),
                    message(stickerBody(foreignId), QStringLiteral("44440000-0000-4000-8000-0000000000b3"))}};
            }
            return {message("answer"), 201};
        };
        QSignalSpy revisionSpy(&fixture.controller, &NativeController::stickerChanged);
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                QJsonObject big = stickerCard(bigId, 512, 1024);
                QJsonObject noDims = stickerCard(noDimsId);
                noDims[QStringLiteral("media")] = QJsonObject{{"format", "png"},
                    {"url", "/api/workspace/v1/messenger/stickers/" + noDimsId + "/actions/download"}};
                QJsonObject foreign = stickerCard(foreignId);
                foreign[QStringLiteral("media")] = QJsonObject{{"format", "png"},
                    {"url", "https://sticker-leak.example/evil.png"},
                    {"width", 200}, {"height", 200}};
                return Response{QJsonArray{big, noDims, foreign}};
            }
            return fallback(request);
        };
        QVERIFY(fixture.start());
        auto &c = fixture.controller;
        QTRY_COMPARE_WITH_TIMEOUT(c.stickerPresentation(stickerBody(bigId), c.stickerRevision())
            .value(QStringLiteral("state")).toString(), QStringLiteral("ready"), 4000);
        // The coalesced bump announced the arrivals exactly once per tick.
        QVERIFY(revisionSpy.count() >= 1);
        QVERIFY(c.stickerRevision() >= 1);
        // 512x1024 scales to 120x240 (reference formula through the seam).
        const QVariantMap big = c.stickerPresentation(stickerBody(bigId), c.stickerRevision());
        QCOMPARE(big.value(QStringLiteral("frameWidth")).toInt(), 120);
        QCOMPARE(big.value(QStringLiteral("frameHeight")).toInt(), 240);
        // Card without dims keeps the 160x160 default frame.
        const QVariantMap noDims = c.stickerPresentation(stickerBody(noDimsId), c.stickerRevision());
        QCOMPARE(noDims.value(QStringLiteral("state")).toString(), QStringLiteral("ready"));
        QCOMPARE(noDims.value(QStringLiteral("frameWidth")).toInt(), 160);
        QCOMPARE(noDims.value(QStringLiteral("frameHeight")).toInt(), 160);
        // A foreign media url is omitted: the bearer token never leaves the
        // contracted route, so the presentation carries no mediaUrl to fetch.
        const QVariantMap foreign = c.stickerPresentation(stickerBody(foreignId), c.stickerRevision());
        QCOMPARE(foreign.value(QStringLiteral("state")).toString(), QStringLiteral("ready"));
        QVERIFY(!foreign.contains(QStringLiteral("mediaUrl")));
    }

    void controllerStickerRememberPreviewSizesFrameAfterDecode()
    {
        // #1168 slice 2 (reference rememberPreview in sticker-media.ui.tsx):
        // a card without dims starts at the 160x160 default frame; once the
        // paint path reports the decoded size the projection re-sizes through
        // the same coalesced revision bump and keeps sizing from it on later
        // reads (the reference re-sizes on the next mount from the cache).
        Fixture fixture;
        const QString noDimsId = QStringLiteral("77777777-7777-4777-8777-777777777777");
        fixture.messages = [&](const Request &request) -> Response {
            if (request.method == "GET") {
                return {QJsonArray{
                    message(stickerBody(noDimsId), QStringLiteral("44440000-0000-4000-8000-0000000000b2"))}};
            }
            return {message("answer"), 201};
        };
        const auto fallback = fixture.server.handler;
        fixture.server.handler = [&](const Request &request) -> Response {
            if (request.target.path() == QStringLiteral("/api/workspace/v1/messenger/stickers/")
                && request.method == "GET") {
                QJsonObject noDims = stickerCard(noDimsId);
                noDims[QStringLiteral("media")] = QJsonObject{{"format", "png"},
                    {"url", "/api/workspace/v1/messenger/stickers/" + noDimsId + "/actions/download"}};
                return Response{QJsonArray{noDims}};
            }
            return fallback(request);
        };
        QVERIFY(fixture.start());
        auto &c = fixture.controller;
        QTRY_COMPARE_WITH_TIMEOUT(c.stickerPresentation(stickerBody(noDimsId), c.stickerRevision())
            .value(QStringLiteral("state")).toString(), QStringLiteral("ready"), 4000);
        const auto frameOf = [&] {
            return c.stickerPresentation(stickerBody(noDimsId), c.stickerRevision());
        };
        QCOMPARE(frameOf().value(QStringLiteral("frameWidth")).toInt(), 160);
        // A degenerate report (unmeasured layout pass) must not poison the
        // remembered metadata - the default frame survives it.
        c.rememberStickerPreviewSize(noDimsId, 0, 0);
        QCOMPARE(frameOf().value(QStringLiteral("frameWidth")).toInt(), 160);
        // One decoded-size report re-sizes to 240x96 (scale 1 at max side 240).
        c.rememberStickerPreviewSize(noDimsId, 240, 96);
        QTRY_COMPARE_WITH_TIMEOUT(frameOf().value(QStringLiteral("frameWidth")).toInt(), 240, 2000);
        QCOMPARE(frameOf().value(QStringLiteral("frameHeight")).toInt(), 96);
        // Later reads (the next mount) still size from the remembered size.
        c.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(frameOf().value(QStringLiteral("frameWidth")).toInt(), 240, 2000);
        QCOMPARE(frameOf().value(QStringLiteral("frameHeight")).toInt(), 96);
    }

};

QTEST_MAIN(ControllerMediaTest)
#include "native-controller-media-test.moc"
