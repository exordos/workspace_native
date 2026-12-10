#include "support/native-test-harness.h"
#include "support/controller-chat-creation-fixtures.h"
#include "support/controller-mention-fixtures.h"
#include "support/controller-keys-fixtures.h"

#include "native-chat-crypto.h"

class ControllerMentionsTest final : public NativeControllerTestHarness {
    Q_OBJECT
private slots:
    // ---- Issue #123 composer @mention suggestions ----
    // Ranking constants and ordering are pinned by the design doc
    // docs/NATIVE_DESKTOP_COMPOSER_MENTION.md, measured from workspace_ui
    // mention-suggest.lib.ts and message-composer-mention-context.lib.ts.

    static QVariantMap mentionRow(const QString &uuid, const QString &display,
        const QString &username, const QString &email = {}, const QString &uuidValue = {})
    {
        return {{"userUuid", uuidValue.isEmpty() ? uuid : uuidValue}, {"displayName", display},
            {"username", username}, {"email", email}, {"status", QString{}}, {"avatarUrl", QString{}}};
    }

    static QStringList mentionOrder(const QVariantList &rows)
    {
        QStringList order;
        for (const auto &row : rows) order << row.toMap().value("userUuid").toString();
        return order;
    }

    void mentionRankOrdersConversationContext()
    {
        const auto alice = mentionUuid("0a1c"), bob = mentionUuid("0b0b"), carl = mentionUuid("0c11");
        const auto dana = mentionUuid("0d1a"), eve = mentionUuid("0e1e"), self = mentionUuid("0f");
        const QVariantList users{mentionRow(alice, "Alice", "alice"), mentionRow(bob, "Bob", "bob"),
            mentionRow(carl, "Carl", "carl"), mentionRow(dana, "Dana", "dana"),
            mentionRow(eve, "Eve", "eve"), mentionRow(self, "Self", "self")};
        NativeController::MentionRankingContext context;
        context.membersKnown = true;
        context.channelMembers = {alice, carl};
        context.recentAuthorUuids = {carl, bob};
        context.dmPartnerUuids = {eve};
        context.selfUserUuid = self;
        // Scores (mention-suggest.lib.ts): carl 4000+1500, bob 3900, alice 1500,
        // eve 1200, dana 0, self -5000. The empty query keeps everyone at tier 0.
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QString{}, users, context)),
            (QStringList{carl, bob, alice, eve, dana, self}));
        // Membership marking (dropdown contract): only known non-members carry the
        // outsideChannel fact; members never do.
        const auto rows = NativeController::rankMentionSuggestions(QString{}, users, context);
        for (const auto &rowValue : rows)
        {
            const auto row = rowValue.toMap();
            const auto uuid = row.value("userUuid").toString();
            if (uuid == alice || uuid == carl) QVERIFY(!row.contains("outsideChannel"));
            else QCOMPARE(row.value("outsideChannel").toBool(), true);
        }
        // Unknown membership (unloaded-membership state) marks nothing.
        context.membersKnown = false;
        for (const auto &rowValue : NativeController::rankMentionSuggestions(QString{}, users, context))
            QVERIFY(!rowValue.toMap().contains("outsideChannel"));
        // Frecency lifts one equal-match candidate: min(score, 10) * 60 (mention-suggest.lib.ts).
        NativeController::MentionRankingContext bare;
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("b"), users, bare)),
            (QStringList{bob}));
        bare.frecencyByUserUuid = {{dana, 5.0}};
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("bo"), users, bare)),
            (QStringList{bob}));
    }

    void composerHashReferencesUseCatalogAndNormalizeOnlyKnownLinks()
    {
        Fixture f;
        QVERIFY(f.start());
        const auto rows = f.controller.composerReferences({});
        QVERIFY(rows.size() >= 2);
        const auto stream = rows.first().toMap();
        const auto topic = rows.last().toMap();
        QCOMPARE(stream.value("kind").toString(), QStringLiteral("stream"));
        QCOMPARE(topic.value("kind").toString(), QStringLiteral("topic"));
        QCOMPARE(stream.value("stream").toString(), streamId);
        QCOMPARE(topic.value("topic").toString(), topicId);
        const auto streamMd = "[" + stream.value("displayName").toString() + "](urn:stream:" + streamId + ")";
        const auto topicMd = "[" + topic.value("displayName").toString() + "](urn:topic:" + topicId + ")";
        QCOMPARE(stream.value("markdown").toString(), streamMd);
        QCOMPARE(topic.value("markdown").toString(), topicMd);
        QVERIFY(f.controller.composerReferences(QStringLiteral("zzzzmissing")).isEmpty());
        const auto origin = f.server.origin();
        const auto path = "/org/" + orgRouteIdFromOrigin(origin) + "/project/" + projectId + "/stream/" + streamId;
        const auto foreign = "https://other.example.invalid" + path;
        const auto unknown = origin.toString() + path + "/topic/" + userId;
        const auto links = origin.toString() + path + ", ew://open" + path + "/topic/" + topicId + "! " + foreign + " " + unknown;
        QCOMPARE(f.controller.replaceComposerReferenceLinks(links), streamMd + ", " + topicMd + "! " + foreign + " " + unknown);
    }

    void pasteWorkspaceLinkBoundaries_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QString>("expected");
        QTest::newRow("markdown-destination") << QStringLiteral("[custom](URL)") << QStringLiteral("[custom](URL)");
        QTest::newRow("angle-destination") << QStringLiteral("[custom](<URL>)") << QStringLiteral("[custom](<URL>)");
        QTest::newRow("spaced-destination") << QStringLiteral("[custom]( URL )") << QStringLiteral("[custom]( URL )");
        QTest::newRow("quoted") << QStringLiteral("\"URL\"") << QStringLiteral("\"MD\"");
        QTest::newRow("bracketed") << QStringLiteral("[URL]") << QStringLiteral("[MD]");
    }

    void pasteWorkspaceLinkBoundaries()
    {
        QFETCH(QString, input);
        QFETCH(QString, expected);
        Fixture f;
        QVERIFY(f.start());
        const auto url = f.server.origin().toString() + "/org/" + orgRouteIdFromOrigin(f.server.origin())
            + "/project/" + projectId + "/stream/" + streamId;
        const auto stream = f.controller.composerReferences({}).first().toMap().value("markdown").toString();
        QCOMPARE(f.controller.replaceComposerReferenceLinks(input.replace("URL", url)),
            expected.replace("URL", url).replace("MD", stream));
    }

    void mentionRankTriggerRequiresBoundaryBeforeAt()
    {
        // ComposerMentionTrigger.REMINDER in the reference: a mention token only
        // starts after whitespace/line start/punctuation ([ \([{,.:;!?]), not after
        // a word character ("mail@domain" or "user@bob" must not open the popup).
        Fixture f;
        f.users = [&](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", mentionUuid("0b0b")}, {"username", "bob"},
                {"first_name", "Bob"}, {"last_name", "Ray"}}}}; };
        QVERIFY(f.start());
        QVERIFY(f.controller.composerMentionsEnabled());
        // Empty query opens the full suggestion list (empty query = no filter);
        // The composer can mention the viewer, while the creation picker offers only peers.
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QString{})),
            (QStringList{mentionUuid("0b0b"), userId}));
        QCOMPARE(f.controller.channelMemberChoices().size(), 1);
        QCOMPARE(f.controller.channelMemberChoices().first().toMap().value("id").toString(), mentionUuid("0b0b"));
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QStringLiteral("bob"))),
            (QStringList{mentionUuid("0b0b")}));
    }

    void mentionRankEmptyQueryOrdersMembersFrecencySelf()
    {
        NativeController::MentionRankingContext context;
        context.selfUserUuid = QStringLiteral("self");
        context.membersKnown = true;
        context.channelMembers = {QStringLiteral("in"), QStringLiteral("self")};
        context.frecencyByUserUuid = {{"in", 1.0}}; // FRECENCY_SCORE_WEIGHT 60
        const QVariantList users{
            mentionRow("self", "Sally Self", "sally"),
            mentionRow("in", "Ivan In", "ivan"),
            mentionRow("out", "Ola Out", "ola")};
        // Tier 0 order: Ivan (member +1500 and frecency 60), then Ola (zero),
        // then Sally last: member +1500 but self penalty -5000 (mention-suggest.lib.ts).
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QString{}, users, context)),
            (QStringList{"in", "out", "self"}));
        // Members marked: only the outsider carries the fact (applyChannelMembership).
        const auto rows = NativeController::rankMentionSuggestions(QString{}, users, context);
        QVERIFY(rows.at(1).toMap().value("outsideChannel").toBool());
        QVERIFY(!rows.at(0).toMap().contains("outsideChannel"));
    }

    void mentionRankContextScoresTieNameLengthAndOrder()
    {
        NativeController::MentionRankingContext context;
        // Recent author order scores 4000 - 100*i (i < 20); DM partner 1200 - 40*i.
        context.recentAuthorUuids = {"late", "early"};
        context.dmPartnerUuids = {"partner"};
        const QVariantList users{
            mentionRow("early", "Early Author", "ea"),
            mentionRow("late", "Late Author", "la"),
            mentionRow("partner", "Ada Partner", "ap"),
            mentionRow("zero", "Zoe Z", "zz")};
        // "late" is recent-author index 0 (+4000), "early" index 1 (+3900),
        // "partner" is DM partner index 0 (+1200), "zero" carries no context.
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QString{}, users, context)),
            (QStringList{"late", "early", "partner", "zero"}));
        // Same tier + same score with no query: locale order of the display name
        // decides (name length is only a tie-breaker while a query is typed).
        const QVariantList tied{
            mentionRow("u3", "Sam Ray", "s3"), mentionRow("u1", "Sam", "s1"),
            mentionRow("u4", "Bob Ray", "b1"), mentionRow("u2", "Bix", "b2")};
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QString{}, tied, {})),
            (QStringList{"u2", "u4", "u1", "u3"}));
        // A query tie prefers the shorter display name too; without a query the
        // name-length term is skipped (mention-suggest.lib.ts sortMentionCandidates).
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("sa"), tied, {})),
            (QStringList{"u1", "u3"}));
    }

    void mentionSerializeUrnsBeforeReplyQuote()
    {
        // Visible composer text stores "@DisplayName"; only the wire body carries
        // the canonical "[Name](urn:user:uuid)" (message-composer-body.lib.ts
        // buildOutgoingMessageBody: mentions serialize before the quote join).
        Fixture f;
        const auto bob = mentionUuid("0b0b"), ann = mentionUuid("0a55");
        f.users = [&](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", bob}, {"username", "bob"}, {"first_name", "Bob"}, {"last_name", "Ray"}},
            QJsonObject{{"uuid", ann}, {"username", "ann"}, {"first_name", "Ann"}}}}; };
        const auto quotedId = QStringLiteral("89000000-0000-4000-8000-000000000001");
        auto note = message(QStringLiteral("Peer note"), quotedId);
        note["author_uuid"] = ann; note["is_own"] = false;
        QJsonObject posted, saved;
        f.messages = [&](const Request &request) -> Response {
            if (request.method == "POST") {
                posted = request.body;
                saved = message(request.body.value("payload").toObject()
                    .value("content").toString(), QStringLiteral("89000000-0000-4000-8000-000000000002"));
                saved["user_uuid"] = userId;
                return Response{saved, 201};
            }
            if (request.method == "GET" && request.target.path()
                .endsWith(QStringLiteral("89000000-0000-4000-8000-000000000002")) && !saved.isEmpty())
                return Response{saved};
            return Response{QJsonArray{note}};
        };
        QVERIFY(f.start());
        QVERIFY(f.controller.beginReply(quotedId));
        QTRY_COMPARE(f.controller.replyAuthor(), QStringLiteral("Ann"));
        f.controller.setDraft(QStringLiteral("Hi @Bob Ray!"));
        f.controller.send();
        QTRY_VERIFY_WITH_TIMEOUT(!posted.isEmpty(), 4000);
        const auto content = posted.value("payload").toObject().value("content").toString();
        // Ann's quote line stays first, the mention URN lands in the answer part,
        // and the draft/visible path never contains the URN.
        QCOMPARE(content, QStringLiteral("[Ann](urn:quote:%1)\n\nHi [Bob Ray](urn:user:%2)!")
            .arg(quotedId, bob));
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.draft().isEmpty(), 4000);
    }

    void mentionRankMatchTiersAndLimit()
    {
        // Tiers from mention-suggest.lib.ts resolveMatchTier: exact 0, prefix 1,
        // word prefix 2, substring 3, email 4, uuid 5 (uuid only for queries >= 4).
        const auto exact = mentionUuid("10"), prefix = mentionUuid("11"), word = mentionUuid("12");
        const auto substr = mentionUuid("13"), mail = mentionUuid("14");
        const QString hexUuid = QStringLiteral("deadbeef-1111-4111-8111-111111111111");
        const auto hexRow = mentionRow("uu", "Hex Person", "hp", {}, hexUuid);
        const QVariantList users{
            mentionRow(substr, "Di", "xivanx"), mentionRow(prefix, "Ivanov", "ivanov"),
            mentionRow(word, "Pavel Ivanov", "pavel"), mentionRow(exact, "Ivan", "ivan"),
            mentionRow(mail, "Hit", "hit", "hit@iv.example"), hexRow};
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("ivan"), users, {})),
            (QStringList{exact, prefix, word, substr}));
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("iv"), users, {})),
            (QStringList{exact, prefix, word, substr, mail}));
        // A deliberate >= 4-character UUID fragment matches; a 3-character one does not.
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("dead"), users, {})),
            (QStringList{hexUuid}));
        QVERIFY(NativeController::rankMentionSuggestions(QStringLiteral("dea"), users, {}).isEmpty());
        // MENTION_SUGGESTION_LIMIT = 8 from mention-suggest.lib.ts.
        QVariantList many;
        for (int index = 0; index < 10; ++index)
            many.append(mentionRow(QStringLiteral("u%1").arg(index, 2, 10, QLatin1Char('0')),
                QStringLiteral("U%1 Substring").arg(index, 2, 10, QLatin1Char('0')),
                QStringLiteral("sub%1u").arg(index)));
        QCOMPARE(NativeController::rankMentionSuggestions(QStringLiteral("su"), many, {}).size(), 8);
        // Multi-token queries pair each token with a distinct word (word-prefix tier 2).
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("pa iv"), users, {})),
            (QStringList{word}));
    }

    void mentionRankFoldsCyrillicYeAndAccentedLatin()
    {
        // normalizeMentionText (mention-suggest.lib.ts) NFD-decomposes and drops
        // combining marks before matching: a plain "елена" query must find the
        // display name spelled with "ё" (U+0451 -> е U+0435), and "jose" must
        // find "José" through the stripped U+0301.
        const auto elena = mentionUuid("1a"), jose = mentionUuid("1b");
        const QVariantList users{
            mentionRow(elena, QStringLiteral("Елёна Иванова"), "el"),
            mentionRow(jose, QStringLiteral("José"), "jr7")};
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("елена"), users, {})),
            (QStringList{elena}));
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("jose"), users, {})),
            (QStringList{jose}));
        // The accented query spelling folds onto the same key (case-fold kept).
        QCOMPARE(mentionOrder(NativeController::rankMentionSuggestions(QStringLiteral("ЕЛЁНА"), users, {})),
            (QStringList{elena}));
    }

    void mentionRankRowsCarryDisambiguatedVisibleText()
    {
        // message-composer.ui.tsx displayNameCounts: a shared display name gets
        // the "Name (username)" visible form on the ranked row itself, the exact
        // string the send serializer matches; unique names keep the bare name.
        Fixture f;
        const auto bobOne = mentionUuid("0b0b"), bobTwo = mentionUuid("18"), ann = mentionUuid("0a55");
        f.users = [&](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", bobOne}, {"username", "bob"}, {"first_name", "Bob"}, {"last_name", "Ray"}},
            QJsonObject{{"uuid", bobTwo}, {"username", "bob2"}, {"first_name", "Bob"}, {"last_name", "Ray"}},
            QJsonObject{{"uuid", ann}, {"username", "ann"}, {"first_name", "Ann"}}}}; };
        QVERIFY(f.start());
        QMap<QString, QString> visibleByUuid;
        for (const auto &value : f.controller.mentionSuggestions(QString{}))
        {
            const auto row = value.toMap();
            visibleByUuid.insert(row.value("userUuid").toString(), row.value("visibleText").toString());
        }
        QCOMPARE(visibleByUuid.value(bobOne), QStringLiteral("Bob Ray (bob)"));
        QCOMPARE(visibleByUuid.value(bobTwo), QStringLiteral("Bob Ray (bob2)"));
        QCOMPARE(visibleByUuid.value(ann), QStringLiteral("Ann"));
    }

    void mentionUrnsSkipEmailsAndAmbiguousNames()
    {
        const auto bob = mentionUuid("0b0b");
        const auto ivanOne = mentionUuid("16"), ivanTwo = mentionUuid("17");
        const QVector<ComposerMention> single{{bob, QStringLiteral("Bob Reed"), QStringLiteral("Bob Reed")}};
        // message-composer-body.lib.test.ts converts visible names to canonical URNs.
        QCOMPARE(serializeComposerMentions(QStringLiteral("Hi @Bob Reed!"), single),
            QStringLiteral("Hi [Bob Reed](urn:user:%1)!").arg(bob));
        // Emails keep their literal text: the boundary class rejects a word-character prefix.
        QCOMPARE(serializeComposerMentions(QStringLiteral("mail bob@example.com please"), single),
            QStringLiteral("mail bob@example.com please"));
        QCOMPARE(serializeComposerMentions(QStringLiteral("contact me@Bob Reed now"), single),
            QStringLiteral("contact me@Bob Reed now"));
        // Punctuation boundaries convert, longer names do not absorb a prefix match.
        QCOMPARE(serializeComposerMentions(QStringLiteral("(@Bob Reed) and @Bob Reedson"), single),
            QStringLiteral("([Bob Reed](urn:user:%1)) and @Bob Reedson").arg(bob));
        // Ambiguous display names (message-composer.ui.tsx displayNameCounts) never
        // carry the bare visibleText, so a bare mention stays literal.
        const QVector<ComposerMention> ivans{{ivanOne, QStringLiteral("Ivan Ivanov"), QStringLiteral("Ivan Ivanov (ivan.one)")},
            {ivanTwo, QStringLiteral("Ivan Ivanov"), QStringLiteral("Ivan Ivanov (ivan.two)")}};
        QCOMPARE(serializeComposerMentions(QStringLiteral("Hi @Ivan Ivanov!"), ivans),
            QStringLiteral("Hi @Ivan Ivanov!"));
        QCOMPARE(serializeComposerMentions(QStringLiteral("Hi @Ivan Ivanov (ivan.two)!"), ivans),
            QStringLiteral("Hi [Ivan Ivanov](urn:user:%1)!").arg(ivanTwo));
        // Markdown-sensitive display names are escaped inside the label.
        const QVector<ComposerMention> sensitive{{bob, QStringLiteral("A]ice * Smith"), QStringLiteral("A]ice * Smith")}};
        QCOMPARE(serializeComposerMentions(QStringLiteral("@A]ice * Smith hi"), sensitive),
            QStringLiteral("[A\\]ice \\* Smith](urn:user:%1) hi").arg(bob));
    }

    void mentionFrecencyDecaysWithinOwnerAndSurvivesReopen()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        // setOwner keeps only the opaque 64-hex identity scope, like every owner group.
        const QString ownerA = QString(64, QLatin1Char('a'));
        const QString ownerB = QString(64, QLatin1Char('b'));
        const auto picked = mentionUuid("f1");
        const auto foreign = mentionUuid("f2");
        qint64 now = 1'700'000'000'000LL;
        NativePreferences preferences(directory.filePath("mention-frecency.ini"));
        preferences.setNowProvider([&] { return now; });
        QVERIFY(preferences.mentionFrecencyFor(ownerA).isEmpty());
        preferences.recordMentionPick(picked, ownerA);
        preferences.recordMentionPick(picked, ownerA);
        preferences.recordMentionPick(foreign, ownerB);
        // Stores are partitioned per owner scope: B never sees A's picks.
        QCOMPARE(preferences.mentionFrecencyFor(ownerA).size(), 1);
        QVERIFY(!preferences.mentionFrecencyFor(ownerA).contains(foreign));
        QVERIFY(preferences.mentionFrecencyFor(ownerB).contains(foreign));
        QVERIFY(qAbs(preferences.mentionFrecencyFor(ownerA).value(picked).toDouble() - 2.0) < 0.01);
        // Half-life 14 days (mention-frecency.lib.ts): after one half-life the count of 2 is 1.
        now += 14LL * 24 * 60 * 60 * 1000;
        QVERIFY(qAbs(preferences.mentionFrecencyFor(ownerA).value(picked).toDouble() - 1.0) < 0.01);
        NativePreferences reopened(directory.filePath("mention-frecency.ini"));
        reopened.setNowProvider([&] { return now; });
        QVERIFY(reopened.mentionFrecencyFor(ownerA).value(picked).toDouble() > 0.9);
        QVERIFY(!reopened.mentionFrecencyFor(ownerA).contains(foreign));
        // Entries decayed below MIN_KEPT_SCORE 0.05 drop out of the ranking store.
        now += 400LL * 24 * 60 * 60 * 1000;
        QVERIFY(reopened.mentionFrecencyFor(ownerA).isEmpty());
    }

    void mentionSuggestionsFollowLiveDirectoryAndFrecency()
    {
        Fixture f;
        const auto alice = mentionUuid("0a1c"), bob = mentionUuid("0b0b"), boba = mentionUuid("18");
        const auto bea = mentionUuid("0b3a");
        f.users = [&](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", alice}, {"username", "alice"}, {"first_name", "Alice"}},
            QJsonObject{{"uuid", bob}, {"username", "bob"}, {"first_name", "Bob"}, {"last_name", "Ray"}},
            QJsonObject{{"uuid", boba}, {"username", "boba"}, {"first_name", "Boba"}, {"last_name", "Tea"}},
            QJsonObject{{"uuid", bea}, {"username", "bea"}, {"first_name", "Bea"}}}}; };
        f.messages = [&](const Request &request) {
            QMap<int, QJsonObject> rows;
            auto row = message(QStringLiteral("from bob"), QStringLiteral("8a000000-0000-4000-8000-000000000001"));
            row["author_uuid"] = bob; row["is_own"] = false;
            row["created_at"] = QStringLiteral("2026-01-02T10:01:00.000Z");
            rows.insert(1, row);
            row = message(QStringLiteral("from alice"), QStringLiteral("8a000000-0000-4000-8000-000000000002"));
            row["author_uuid"] = alice; row["is_own"] = false;
            row["created_at"] = QStringLiteral("2026-01-02T10:02:00.000Z");
            rows.insert(2, row);
            return historyResponse(rows, request);
        };
        QVERIFY(f.start());
        QVERIFY(f.controller.composerMentionsEnabled());
        QTemporaryDir directory; QVERIFY(directory.isValid());
        NativePreferences preferences(directory.filePath("mention-live.ini"));
        // Mention frecency lives in the creation-owner scope (the loopback-safe
        // identity the controller passes to recordMentionPick).
        preferences.setOwner(f.controller.creationOwnerKey());
        f.controller.setPreferences(&preferences);
        // Alice wrote the newest message (recent author +4000), Bob the older one
        // (+3900); Bea and Boba carry no context and fall to locale order (mention-suggest.lib.ts).
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QString{})),
            (QStringList{alice, bob, bea, boba, userId}));
        // Membership is unknown for an ordinary channel: no outsideChannel marking.
        for (const auto &rowValue : f.controller.mentionSuggestions(QString{}))
            QVERIFY(!rowValue.toMap().contains("outsideChannel"));
        // Bob leads on recent-author score; among the context-free "B" candidates a
        // recorded pick lifts Boba over Bea (FRECENCY_SCORE_WEIGHT 60), and the store
        // survives reopening the file.
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QStringLiteral("b"))), (QStringList{bob, bea, boba}));
        f.controller.recordMentionPick(boba);
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QStringLiteral("b"))), (QStringList{bob, boba, bea}));
        NativePreferences reopened(directory.filePath("mention-live.ini"));
        reopened.setOwner(f.controller.creationOwnerKey());
        f.controller.setPreferences(&reopened);
        QCOMPARE(mentionOrder(f.controller.mentionSuggestions(QStringLiteral("b"))), (QStringList{bob, boba, bea}));
        // The suggestion rows carry the dropdown fields: secondary line prefers
        // @username, presence and avatar are exposed for the row template.
        const auto rows = f.controller.mentionSuggestions(QStringLiteral("ali"));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toMap().value("displayName").toString(), QStringLiteral("Alice"));
        QCOMPARE(rows.first().toMap().value("username").toString(), QStringLiteral("alice"));
        QVERIFY(rows.first().toMap().contains("status"));
        QVERIFY(rows.first().toMap().contains("avatarUrl"));
    }

    void mentionMembersFollowCompletedChannelBindings()
    {
        Fixture f;
        f.users = [](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "viewer"}},
            QJsonObject{{"uuid", channelMemberA}, {"username", "amy"}},
            QJsonObject{{"uuid", channelMemberB}, {"username", "zoe"}}}}; };
        auto binding = creationBinding(channelMemberB, 1);
        binding["stream_uuid"] = streamId;
        f.bindings = [&](const Request &) { return Response{QJsonArray{binding}}; };
        f.messages = [](const Request &) { return Response{QJsonArray{}}; };
        QVERIFY(f.start());
        for (const auto &row : f.controller.mentionSuggestions({}))
            QVERIFY(!row.toMap().contains("outsideChannel"));
        f.controller.refreshChatHeaderMembers();
        QTRY_COMPARE(f.controller.chatHeaderMemberCount(), 1);
        const auto ranked = f.controller.mentionSuggestions({});
        QCOMPARE(mentionOrder(ranked), (QStringList{channelMemberB, channelMemberA, userId}));
        QVERIFY(!ranked[0].toMap().value("outsideChannel").toBool());
        QVERIFY(ranked[1].toMap().value("outsideChannel").toBool());
    }

    void mentionRecentAuthorsUseLastTwoHundredMessages()
    {
        Fixture f;
        f.users = [](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", channelMemberA}, {"username", "anna"}},
            QJsonObject{{"uuid", channelMemberB}, {"username", "zoe"}},
            QJsonObject{{"uuid", userId}, {"username", "viewer"}}}}; };
        QMap<int, QJsonObject> rows;
        for (int i = 1; i <= 210; ++i) {
            auto row = historyMessage(i);
            row["author_uuid"] = i == 10 ? channelMemberB : userId;
            rows.insert(i, row);
        }
        f.messages = [&](const Request &request) { return historyResponse(rows, request); };
        QVERIFY(f.start());
        for (const int count : {100, 150, 200, 210}) {
            f.controller.loadOlder();
            QTRY_COMPARE(f.controller.messages().size(), count);
        }
        const auto ranked = mentionOrder(f.controller.mentionSuggestions({}));
        QVERIFY(ranked.contains(channelMemberA));
        QVERIFY(ranked.contains(channelMemberB));
        QVERIFY(ranked.indexOf(channelMemberA) < ranked.indexOf(channelMemberB));
    }

    void mentionSendPathSerializesCanonicalUrns()
    {
        Fixture f;
        const auto alice = mentionUuid("0a1c");
        f.users = [alice](const Request &) { return Response{QJsonArray{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", alice}, {"username", "alice"}, {"first_name", "Alice"}}}}; };
        QJsonObject posted, saved;
        auto previousMessages = f.messages;
        f.messages = [&](const Request &request) -> Response {
            if (request.method == "POST") {
                posted = request.body;
                const auto content = request.body.value("payload").toObject().value("content").toString();
                saved = message(content, QStringLiteral("8b000000-0000-4000-8000-000000000001"));
                saved["user_uuid"] = userId;
                return Response{saved, 201};
            }
            if (request.method == "GET" && request.target.path().endsWith(saved.value("uuid").toString())
                && !saved.isEmpty()) return Response{saved};
            return Response{QJsonArray{}};
        };
        QVERIFY(f.start());
        f.controller.setDraft(QStringLiteral("Hi @Alice and @cassi!"));
        f.controller.send();
        QTRY_VERIFY_WITH_TIMEOUT(!posted.isEmpty(), 4000);
        // The wire body carries the canonical URN while the visible draft kept the name.
        QCOMPARE(posted.value("payload").toObject().value("content").toString(),
            QStringLiteral("Hi [Alice](urn:user:%1) and [cassi](urn:user:%2)!").arg(alice, userId));
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.draft().isEmpty(), 4000);
    }


    // ---- Issue #1121: the mention directory must self-heal after a failed walk ----
    // The users snapshot walk is the only supplier of the directory gate read by
    // channelMembersVerified()/mentionCandidates(). When that GET dies mid-walk
    // (the live signature: a token renewal aborts the in-flight request during a
    // reconnect storm) nothing else re-dispatched it and every mention popover
    // stayed "No results found" forever. The failure terminal must retry.
    void mentionDirectoryReopensAfterUsersWalkFailure()
    {
        Fixture f;
        const auto alice = mentionUuid("0a1c");
        const QJsonArray directory{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", alice}, {"username", "alice"}, {"first_name", "Alice"}}};
        f.users = [&](const Request &) { return Response{directory}; };
        QVERIFY(f.start());
        QVERIFY(f.controller.channelMembersVerified());
        // The next snapshot walk's users GET fails (503). The directory gate
        // closes with the fresh epoch; only a self-healing re-dispatch reopens it.
        int failedGets = 0;
        f.users = [&](const Request &) {
            ++failedGets;
            if (failedGets == 1) return Response{QJsonValue{}, 503};
            return Response{directory};
        };
        f.controller.refresh();
        QVERIFY(!f.controller.channelMembersVerified());
        // Quote-preview backoff precedent: the retry lands a few seconds later,
        // revalidates the directory and reopens the composer gate.
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.channelMembersVerified(), 6000);
        QCOMPARE(failedGets, 2); // exactly one self-heal GET, no storm
        // The healed directory serves candidates again (the user-visible symptom).
        const auto rows = f.controller.mentionSuggestions(QStringLiteral("ali"));
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toMap().value("displayName").toString(), QStringLiteral("Alice"));
        // The failed walk part completes through the retry: no stuck snapshot.
        QVERIFY(!f.controller.busy());
    }

    void mentionDirectoryRetryLadderDoublesAndRetiresOnSuccess()
    {
        Fixture f;
        const auto alice = mentionUuid("0a1c");
        const QJsonArray directory{
            QJsonObject{{"uuid", userId}, {"username", "cassi"}},
            QJsonObject{{"uuid", alice}, {"username", "alice"}, {"first_name", "Alice"}}};
        f.users = [&](const Request &) { return Response{directory}; };
        QVERIFY(f.start());
        f.controller.setUsersDirectoryRetryBaseMsForTest(100);
        // Outage: every users GET fails. At a 100 ms base the doubling ladder
        // retries at 0(fail) +100 +300 +700 ... - by 1200 ms exactly four GETs
        // have happened: no retry storm, and one retry per backoff tick.
        int gets = 0;
        f.users = [&](const Request &) { ++gets; return Response{QJsonValue{}, 503}; };
        f.controller.refresh();
        QVERIFY(!f.controller.channelMembersVerified());
        QTest::qWait(1200);
        QCOMPARE(gets, 4);
        QVERIFY(!f.controller.channelMembersVerified());
        // The outage ends: the next ladder tick serves a healthy directory and
        // the chain retires - no further GETs follow the success.
        f.users = [&](const Request &) { ++gets; return Response{directory}; };
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.channelMembersVerified(), 2500);
        QCOMPARE(gets, 5);
        QTest::qWait(1600);
        QCOMPARE(gets, 5);
    }

    // ---- Issue #1102: encrypted-chat composer mentions (workspace_ui 9c27376) ----
    // Reference contract: the #439 gate removal opens mentions and stream
    // references in encrypted composers (the "e2ee.mentionsUnsupported" string
    // is gone). The wire serializes urn links INSIDE the ciphertext
    // (e2e/workspace-message-quick-actions.spec.ts), encrypted picks stay out
    // of the durable frecency history (message-composer.ui.tsx:1063-1066) and
    // serialization never rewrites @names inside existing urn link labels
    // (message-composer-body.lib.ts:168-170 workspaceLink alternation).

    static QJsonArray mentionDirectoryRows(const QString &alice)
    {
        return {QJsonObject{{"uuid", userId}, {"username", "cassi"}, {"first_name", "Cassi"}},
            QJsonObject{{"uuid", alice}, {"username", "alice"}, {"first_name", "Alice"}}};
    }

    void encryptedComposerOpensMentionsAndStreamReferences()
    {
        KeyManagementFixture f;
        const auto alice = mentionUuid("0a1c");
        const auto fallback = f.server.handler;
        f.server.handler = [&, alice](const Request &request) -> Response {
            if (request.target.path() == "/api/workspace/v1/users/")
                return {mentionDirectoryRows(alice), 200};
            return fallback(request);
        };
        QVERIFY(f.start());
        // The usable-key state (issue states list): without a send key the
        // native encrypted composer itself is closed (existing canCompose
        // crypto-availability contract), so the dropdown contract is scoped to
        // the usable-key state.
        f.seedKey(KeyManagementFixture::KeyCurrent);
        f.controller.refreshChatLocalKeys();
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.composerMentionsEnabled(), 4000);
        QTRY_VERIFY_WITH_TIMEOUT(!f.controller.mentionSuggestions(QStringLiteral("al")).isEmpty(), 4000);
        QCOMPARE(f.controller.mentionSuggestions(QStringLiteral("al")).first().toMap()
                     .value("userUuid").toString(), alice);
        // The "#" picker serves stream references in the encrypted composer too.
        const auto references = f.controller.composerReferences(QStringLiteral("Key"));
        QVERIFY(std::any_of(references.cbegin(), references.cend(), [](const QVariant &row) {
            return row.toMap().value("markdown").toString().contains(QStringLiteral("urn:stream:"));
        }));
    }

    void encryptedSendSerializesMentionsInsideCiphertext()
    {
        KeyManagementFixture f;
        const auto alice = mentionUuid("0a1c");
        const auto fallback = f.server.handler;
        QVector<QJsonObject> posts;
        QJsonObject saved;
        f.server.handler = [&, alice](const Request &request) -> Response {
            if (request.target.path() == "/api/workspace/v1/users/")
                return {mentionDirectoryRows(alice), 200};
            if (request.method == "POST" && request.target.path().endsWith("/messages/")
                && request.body.value("payload").toObject().value("kind") == QJsonValue("e2ee")) {
                posts.append(request.body);
                saved = message(QString(),
                    QStringLiteral("61000000-0000-4000-8000-000000000001"), topicId);
                saved["user_uuid"] = userId;
                saved["payload"] = request.body.value("payload").toObject();
                return {saved, 201};
            }
            if (request.method == "GET" && !saved.isEmpty()
                && request.target.path().endsWith(saved.value("uuid").toString()))
                return {saved, 200};
            return fallback(request);
        };
        QVERIFY(f.start());
        f.seedKey(KeyManagementFixture::KeyCurrent);
        f.controller.refreshChatLocalKeys();
        QTRY_VERIFY_WITH_TIMEOUT(!f.controller.mentionSuggestions(QStringLiteral("al")).isEmpty(), 4000);
        f.controller.setDraft(QStringLiteral("answer @Alice"));
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.canSend(), 4000);
        f.controller.send();
        QTRY_VERIFY_WITH_TIMEOUT(!posts.isEmpty(), 6000);
        const auto content = posts.first().value("payload").toObject().value("content").toString();
        // The transport body is base64 ciphertext only: no plaintext urn leak.
        QVERIFY(!content.contains("urn:user:"));
        // The decrypted body carries the canonical urn for the visible display name.
        const QByteArray groupKey(32, char(7));
        const auto opened = NativeChatCrypto::decryptMessage(groupKey,
            QByteArray::fromBase64(content.toLatin1()), {streamId, KeyManagementFixture::KeyCurrent});
        QVERIFY2(static_cast<bool>(opened),
            QByteArray("decrypt failed: ") + QByteArray::number(static_cast<int>(opened.failure)));
        QCOMPARE(QString::fromUtf8(opened.bytes),
            QStringLiteral("answer [Alice](urn:user:%1)").arg(alice));
    }

    // Issue #1102 live witness (2026-12-10): after an encrypted send whose
    // draft contained a visible @name, the composer kept the raw text forever.
    // The draft-clear guard compared m_drafts against the SERIALIZED body, so
    // the pre-serialization draft never matched and survived the settle. The
    // guard must compare against the raw draft captured at send time.
    void encryptedSendClearsComposerAfterMentionSerialization()
    {
        KeyManagementFixture f;
        const auto alice = mentionUuid("0a1c");
        const auto fallback = f.server.handler;
        QVector<QJsonObject> posts;
        QJsonObject saved;
        f.server.handler = [&, alice](const Request &request) -> Response {
            if (request.target.path() == "/api/workspace/v1/users/")
                return {mentionDirectoryRows(alice), 200};
            if (request.method == "POST" && request.target.path().endsWith("/messages/")
                && request.body.value("payload").toObject().value("kind") == QJsonValue("e2ee")) {
                posts.append(request.body);
                // The controller confirms its own send by publicId (v5 of the
                // topic and the client uuid); the row must carry that uuid or
                // the settle takes the 'unresolved' failure path instead.
                const auto publicId = QUuid::createUuidV5(
                    QUuid(request.body.value("topic_uuid").toString()),
                    request.body.value("uuid").toString().toUtf8()).toString(QUuid::WithoutBraces);
                saved = message(QString(), publicId, topicId);
                saved["user_uuid"] = userId;
                saved["payload"] = request.body.value("payload").toObject();
                return {saved, 201};
            }
            if (request.method == "GET" && !saved.isEmpty()
                && request.target.path().endsWith(saved.value("uuid").toString()))
                return {saved, 200};
            return fallback(request);
        };
        QVERIFY(f.start());
        f.seedKey(KeyManagementFixture::KeyCurrent);
        f.controller.refreshChatLocalKeys();
        QTRY_VERIFY_WITH_TIMEOUT(!f.controller.mentionSuggestions(QStringLiteral("al")).isEmpty(), 4000);
        f.controller.setDraft(QStringLiteral("answer @Alice"));
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.canSend(), 4000);
        f.controller.send();
        QTRY_VERIFY_WITH_TIMEOUT(!posts.isEmpty(), 6000);
        // The accepted send must clear the composer even though the wire body
        // is the serialized urn form; the raw draft is what the guard owns.
        QTRY_VERIFY_WITH_TIMEOUT(f.controller.draft().isEmpty(), 6000);
    }

    void encryptedMentionPickSkipsDurableFrecency()
    {
        KeyManagementFixture f;
        const auto alice = mentionUuid("0a1c");
        const auto fallback = f.server.handler;
        f.server.handler = [&, alice](const Request &request) -> Response {
            if (request.target.path() == "/api/workspace/v1/users/")
                return {mentionDirectoryRows(alice), 200};
            return fallback(request);
        };
        QVERIFY(f.start());
        QTemporaryDir directory;
        NativePreferences preferences(directory.filePath("encrypted-picks.ini"));
        f.controller.setPreferences(&preferences);
        // message-composer.ui.tsx:1065: "Keep encrypted picks out of the durable
        // suggestion history."
        f.controller.recordMentionPick(alice);
        QVERIFY(!preferences.mentionFrecencyFor(f.controller.creationOwnerKey()).contains(alice));
        f.controller.setPreferences(nullptr);
    }

    void mentionSerializationKeepsExistingUrnLinkLabels()
    {
        const auto alice = mentionUuid("0a1c");
        const auto stale = mentionUuid("0feed");
        const QVector<ComposerMention> mentions{{alice, QStringLiteral("Alice"), QStringLiteral("Alice")}};
        // message-composer-body.lib.ts:168 workspaceLink alternation: an
        // already-serialized link label (here even carrying the bare @name)
        // survives re-serialization untouched; only the free-standing mention
        // converts.
        const auto text = QStringLiteral("see [@Alice](urn:user:%1) plus @Alice").arg(stale);
        QCOMPARE(serializeComposerMentions(text, mentions),
            QStringLiteral("see [@Alice](urn:user:%1) plus [Alice](urn:user:%2)").arg(stale, alice));
    }

    void mentionSerializationAfterWorkspaceLinkBoundary()
    {
        // exo-review finding on #1102: the reference regex consumes the
        // mention boundary as part of the match, so a mention that starts
        // right after a workspace link's closing ')' finds no boundary (the
        // scan resumes after the link) and goes out literally - verified on
        // the reference implementation itself. Matching the boundary without
        // consuming it converts the adjacent mention too.
        const auto alice = mentionUuid("0a1c");
        const auto bob = mentionUuid("0c3e");
        const auto stream = mentionUuid("0b2d");
        const QVector<ComposerMention> aliceOnly{{alice, QStringLiteral("Alice"), QStringLiteral("Alice")}};
        QCOMPARE(serializeComposerMentions(
                QStringLiteral("[news](urn:stream:%1)@Alice").arg(stream), aliceOnly),
            QStringLiteral("[news](urn:stream:%1)[Alice](urn:user:%2)").arg(stream, alice));
        // Adjacent links pass through and the mention after the last one converts.
        QCOMPARE(serializeComposerMentions(
                QStringLiteral("[a](urn:stream:%1)[b](urn:user:%2)@Alice done").arg(stream, alice), aliceOnly),
            QStringLiteral("[a](urn:stream:%1)[b](urn:user:%2)[Alice](urn:user:%2) done").arg(stream, alice));
        // Punctuation-separated adjacent mentions serialize in BOTH regexes
        // (reference output verified against its own message-composer-body
        // .lib.ts:168 pattern: the first match uses the zero-width '^'
        // alternative at string start, so '!' still serves as @Bob's prefix);
        // pin the native agreement here. Divergence from the reference is
        // exactly the consumed-boundary shapes above (link tail).
        const QVector<ComposerMention> both{
            {alice, QStringLiteral("Alice"), QStringLiteral("Alice")},
            {bob, QStringLiteral("Bob"), QStringLiteral("Bob")}};
        QCOMPARE(serializeComposerMentions(QStringLiteral("@Alice!@Bob"), both),
            QStringLiteral("[Alice](urn:user:%1)![Bob](urn:user:%2)").arg(alice, bob));
    }
};

QTEST_MAIN(ControllerMentionsTest)
#include "native-controller-mentions-test.moc"
