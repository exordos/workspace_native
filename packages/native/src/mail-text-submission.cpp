#include "mail-text-submission.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUuid>

#include <utility>

namespace workspace {
namespace {

using Outcome = MailTextSubmission::Outcome;

const QString mailRoot = QStringLiteral("/api/workspace/v1/mail/");

bool isUuid(const QString &value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"));
    return value.size() == 36 && pattern.match(value).hasMatch() && !QUuid(value).isNull();
}

bool isSingleAddress(const QString &value)
{
    if (value.size() < 3 || value.count(QLatin1Char('@')) != 1
        || value.startsWith(QLatin1Char('@')) || value.endsWith(QLatin1Char('@')))
        return false;
    for (QChar ch : value) {
        if (ch.isSpace() || ch.category() == QChar::Other_Control
            || QStringLiteral(",;<>").contains(ch))
            return false;
    }
    return true;
}

bool ownerMatches(const MailSubmissionOwner &opened, const MailSubmissionOwner &current)
{
    return opened.ready && current.ready && !opened.origin.isEmpty()
        && opened.origin == current.origin && opened.projectUuid == current.projectUuid
        && opened.userUuid == current.userUuid && opened.apiGeneration == current.apiGeneration;
}

bool emptyArrayOrAbsent(const QJsonValue &value)
{
    return value.isUndefined() || (value.isArray() && value.toArray().isEmpty());
}

bool isOnlyPlainDraft(const QJsonObject &row)
{
    const auto reply = row.value(QStringLiteral("reply_to_uuid"));
    if ((!reply.isUndefined() && !reply.isNull()) ||
        !emptyArrayOrAbsent(row.value(QStringLiteral("attachment_urns"))))
        return false;
    // #1333: Cc/Bcc are carried by this path now; the read-back equality in
    // matchesContent pins them against the request, so rejecting non-empty
    // envelopes here would block the very send this guard verifies.
    const auto payload = row.value(QStringLiteral("payload")).toObject();
    const auto images = payload.value(QStringLiteral("inline_images"));
    const auto parts = payload.value(QStringLiteral("parts"));
    if (payload.value(QStringLiteral("kind")) != QStringLiteral("multipart")
        || !parts.isArray()
        || (!images.isUndefined() && !(images.isObject() && images.toObject().isEmpty())))
        return false;
    const auto list = parts.toArray();
    // A single editor field cannot unambiguously replace multiple MIME parts.
    if (list.size() > 1)
        return false;
    for (const auto &part : list) {
        const auto fields = part.toObject();
        const auto kind = fields.value(QStringLiteral("kind"));
        // #1374: the editor wire carries an html part when the compose editor
        // produced formatted content; both single-part shapes are sendable.
        if (!(kind == QStringLiteral("text") || kind == QStringLiteral("html"))
            || !fields.value(QStringLiteral("content")).isString())
            return false;
    }
    return true;
}

bool matchesIdentity(const QJsonObject &row, const MailSubmissionBinding &binding, const QString &uuid)
{
    return row.value(QStringLiteral("uuid")) == uuid
        && row.value(QStringLiteral("project_id")) == binding.owner.projectUuid
        && row.value(QStringLiteral("external_account_uuid")) == binding.accountUuid;
}

bool matchesContent(const QJsonObject &row, const QJsonObject &request)
{
    return row.value(QStringLiteral("to_addresses")) == request.value(QStringLiteral("to_addresses"))
        && row.value(QStringLiteral("cc_addresses")) == request.value(QStringLiteral("cc_addresses"))
        && row.value(QStringLiteral("bcc_addresses")) == request.value(QStringLiteral("bcc_addresses"))
        && row.value(QStringLiteral("subject")) == request.value(QStringLiteral("subject"))
        && row.value(QStringLiteral("payload")).toObject().value(QStringLiteral("parts"))
            == request.value(QStringLiteral("payload")).toObject().value(QStringLiteral("parts"));
}

bool matchesDraft(const QJsonObject &row, const MailSubmissionBinding &binding, const QString &uuid)
{
    return matchesIdentity(row, binding, uuid)
        && row.value(QStringLiteral("folder_uuid")) == binding.draftsFolderUuid
        && row.value(QStringLiteral("from_address")) == binding.senderAddress
        && row.value(QStringLiteral("delivery_status")) == QStringLiteral("draft");
}

QString draftRevision(const QJsonObject &row)
{
    const auto revision = row.value(QStringLiteral("updated_at")).toString();
    static const QRegularExpression utc(
        QStringLiteral(R"(\A[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{6}Z\z)"));
    return utc.match(revision).hasMatch() ? revision : QString{};
}

bool couldHaveMutated(const ApiResult &reply)
{
    return reply.transportFailed || reply.status == 0 || reply.status == 409
        || reply.status >= 500 || (reply.status >= 200 && reply.status < 300);
}

Outcome deliveryOutcome(const QJsonObject &row, const MailSubmissionBinding &binding,
                        const QString &uuid, const QJsonObject &request)
{
    if (!matchesIdentity(row, binding, uuid)
        || row.value(QStringLiteral("from_address")) != binding.senderAddress
        || !isOnlyPlainDraft(row) || !matchesContent(row, request))
        return Outcome::Unknown;
    const auto state = row.value(QStringLiteral("delivery_status")).toString();
    if (state == QStringLiteral("queued"))
        return Outcome::Queued;
    if (state == QStringLiteral("sent"))
        return Outcome::Sent;
    if (state == QStringLiteral("failed"))
        return Outcome::DeliveryFailed;
    return Outcome::Unknown;
}

} // namespace

struct MailTextSubmission::Attempt {
    MailSubmissionBinding binding;
    QString draftUuid;
    bool sendDispatched = false;
    QJsonObject request;
    ApiClient::RequestId inFlight;
    Completion completion;
};

MailTextSubmission::MailTextSubmission(ApiClient *api, OwnerProbe ownerProbe, QObject *parent)
    : QObject(parent), m_api(api), m_ownerProbe(std::move(ownerProbe))
{
    if (api) {
        connect(api, &ApiClient::sessionChanged, this, [this] { ownerChanged(); });
        connect(api, &QObject::destroyed, this, [this] { ownerChanged(); });
    }
}

MailTextSubmission::~MailTextSubmission()
{
    auto attempt = std::move(m_attempt);
    if (attempt && m_api)
        m_api->cancelRequest(attempt->inFlight);
}

bool MailTextSubmission::scopeStillCurrent(const MailSubmissionOwner &binding) const
{
    return m_api && m_ownerProbe && m_api->server() == binding.origin
        && m_api->generation() == binding.apiGeneration
        && ownerMatches(binding, m_ownerProbe());
}

void MailTextSubmission::submit(MailTextDraft input, Completion completion)
{
    if (!completion)
        return;
    if (m_attempt) {
        completion({Outcome::Busy, {}});
        return;
    }
    if (!input.existingDraftUuid.isEmpty()) {
        completion({Outcome::UnsupportedDraft, {}});
        return;
    }
    const auto &binding = input.binding;
    if (!isUuid(binding.owner.projectUuid) || !isUuid(binding.owner.userUuid)
        || !isUuid(binding.accountUuid) || !isUuid(binding.draftsFolderUuid)
        || !isSingleAddress(binding.senderAddress)
        || input.recipients.isEmpty() || input.body.trimmed().isEmpty()
        || input.body.contains(QChar::Null)
        || input.subject.contains(QLatin1Char('\r')) || input.subject.contains(QLatin1Char('\n'))
        || input.subject.contains(QChar::Null)) {
        completion({Outcome::Invalid, {}});
        return;
    }
    QJsonArray recipients;
    QJsonArray ccAddresses;
    QJsonArray bccAddresses;
    // #1333: every recipient family rides the wire; all three lists share the
    // exact single-address validation the To list always had.
    const auto normalize = [](const QStringList &values, QJsonArray &out) {
        for (const auto &raw : values) {
            const auto address = raw.trimmed();
            if (!isSingleAddress(address) || raw.contains(QLatin1Char('\r')) || raw.contains(QLatin1Char('\n')))
                return false;
            out.append(address);
        }
        return true;
    };
    if (!normalize(input.recipients, recipients) || !normalize(input.cc, ccAddresses)
        || !normalize(input.bcc, bccAddresses)) {
        completion({Outcome::Invalid, {}});
        return;
    }
    if (!scopeStillCurrent(binding.owner)) {
        completion({Outcome::OwnerChanged, {}});
        return;
    }
    auto attempt = std::make_unique<Attempt>();
    attempt->binding = binding;
    attempt->draftUuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    attempt->request = QJsonObject{
        {QStringLiteral("to_addresses"), recipients},
        {QStringLiteral("cc_addresses"), ccAddresses},
        {QStringLiteral("bcc_addresses"), bccAddresses},
        {QStringLiteral("subject"), input.subject},
        {QStringLiteral("payload"), QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("multipart")},
            // #1374: formatted editor content rides as an html part on the
            // created draft too, mirroring the reference send-from-draft flow.
            {QStringLiteral("parts"), input.bodyHtml.isEmpty()
                ? QJsonArray{QJsonObject{
                    {QStringLiteral("kind"), QStringLiteral("text")},
                    {QStringLiteral("content"), input.body}}
                }
                : QJsonArray{QJsonObject{
                    {QStringLiteral("kind"), QStringLiteral("html")},
                    {QStringLiteral("content"), input.bodyHtml}}}}}},
    };
    attempt->completion = std::move(completion);
    ++m_serial;
    m_attempt = std::move(attempt);
    verifyFolder();
}

