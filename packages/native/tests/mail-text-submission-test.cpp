#include "mail-text-submission.h"
#include "mock-server.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

#include <functional>
#include <memory>
#include <optional>

using namespace workspace;
using namespace workspace::test;

namespace {

using Outcome = MailTextSubmission::Outcome;
const auto root = QStringLiteral("/api/workspace/v1/mail/");
const auto account = QStringLiteral("89300ee1-9cce-4606-acc4-571d9811946e");
const auto otherAccount = QStringLiteral("89300ee1-9cce-4606-acc4-571d9811946f");
const auto drafts = QStringLiteral("87654321-2222-4444-8888-222222222222");
const auto sent = QStringLiteral("87654321-2222-4444-8888-333333333333");
const auto senderAddress = QStringLiteral("sender@example.test");
const auto revision = QStringLiteral("2026-12-05T07:53:16.973757Z");

QJsonObject folderRow(const QString &accountId = account)
{
    return {{"uuid", drafts}, {"project_id", projectId},
            {"external_account_uuid", accountId}, {"kind", "drafts"}};
}

QJsonObject draftRow(const QJsonObject &body, const QString &uuid)
{
    auto row = body;
    row.insert("uuid", uuid);
    row.insert("project_id", projectId);
    row.insert("external_account_uuid", account);
    row.insert("folder_uuid", drafts);
    row.insert("from_address", senderAddress);
    row.insert("delivery_status", "draft");
    row.insert("updated_at", revision);
    row.insert("attachment_urns", QJsonArray{});
    row.insert("cc_addresses", QJsonArray{});
    row.insert("bcc_addresses", QJsonArray{});
    row.insert("reply_to_uuid", QJsonValue::Null);
    return row;
}

QJsonObject deliveredRow(QJsonObject row, const QString &status)
{
    row.insert("delivery_status", status);
    if (status == QStringLiteral("sent"))
        row.insert("folder_uuid", sent);
    return row;
}

Response connectionDropped()
{
    Response response;
    response.abortConnection = true;
    return response;
}

} // namespace

