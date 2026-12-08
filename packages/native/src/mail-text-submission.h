#pragma once

#include "api-client.h"

#include <QPointer>
#include <QStringList>

#include <functional>
#include <memory>

namespace workspace {

// The caller captures this after verifying the workspace session, not from
// editable form values. The generation also prevents a stale composer from
// submitting after sign-out / re-entry with the same account.
struct MailSubmissionOwner {
    QUrl origin;
    QString projectUuid;
    QString userUuid;
    quint64 apiGeneration = 0;
    bool ready = false;
};

struct MailSubmissionBinding {
    MailSubmissionOwner owner;
    QString accountUuid;
    QString draftsFolderUuid;
    QString senderAddress;
};

struct MailTextDraft {
    MailSubmissionBinding binding;
    QString existingDraftUuid; // Nonempty is rejected; this path never edits existing drafts.
    QStringList recipients;
    QStringList cc; // #1333: guarded send carries the envelope chips like the reference draft sync.
    QStringList bcc;
    QString subject;
    QString body;
    // #1374: serialized editor content (html); empty keeps the text-only
    // wire (reference mail-draft-sync.lib.ts:104 @ad280b0 sends html only).
    QString bodyHtml;
};

class MailTextSubmission final : public QObject {
public:
    using OwnerProbe = std::function<MailSubmissionOwner()>;

    enum class Outcome {
        Busy,
        Invalid,
        OwnerChanged,
        FolderUnverified,
        DraftUnverified,   // No send request was issued.
        UnsupportedDraft,  // This helper accepts only a new text draft.
        DraftChanged,      // HTTP 412; leave the saved draft in place.
        Rejected,
        Queued,
        Sent,
        DeliveryFailed,
        Unknown,           // Submission may have happened. Do not retry by creating another draft.
    };

    struct Result {
        Outcome outcome;
        QString messageUuid; // Stable across draft creation, explicit submit, and read-back.
    };

    using Completion = std::function<void(Result)>;

    MailTextSubmission(ApiClient *api, OwnerProbe ownerProbe, QObject *parent = nullptr);
    ~MailTextSubmission() override;

    // One explicit submission request. No POST at any leg is retried
    // by this helper. Follow-up GETs may verify the exact draft or message.
    // No files, MIME generation, background delivery, or UI integration.
    void submit(MailTextDraft input, Completion completion);

private:
    struct Attempt;
    using Reply = std::function<void(const ApiResult &)>;

    bool scopeStillCurrent(const MailSubmissionOwner &binding) const;
    void issue(const QByteArray &method, const QString &path, const QJsonValue &body,
               Reply reply, bool invokesSend = false);
    void verifyFolder();
    void saveDraft();
    void verifySavedDraft();
    void invokeSend();
    void readDelivery(bool initialRefusal);
    void ownerChanged();
    void finish(Outcome outcome);

    QPointer<ApiClient> m_api;
    OwnerProbe m_ownerProbe;
    std::unique_ptr<Attempt> m_attempt;
    quint64 m_serial = 0;
};

} // namespace workspace