void MailTextSubmission::issue(const QByteArray &method, const QString &path,
                               const QJsonValue &body, Reply reply, bool invokesSend)
{
    if (!m_attempt)
        return;
    if (!scopeStillCurrent(m_attempt->binding.owner)) {
        ownerChanged();
        return;
    }
    const auto serial = m_serial;
    const QPointer<MailTextSubmission> self(this);
    const auto api = m_api;
    // Once the call is handed to transport, even a scope change cannot prove
    // the request never committed under the previous session.
    m_attempt->sendDispatched |= invokesSend;
    const auto id = api->request(method, path, body, {}, [self, serial, reply = std::move(reply)](const ApiResult &result) {
        if (!self || !self->m_attempt || self->m_serial != serial)
            return;
        self->m_attempt->inFlight = {};
        if (!self->scopeStillCurrent(self->m_attempt->binding.owner)) {
            self->ownerChanged();
            return;
        }
        reply(result);
    });
    if (self && self->m_attempt && self->m_serial == serial)
        self->m_attempt->inFlight = id;
    else if (api)
        api->cancelRequest(id);
}

void MailTextSubmission::verifyFolder()
{
    issue("GET", mailRoot + QStringLiteral("folders/") + m_attempt->binding.draftsFolderUuid, {},
        [this](const ApiResult &reply) {
            const auto folder = reply.data.toObject();
            const auto &binding = m_attempt->binding;
            if (!reply.ok() || !matchesIdentity(folder, binding, binding.draftsFolderUuid)
                || folder.value(QStringLiteral("kind")) != QStringLiteral("drafts")) {
                finish(Outcome::FolderUnverified);
                return;
            }
            saveDraft();
        });
}