class MailTextSubmissionTest final : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        server = std::make_unique<MockServer>();
        api = std::make_unique<ApiClient>(nullptr, true);
        QVERIFY(api->setServer(server->origin()));
        api->setAccessToken("synthetic-project-token");
        current = {server->origin(), projectId, userId, api->generation(), true};
        submission = std::make_unique<MailTextSubmission>(api.get(), [this] { return current; });
        result.reset();
        record = {};
        draftId.clear();
    }

    void cleanup()
    {
        submission.reset();
        api.reset();
        server.reset();
    }

    void newDraftThenOneExplicitSubmit()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath())
                return Response{deliveredRow(record, "queued")};
            return Response{QJsonObject{}, 404};
        };

        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::Queued);
        QCOMPARE(result->messageUuid, draftId);
        QVERIFY(!draftId.isEmpty());
        QCOMPARE(server->requests.size(), 3);
        QCOMPARE(server->requests.at(0).method, "GET");
        QCOMPARE(server->requests.at(1).target.path(), root + "drafts/");
        const auto body = server->requests.at(1).body;
        QCOMPARE(body.value("folder_uuid"), QJsonValue(drafts));
        QCOMPARE(body.value("to_addresses").toArray(), (QJsonArray{"one@example.test", "two@example.test"}));
        QVERIFY(!body.contains("external_account_uuid") && !body.contains("from_address"));
        QCOMPARE(server->requests.last().target.path(), submitPath());
        // Live server contract (probe 2026-12-05): the invoke endpoint strict-validates
        // its body - any unknown field (expected_updated_at) is a 400 ValidationError,
        // while {} returns 200 and queues. The reference client posts {}.
        QCOMPARE(server->requests.last().body, QJsonObject());
        for (const auto &request : server->requests)
            QCOMPARE(request.headers.value("authorization"), "Bearer synthetic-project-token");
    }

    // #1374: serialized editor content rides as an html part (reference
    // draftContent, mail-draft-sync.lib.ts:104 @ad280b0) and must survive
    // the full create-verify-send chain without an unsupported verdict.
    void htmlDraftThenOneExplicitSubmit()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath())
                return Response{deliveredRow(record, "queued")};
            return Response{QJsonObject{}, 404};
        };
        MailTextDraft draft = input();
        draft.body = QStringLiteral("alpha beta gamma");
        draft.bodyHtml = QStringLiteral("alpha <u>beta</u> gamma");
        start(draft);
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::Queued);
        const auto body = server->requests.at(1).body;
        const QJsonObject htmlPart{{"kind", "html"}, {"content", "alpha <u>beta</u> gamma"}};
        const QJsonArray expectedParts{htmlPart};
        QCOMPARE(body.value("payload").toObject().value("parts").toArray(), expectedParts);
    }

    void refusesToEditExistingDraft()
    {
        auto draft = input();
        draft.existingDraftUuid = returnedId;
        start(draft);
        QCOMPARE(result->outcome, Outcome::UnsupportedDraft);
        QVERIFY(server->requests.isEmpty());
    }

    void invalidBlankOrInjectedAddressesAndBodiesNeverReachApi()
    {
        auto draft = input();
        draft.body = "  \n ";
        start(draft);
        QCOMPARE(result->outcome, Outcome::Invalid);
        draft = input();
        draft.recipients = QStringList{};
        start(draft);
        QCOMPARE(result->outcome, Outcome::Invalid);
        draft = input();
        draft.recipients = QStringList{"untrusted@example.test\nBcc: other@example.test"};
        start(draft);
        QCOMPARE(result->outcome, Outcome::Invalid);
        draft = input();
        draft.subject = "Subject\r\nBcc: other@example.test";
        start(draft);
        QCOMPARE(result->outcome, Outcome::Invalid);
        QVERIFY(server->requests.isEmpty());
    }

    void staleOpeningIdentityNeverReachesApi()
    {
        auto draft = input();
        current.userUuid = otherAccount;
        start(draft);
        QCOMPARE(result->outcome, Outcome::OwnerChanged);
        QVERIFY(server->requests.isEmpty());
    }

    void wrongFolderAccountPreventsMutation()
    {
        server->handler = [](const Request &) { return Response{folderRow(otherAccount)}; };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::FolderUnverified);
        QCOMPARE(server->requests.size(), 1);
        QCOMPARE(server->requests.first().method, "GET");
    }

    void withoutVerifiedRevisionNeverSubmits()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                record.insert("updated_at", "invalid-revision");
                return Response{record, 201};
            }
            if (request.method == "GET" && request.target.path() == root + "drafts/" + draftId)
                return Response{record};
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::DraftUnverified);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(count("POST", submitPath()), 0);
    }

    void lostDraftCreateIsReadBackWithoutReplayingPost()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return connectionDropped();
            }
            if (request.method == "GET" && request.target.path() == root + "drafts/" + draftId)
                return Response{record};
            if (request.method == "POST" && request.target.path() == submitPath())
                return Response{deliveredRow(record, "queued")};
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::Queued);
        QCOMPARE(server->requests.size(), 4);
        QCOMPARE(count("POST", root + "drafts/"), 1);
        QCOMPARE(count("GET", root + "drafts/" + draftId), 1);
        QCOMPARE(count("POST", submitPath()), 1);
    }

    void failedOrDifferentDraftReadBackMustNotSubmit()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                record.insert("from_address", "not-the-opened-sender@example.test");
                return Response{QJsonObject{}, 503};
            }
            return Response{record};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::DraftUnverified);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(server->requests.size(), 3);
        QCOMPARE(count("POST", submitPath()), 0);
    }

    void lostSubmitUsesGetByExactIdAndDoesNotReplay_data()
    {
        QTest::addColumn<QString>("readBack");
        QTest::addColumn<Outcome>("expected");
        QTest::newRow("queued") << QStringLiteral("queued") << Outcome::Queued;
        QTest::newRow("sent") << QStringLiteral("sent") << Outcome::Sent;
        QTest::newRow("runtime-failure") << QStringLiteral("failed") << Outcome::DeliveryFailed;
        QTest::newRow("missing") << QString() << Outcome::Unknown;
        QTest::newRow("wrong-account") << QStringLiteral("wrong-account") << Outcome::Unknown;
    }

    void lostSubmitUsesGetByExactIdAndDoesNotReplay()
    {
        QFETCH(QString, readBack);
        QFETCH(Outcome, expected);
        server->handler = [&, this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath())
                return connectionDropped();
            if (request.method == "GET" && request.target.path() == root + "messages/" + draftId && !readBack.isEmpty()) {
                auto row = deliveredRow(record, readBack == QStringLiteral("wrong-account") ? "queued" : readBack);
                if (readBack == QStringLiteral("wrong-account"))
                    row.insert("external_account_uuid", otherAccount);
                return Response{row};
            }
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, expected);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(server->requests.size(), 4);
        QCOMPARE(count("POST", submitPath()), 1);
        QCOMPARE(count("GET", root + "messages/" + draftId), 1);
    }

    void explicitRefusalWithNoAcceptedMessageStaysRejected()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath())
                return Response{QJsonObject{}, 400};
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::Rejected);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(count("POST", submitPath()), 1);
        QCOMPARE(count("GET", root + "messages/" + draftId), 1);
    }

    void revisionConflictLeavesDraftAndNeverRetries()
    {
        server->handler = [this](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath())
                return Response{QJsonObject{}, 412};
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::DraftChanged);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(server->requests.size(), 3);
        QCOMPARE(count("POST", submitPath()), 1);
    }

    void concurrentCallsAndOwnerSwitchAfterInvokeStaySafe()
    {
        std::function<void()> resume;
        server->handler = [&](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                return Response{record, 201};
            }
            if (request.method == "POST" && request.target.path() == submitPath()) {
                Response response{deliveredRow(record, "queued")};
                response.defer = [&](auto deliver) { resume = std::move(deliver); };
                return response;
            }
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(resume);
        std::optional<MailTextSubmission::Result> second;
        submission->submit(input(), [&](auto value) { second = value; });
        QCOMPARE(second->outcome, Outcome::Busy);
        current.userUuid = otherAccount;
        api->setAccessToken("synthetic-other-owner-token");
        QCOMPARE(result->outcome, Outcome::Unknown);
        QCOMPARE(result->messageUuid, draftId);
        resume();
        QCoreApplication::processEvents();
        QCOMPARE(server->requests.size(), 3);
    }

    void ownerOrProjectChangeDuringDraftStopsSend()
    {
        std::function<void()> resume;
        server->handler = [&](const Request &request) {
            if (request.target.path() == root + "folders/" + drafts)
                return Response{folderRow()};
            if (request.method == "POST" && request.target.path() == root + "drafts/") {
                draftId = request.body.value("uuid").toString();
                record = draftRow(request.body, draftId);
                Response response{record, 201};
                response.defer = [&](auto deliver) { resume = std::move(deliver); };
                return response;
            }
            return Response{QJsonObject{}, 404};
        };
        start(input());
        QTRY_VERIFY(resume);
        current.projectUuid = otherAccount;
        resume();
        QTRY_VERIFY(result.has_value());
        QCOMPARE(result->outcome, Outcome::OwnerChanged);
        QCOMPARE(result->messageUuid, draftId);
        QCOMPARE(server->requests.size(), 2);
        QCOMPARE(count("POST", submitPath()), 0);
    }

private:
    MailTextDraft input() const
    {
        // #1333 added cc/bcc slots between recipients and subject.
        return {{current, account, drafts, senderAddress}, {},
                {"one@example.test", "two@example.test"}, {}, {}, "A synthetic subject",
                "A synthetic text body.\n\nNo actual mail transport."};
    }

    void start(MailTextDraft draft)
    {
        result.reset();
        submission->submit(std::move(draft), [this](auto value) { result = std::move(value); });
    }

    QString submitPath() const
    {
        return root + "drafts/" + draftId + "/actions/send/invoke";
    }

    int count(const QByteArray &method, const QString &path) const
    {
        int matches = 0;
        for (const auto &request : server->requests)
            if (request.method == method && request.target.path() == path)
                ++matches;
        return matches;
    }

    std::unique_ptr<MockServer> server;
    std::unique_ptr<ApiClient> api;
    MailSubmissionOwner current;
    std::unique_ptr<MailTextSubmission> submission;
    QJsonObject record;
    QString draftId;
    std::optional<MailTextSubmission::Result> result;
};

QTEST_GUILESS_MAIN(MailTextSubmissionTest)
#include "mail-text-submission-test.moc"