void MailTextSubmission::saveDraft()
{
    auto body = m_attempt->request;
    body.insert(QStringLiteral("uuid"), m_attempt->draftUuid);
    body.insert(QStringLiteral("folder_uuid"), m_attempt->binding.draftsFolderUuid);
    issue("POST", mailRoot + QStringLiteral("drafts/"), body, [this](const ApiResult &reply) {
        const auto row = reply.data.toObject();
        const auto revision = draftRevision(row);
        if (reply.ok() && matchesDraft(row, m_attempt->binding, m_attempt->draftUuid)
            && isOnlyPlainDraft(row) && matchesContent(row, m_attempt->request)
            && !revision.isEmpty()) {
            invokeSend();
        } else if (couldHaveMutated(reply)) {
            verifySavedDraft();
        } else {
            finish(Outcome::DraftUnverified);
        }
    });
}

void MailTextSubmission::verifySavedDraft()
{
    issue("GET", mailRoot + QStringLiteral("drafts/") + m_attempt->draftUuid, {},
        [this](const ApiResult &reply) {
            const auto row = reply.data.toObject();
            const auto revision = draftRevision(row);
            if (reply.ok() && matchesDraft(row, m_attempt->binding, m_attempt->draftUuid)
                && isOnlyPlainDraft(row) && matchesContent(row, m_attempt->request)
                && !revision.isEmpty())
                invokeSend();
            else
                finish(Outcome::DraftUnverified);
        });
}

void MailTextSubmission::invokeSend()
{
    // The live server strict-validates the invoke body: any unknown field -
    // notably the expected_updated_at this client used to send - is rejected
    // with 400 ValidationErrorException, while an empty object queues the
    // draft (measured on workspace.exordos.com, 2026-12-05). Optimistic
    // concurrency at invoke is not a server capability; the guarded send is
    // carried by the verified draft echo in saveDraft()/verifySavedDraft().
    // The reference client posts {} as well (mail-drafts.api.ts sendDraft).
    issue("POST", mailRoot + QStringLiteral("drafts/") + m_attempt->draftUuid
            + QStringLiteral("/actions/send/invoke"), QJsonObject{},
        [this](const ApiResult &reply) {
        if (reply.status == 412) {
            finish(Outcome::DraftChanged);
            return;
        }
        const auto result = reply.ok() ? deliveryOutcome(reply.data.toObject(), m_attempt->binding,
                m_attempt->draftUuid, m_attempt->request) : Outcome::Unknown;
        if (result != Outcome::Unknown)
            finish(result);
        else
            readDelivery(!couldHaveMutated(reply));
    }, true);
}

void MailTextSubmission::readDelivery(bool initialRefusal)
{
    issue("GET", mailRoot + QStringLiteral("messages/") + m_attempt->draftUuid, {},
        [this, initialRefusal](const ApiResult &reply) {
            if (reply.ok()) {
                finish(deliveryOutcome(reply.data.toObject(), m_attempt->binding,
                                       m_attempt->draftUuid, m_attempt->request));
            } else {
                // A definite refusal plus absence of the message is distinct
                // from an ambiguous POST followed by a missing/lagging GET.
                finish(initialRefusal && reply.status == 404 ? Outcome::Rejected : Outcome::Unknown);
            }
        });
}

void MailTextSubmission::ownerChanged()
{
    if (m_attempt)
        finish(m_attempt->sendDispatched ? Outcome::Unknown : Outcome::OwnerChanged);
}

void MailTextSubmission::finish(Outcome outcome)
{
    auto attempt = std::move(m_attempt);
    if (m_api)
        m_api->cancelRequest(attempt->inFlight);
    attempt->completion({outcome, std::move(attempt->draftUuid)});
}

} // namespace workspace
