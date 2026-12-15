#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVector>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

#include "api-client.h"
#include "mail-text-submission.h"

namespace workspace {

class NativeCacheService;
class FileClient;
class MailRemoteImages;

// Reads the project-scoped Workspace mailbox, with a labelled preview for older servers.
class MailStore final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList folders READ folders NOTIFY mailChanged)
    Q_PROPERTY(QString folderId READ folderId NOTIFY mailChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY mailChanged)
    Q_PROPERTY(bool live READ live NOTIFY mailChanged)
    Q_PROPERTY(bool actionBusy READ actionBusy NOTIFY mailChanged)
    Q_PROPERTY(QString actionError READ actionError NOTIFY mailChanged)
    Q_PROPERTY(QVariantList moveTargets READ moveTargets NOTIFY mailChanged)
    Q_PROPERTY(bool offersArchive READ offersArchive NOTIFY mailChanged)
    // #1255: live compose attachment slots {id,name,size,type,path,state,urn,retryable}.
    Q_PROPERTY(QVariantList composeAttachments READ composeAttachmentRows NOTIFY composeAttachmentsChanged)
    Q_PROPERTY(bool offersReportSpam READ offersReportSpam NOTIFY mailChanged)
    Q_PROPERTY(bool offersTrash READ offersTrash NOTIFY mailChanged)
    Q_PROPERTY(bool sampleFolders READ hasSampleFolders NOTIFY mailChanged)
    Q_PROPERTY(bool sampleMessages READ hasSampleMessages NOTIFY mailChanged)
    Q_PROPERTY(QString state READ state NOTIFY mailChanged)
    Q_PROPERTY(QString selectedMessageUuid READ selectedMessageUuid NOTIFY mailChanged)
    Q_PROPERTY(QVariantMap inlineImageData READ inlineImageData NOTIFY inlineImageDataChanged)
    Q_PROPERTY(QVariantMap remoteImageData READ remoteImageData NOTIFY remoteImageDataChanged)
    Q_PROPERTY(bool listTruncated READ listTruncated NOTIFY mailChanged)
    Q_PROPERTY(bool draftsUnavailable READ draftsUnavailable NOTIFY mailChanged)
    // #1113: a warm folder's background revalidation failed - the rows on
    // screen are the saved snapshot, possibly stale, and Retry is offered at
    // the notice. Folder-scoped: only the folder whose traversal failed.
    Q_PROPERTY(bool refreshFailed READ refreshFailed NOTIFY mailChanged)
    Q_PROPERTY(bool draftBusy READ draftBusy NOTIFY mailChanged)
    // #1258: non-empty while the server copy of the just-saved compose draft
    // diverges from what this client persisted (mail.compose.draftConflict):
    // {uuid, subject, body} carries the server copy for the composer panel.
    Q_PROPERTY(QVariantMap draftConflict READ draftConflict NOTIFY mailChanged)
    // #1225: custom-folder CRUD in the sidebar (reference mail-sidebar.ui.tsx
    // :282-436). folderPending drives the `mail.actions.pending` line while a
    // mutation is in flight; folderError carries the reference's inline
    // `folderNotEmpty` / `folderChangeError` lines.
    Q_PROPERTY(bool folderPending READ folderPending NOTIFY mailChanged)
    Q_PROPERTY(QString folderError READ folderError NOTIFY mailChanged)
    Q_PROPERTY(int pageNumber READ pageNumber NOTIFY mailChanged)
    Q_PROPERTY(bool pageHasPrevious READ pageHasPrevious NOTIFY mailChanged)
    Q_PROPERTY(bool pageHasNext READ pageHasNext NOTIFY mailChanged)
    Q_PROPERTY(bool pagePending READ pagePending NOTIFY mailChanged)
    Q_PROPERTY(bool serverPaged READ serverPaged NOTIFY mailChanged)
    // #1368: true while the last publish APPENDED an older batch below the
    // rows on screen (scroll-edge continuation). The page keeps its reading
    // position in that case instead of resetting to the page top.
    Q_PROPERTY(bool pageWasAppended READ pageWasAppended NOTIFY mailChanged)
    Q_PROPERTY(QString pageError READ pageError NOTIFY mailChanged)

public:
    explicit MailStore(ApiClient *api, QObject *parent = nullptr);
    ~MailStore() override;

    QVariantList folders() const { return m_folders; }
    QString folderId() const { return m_folderId; }
    QVariantList messages() const { return m_messages; }
    bool live() const { return m_workspaceMailbox; }
    bool actionBusy() const { return m_actionBusy; }
    bool draftBusy() const { return m_draftBusy; }
    QVariantMap draftConflict() const { return m_draftConflict; }
    QString actionError() const { return m_actionError; }
    QVariantList moveTargets() const;
    // #1244: the reader action bar offers archive / report-spam / trash only
    // when the mailbox's own account carries those folder kinds (reference
    // mail-action-props.hook.tsx:202-210).
    bool offersArchive() const { return currentAccountFolderKindPresent(QStringLiteral("archive")); }
    bool offersReportSpam() const { return currentAccountFolderKindPresent(QStringLiteral("spam")); }
    bool offersTrash() const { return currentAccountFolderKindPresent(QStringLiteral("trash")); }
    Q_INVOKABLE void applyMessageAction(const QString &action, const QString &targetFolder = {});
    // One explicit batch over the visible folder page; never an auto action.
    // Returns a nonzero token only for a valid, accepted submission.
    Q_INVOKABLE quint64 applyMessageBatch(const QString &action, const QStringList &messageUuids,
                                         const QString &targetFolder = {});
    // #1047: deployed-mailbox draft CRUD on the /mail/drafts/ collection
    // (backend docs/en/mail_api.md: POST creates, PUT {uuid} edits, DELETE
    // {uuid} removes). Preview/sample mode stays untouched: canSaveDraft()
    // answers false there and the calls are no-ops.
    Q_INVOKABLE bool canSaveDraft() const;
    void useTextSubmission(MailTextSubmission::OwnerProbe owner,
                           std::function<QVariantList()> accounts);
    Q_INVOKABLE QVariantMap bindNewTextSubmission();
    // #1360: the From selector rebinds the guarded submission to another
    // active mailbox (its own unique Drafts folder and verified sender).
    // Refused while a send is in flight or when the target cannot be bound
    // unambiguously; the same account returns the current token unchanged.
    Q_INVOKABLE QVariantMap rebindNewTextSubmission(const QString &accountUuid);
    Q_INVOKABLE bool sendNewText(quint64 token, const QStringList &recipients,
                                 const QStringList &cc, const QStringList &bcc,
                                 const QString &subject, const QString &body,
                                 const QString &bodyHtml = QString());
    // #1054: returns the session token of the accepted submission (0 when the
    // call was refused). draftSaved/draftFailed echo that token so a reply can
    // only settle the compose session that created it.
    Q_INVOKABLE quint64 saveDraft(const QString &draftUuid, const QStringList &recipients,
                                  const QString &subject, const QString &body);
    // #1253: the reference draft wire carries cc_addresses/bcc_addresses and
    // files the draft in the selected sender's mailbox
    // (mail-draft-sync.lib.ts:98-108 @ad280b0).
    Q_INVOKABLE quint64 saveDraft(const QString &draftUuid, const QStringList &recipients,
                                  const QStringList &cc, const QStringList &bcc,
                                  const QString &subject, const QString &body,
                                  const QString &accountUuid = QString(),
                                  // #1374: serialized editor content (html part).
                                  // exordy finding 4818903861: a null QVariant is a
                                  // caller without editor state (legacy text wire);
                                  // an explicit empty string is an emptied editor
                                  // and must replace (not retain) the cached html.
                                  const QVariant &bodyHtml = QVariant());
    // #1189: the compose dialog instance
    // IS the composer session (NativeMailPage keeps exactly one at a time),
    // so destroying it is the store's observation of a discard: the parked
    // create identity dies with its composer and a replacement composer
    // mints its own. The compose dialog calls this from Component.
    // onDestruction.
    Q_INVOKABLE void abandonUnconfirmedDraftCreate();
    // #1253: addresses seen in the downloaded mail (senders and recipients),
    // first-seen order - the native suggestion directory until a contact
    // email ledger exists (the reference passes workspace contacts).
    Q_INVOKABLE QStringList recipientDirectory() const;
    Q_INVOKABLE void deleteDraft(const QString &uuid);
    // #1258: the composer's conflict resolution (mail.compose.keepLocalDraft /
    // useServerDraft). Keep-local acknowledges the current server copy so the
    // notice stays dismissed until that copy diverges again; use-server adopts
    // it as the new baseline and notifies the composer to remount (reference
    // mail-compose-props.hook.ts:168-172 @ad280b0).
    // #1359: the calling composer passes the uuid of the draft it edits; a
    // resolution whose uuid does not own the stored conflict is a no-op
    // (reference mail-drafts.model.ts:711-729 resolveConflict(uuid, choice)).
    Q_INVOKABLE void resolveDraftConflict(const QString &draftUuid, bool useServer);
    // #1255: compose attachment slots (docs/NATIVE_DESKTOP_MAIL_COMPOSE_ATTACHMENTS.md).
    // The store owns the slots: adding a file starts the /files/ upload per slot
    // immediately (reference mail-drafts.model.ts:552-583), saveDraft refuses
    // while any slot lacks a resolved urn and sends attachment_urns on the
    // draft row (mail-draft-sync.lib.ts:131).
    QVariantList composeAttachmentRows() const;
    Q_INVOKABLE void addComposeAttachments(const QList<QUrl> &urls);
    Q_INVOKABLE void replaceComposeAttachment(int slotId, const QUrl &url);
    Q_INVOKABLE void removeComposeAttachment(int slotId);
    Q_INVOKABLE void retryComposeAttachment(int slotId);
    Q_INVOKABLE void adoptDraftAttachments(const QVariantList &rows);
    Q_INVOKABLE void resetComposeAttachments();
    // #1225: custom-folder CRUD on the /mail/folders/ collection (backend
    // mail_api.md: POST {external_account_uuid,name,kind:"custom"} creates,
    // PUT {uuid} {name} renames, DELETE {uuid} removes; a DELETE on a
    // non-empty folder answers 400 -> the reference's folderNotEmpty line).
    // Preview/sample mode never mutates: the calls are no-ops there and the
    // sidebar hides the affordances (reference hides them when the handlers
    // are absent). Renaming/deleting a non-custom or unknown folder is
    // refused client-side with the generic error line, like the reference's
    // changeFolder guard.
    bool folderPending() const { return m_folderPending; }
    QString folderError() const { return m_folderError; }
    Q_INVOKABLE void createFolder(const QString &accountUuid, const QString &name);
    Q_INVOKABLE void renameFolder(const QString &folderUuid, const QString &name);
    Q_INVOKABLE void deleteFolder(const QString &folderUuid);
    // The reference clears the folder error line when the delete dialog
    // opens (mail-sidebar.ui.tsx:307 setFolderError(undefined)); the sidebar
    // then never repaints a stale refusal inside the fresh dialog.
    Q_INVOKABLE void clearFolderError();
    bool hasSampleFolders() const { return m_sampleMode; }
    bool hasSampleMessages() const { return m_sampleMessages; }
    QString state() const { return m_state; }
    QString selectedMessageUuid() const { return m_selectedMessage; }
    QVariantMap inlineImageData() const { return m_inlineImageData; }
    QVariantMap remoteImageData() const;
    Q_INVOKABLE void loadRemoteImages(const QString &messageUuid, const QStringList &urls);
    // Test seam: inject completed remote rasters for the open message (the
    // real fetch is SSRF-guarded and cannot reach the loopback test server).
    void preloadRemoteImagesForTest(const QString &messageUuid, const QVariantMap &images);
    // #1603 test seam: counts guarded loadRemoteImages dispatches so the
    // consent toggle can pin "at most one fetch per message" across repeated
    // show/hide flips (the loopback SSRF guard keeps the real fetch away
    // from the mock server, so the request count is unobservable there).
    int remoteImageStartsForTest() const { return m_remoteImageStarts; }
    bool listTruncated() const { return m_listTruncated; }
    bool draftsUnavailable() const { return m_draftsUnavailable; }
    bool refreshFailed() const { return m_refreshStaleFolders.contains(m_folderId); }

    // #1036: shrink the pagination page budget in tests so the partial-result
    // corridor is reachable without a 50k-message mailbox.
    void setPageCapForTest(int cap) { m_pageCap = qMax(1, cap); }

    // #1256: outgoing attempts ledger (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md).
    // Dormant by contract: the send wire API is a follow-up round, so the
    // ledger only mirrors locally-set state (reference mail-outgoing.model.ts
    // @ad280b0). Statuses prepared|checking|retryable|queued|sent|failed;
    // `sent` attempts leave the visible list, attention = retryable|failed,
    // ordering is attention-first then updatedAt desc, tie-break uuid asc.
    Q_INVOKABLE QVariantList outboxItems(const QString &accountUuid) const;
    Q_INVOKABLE int outboxAttentionCount(const QString &accountUuid) const;
    bool hasOutgoingAttempts() const { return !m_outgoing.isEmpty(); }
    // Retry is legal only from `retryable`, copy only from `failed`
    // (reference retrySend/copyFailedMessage guards). Both are local-only
    // transitions while the send API round is open.
    Q_INVOKABLE bool retryOutgoingAttempt(const QString &uuid);
    Q_INVOKABLE bool copyFailedOutgoingAttempt(const QString &uuid);
    // Test seeding seam: builds/updates one attempt {uuid,account,subject,
    // status,updatedAt}; no HTTP, no timers.
    void seedOutgoingAttemptForTest(const QVariantMap &row);
    void clearOutgoingAttemptsForTest();

    void setProject(const QString &project);
    void reset();
    Q_INVOKABLE QVariantList describeAttachments(const QList<QUrl> &urls) const;
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void selectFolder(const QString &folder);
    Q_INVOKABLE void selectMessage(const QString &uuid);
    static constexpr int FolderPageSize = 50;
    int pageNumber() const { return m_pageIndex + 1; }
    bool pageHasPrevious() const { return m_pageIndex > 0; }
    bool pageHasNext() const;
    bool pagePending() const { return m_pagePending; }
    bool serverPaged() const { return m_scopedPage; }
    bool pageWasAppended() const { return m_pageWasAppended; }
    QString pageError() const { return m_pageError; }
    Q_INVOKABLE void previousPage();
    Q_INVOKABLE void nextPage();
    // #1368: scroll-edge continuation. Like nextPage() but the fetched batch
    // is appended below the visible rows (deduped by uuid) so the viewport
    // keeps its place; explicit Previous/Next navigation keeps replacing.
    Q_INVOKABLE void appendNextPage();
    Q_INVOKABLE void setFolderSearchMode(bool enabled);
    void useCache(NativeCacheService *cache);
    void setFolderPagingEnabledForTest(bool enabled) { m_folderPagingEnabled = enabled; }

    // #1241: reader attachment download flow (mail-reader-props.hook.ts:112-173).
    // Clicks dedup per (message, file uuid); opening another message cancels
    // every in-flight mail attachment download (reference abort semantics).
    // 403/404 unions the file uuid into the message's unavailable set
    // (attachmentStatesChanged); other failures only emit the retry verdict.
    Q_INVOKABLE void downloadAttachment(const QString &messageUuid, const QVariantMap &attachment);
    Q_INVOKABLE QStringList unavailableAttachmentUuids(const QString &messageUuid) const;
    // Test seam (no NOTIFY consumers): reading records the final destination of
    // the last completed download; writing a directory redirects where later
    // downloads land (empty clears both), so window cases pin the derived
    // filename without touching the real Downloads directory.
    QString mailAttachmentSavePathForTest() const { return m_mailAttachmentSavePath; }
    void setMailAttachmentSavePathForTest(const QString &path);
    // exordy finding 4866818179: test hook fired inside startComposeUpload
    // right after the slot path has been validated as a readable regular
    // file and before the upload reads it. A test substitutes the path in
    // this gap (regular file -> writer-less FIFO) to pin that the upload
    // still cannot freeze the GUI thread. Production never installs it.
    void setComposeUploadProbeGapForTest(std::function<void()> hook);

signals:
    void mailChanged();
    // #1372: an outgoing attempt's status actually changed on a ledger write
    // (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md, "Delivery toasts"). Fires only for
    // transitions of an EXISTING attempt - a fresh insert carries no previous
    // status and never toasts (mail-outgoing-notifications.hook.ts:96-98
    // @ad280b0), and an idempotent write (same status) is silent.
    void outgoingAttemptTransitioned(const QString &uuid, const QString &accountUuid,
                                     const QString &previousStatus, const QString &status);
    void inlineImageDataChanged();
    void remoteImageDataChanged();
    void ownerRetired();
    void messageBatchFinished(quint64 token, const QStringList &failedUuids, int succeededCount);
    // Draft mutation completions (#1047). draftFailed carries the server
    // error text when the mutation reached the collection, otherwise the
    // local refusal reason. The first argument is the mutation session token
    // (#1054): a fresh session id echoes back to its own submitter, 0 is a
    // session-less refusal (guard rejection) meant as a broadcast notice.
    void draftSaved(quint64 session, const QString &draftUuid);
    void draftFailed(quint64 session, const QString &reason);
    // #1258: the composer chose "use the server version"; subject + text body
    // + body html to remount the editor with the server copy (exordy finding
    // 4818903853: the html rides too, so an html draft remounts with its
    // formatting instead of an empty body). #1359: the first argument is the
    // owning draft uuid - only a composer editing that draft may consume.
    void draftServerDraftChosen(const QString &draftUuid,
                                const QString &subject,
                                const QString &body,
                                const QString &html);
    // #1255: a compose attachment slot changed (added, upload settled, removed).
    void composeAttachmentsChanged();
    void draftDeleted(const QString &uuid);
    void textSubmissionFinished(quint64 token, const QString &outcome, const QString &messageUuid);
    // #1241: the per-message unavailable-attachment set changed (403/404
    // verdict landed); readers re-read unavailableAttachmentUuids().
    void attachmentStatesChanged();
    // #1241: a download attempt settled for that message. failureKind:
    // 0 = success, 1 = the attachment is unavailable (also moved the set),
    // 2 = generic failure, the card stays clickable (retry toast).
    // Cancellations (message change) never emit anything.
    void attachmentDownloadFinished(const QString &messageUuid, bool success, int failureKind);

private:
    // #1256: local-only outgoing attempt ledger. The send wire API round will
    // drive real transitions; until then only the seams below mutate it.
    struct OutgoingAttempt
    {
        QString uuid;
        QString accountUuid;
        QString subject;
        // Reference subject is `string | null`: "no subject was ever sent"
        // (fallback "Message {8}") is distinct from an empty subject
        // ("No subject"), so the seed round records which one it got.
        bool subjectNull = true;
        QString status;
        QDateTime updatedAt;
    };
    QVector<OutgoingAttempt> m_outgoing;
    static bool outboxNeedsAttention(const QString &status)
    {
        return status == QStringLiteral("retryable") || status == QStringLiteral("failed");
    }

    struct MessageBatch;
    void runMessageBatch(const std::shared_ptr<MessageBatch> &batch);
    quint64 m_messageBatchToken = 0;
    QVariantMap selectedWorkspaceMessage() const;
    void updateInlineImageSelection();
    // #1383 round 3: retiring the inline set on a same-message refresh must
    // not retire the loaded remote rasters - they belong to the open
    // message's HTML body, and the retained reader document cannot ask for
    // them again (the show-external-images action stays hidden while the
    // user's request stands). Only selection/session changes retire both.
    void retireInlineImages(bool alsoRemoteImages = true);
    void fetchNextInlineImage(quint64 revision);
    QString draftsFolderUuid(const QString &account = QString()) const;
    QVariantMap activeSender(const QString &accountUuid) const;
    std::function<QVariantList()> m_submissionAccounts;
    std::unique_ptr<MailTextSubmission> m_textSubmission;
    MailTextSubmission::OwnerProbe m_submissionOwner;
    std::optional<MailSubmissionBinding> m_submissionBinding;
    quint64 m_submissionToken = 0;
    bool m_submissionBusy = false;
    bool isDraftsFolder(const QString &folderId) const;
    void loadMessages(bool preserveSelection = false, bool allowSnapshot = false);
    void loadWorkspaceDrafts(quint64 token, const QString &folderUuid,
                             QJsonArray rows = {}, QSet<QByteArray> markers = {},
                             const QByteArray &marker = {},
                             bool messageTruncated = false,
                             QVariantList messagesSide = {}, bool scoped = false);
    void invalidateDraftsFolderSnapshots();
    void loadPreviewFolders(quint64 token);
    // #1225: one folder mutation on the wire (POST/PUT/DELETE on
    // /mail/folders/), shared pending/error bookkeeping for all three verbs.
    void sendFolderMutation(const QByteArray &verb, const QString &path,
                            const QJsonObject &body, bool deleting);
    void loadWorkspacePage(bool folders, quint64 token, QJsonArray rows = {},
                           QSet<QByteArray> markers = {}, const QByteArray &marker = {},
                           bool revalidate = false, bool traversalTruncated = false,
                           const QString &scopedSearchFolder = {});
    // #1058: the last complete view fetched for each folder this session.
    // Switching back paints it immediately (state stays ready) while a
    // background revalidation reconciles changed rows; only a folder with no
    // snapshot yet shows the loading spinner. Cleared with the session.
    struct FolderSnapshot
    {
        QVariantList rows;
        bool truncated = false;
    };
    void captureFolderSnapshot();
    bool loadFolderPage(quint64 token, int index, bool allowSnapshot, bool navigation = false,
                        bool append = false);
    std::optional<QVariantList> folderPageRows(const QJsonArray &rows,
        const QString &folder, const QString &account, bool summary) const;
    void publishFolderPage(QVariantList rows, int index, const QByteArray &next, bool fresh);
    void appendFolderPage(QVariantList rows, int index, const QByteArray &next);
    void invalidateFolderPages();
    struct CachedFolderPage {
        QVariantList rows;
        QByteArray next;
    };
    QHash<QString, CachedFolderPage> m_pageCache;
    QStringList m_pageCacheOrder;
    QList<QByteArray> m_pageCursors{QByteArray{}};
    QByteArray m_pageNext;
    QString m_pageError;
    bool m_pagePending = false;
    bool m_scopedPage = false;
    bool m_pageWasAppended = false;
    bool m_folderSearch = false;
    bool m_folderPagingEnabled = true;
    bool m_folderPagingUnsupported = false;
    bool m_skipPageCache = false;
    int m_pageIndex = 0;
    QPointer<NativeCacheService> m_cache;

    QHash<QString, FolderSnapshot> m_folderSnapshots;
    // #1241: reader attachment downloads. m_attachmentTransfers maps
    // message uuid -> (file uuid -> FileClient operation id); a completion
    // whose (message, file) pair left the map was cancelled by a message
    // change and is dropped silently. m_unavailableAttachments is the
    // reference's per-opened-message union of 403/404 verdicts.
    std::unique_ptr<FileClient> m_files;
    QHash<QString, QHash<QString, quint64>> m_attachmentTransfers;
    QHash<QString, QSet<QString>> m_unavailableAttachments;
    QString m_mailAttachmentSavePath;
    // Test-only download directory (set through setMailAttachmentSavePathForTest).
    QString m_mailAttachmentDownloadDir;
    void cancelAttachmentTransfers();
    bool m_workspaceMailbox = false;
    bool m_listTruncated = false;
    bool m_draftsUnavailable = false;
    // #1113: folders whose latest background revalidation failed; the
    // verdict retires when a later traversal of that folder completes.
    QSet<QString> m_refreshStaleFolders;
    int m_pageCap = 500;
    bool m_actionBusy = false;
    // #1225: in-flight custom-folder mutation + the last refusal line
    // (folderNotEmpty / folderChangeError), rendered under the sidebar list.
    bool m_folderPending = false;
    QString m_folderError;
    bool m_draftBusy = false;
    QJsonObject m_draftCreateRequest;
    // #1189: verdict of an unconfirmed create POST. Uncertain means neither
    // the POST reply nor a read back proved the outcome, so an edited save
    // must reconcile that identity before writing a newer snapshot instead
    // of POSTing a twin; Missing means a read back proved the row absent,
    // so the next create may reuse the scoped identity without probing.
    enum class DraftCreateOutcome { None, Uncertain, Missing };
    DraftCreateOutcome m_draftCreateOutcome = DraftCreateOutcome::None;
    // #1189: session token of a create
    // whose composer was destroyed while the request was still in flight.
    // That late reply may settle the save itself but must not park a create
    // identity into the store's ledger, or a replacement composer would
    // reconcile (and could overwrite) the abandoned draft.
    quint64 m_draftAbandonedSession = 0;
    // #1054: monotonic token handed to every accepted draft mutation; the
    // reply echoes it back so listeners can match it to their own session.
    quint64 m_draftSession = 0;
    // #1047 exordy finding 4733892323: the selection of a collection-only
    // draft is validated once the /mail/drafts/ merge has landed, because
    // the message page alone cannot know those rows.
    bool m_deferSelectionValidation = false;
    // #1047 exordy finding 4733892318: raw payload of draft rows keyed by
    // uuid, so an edit PUT preserves the parts the plain-text dialog cannot
    // represent (html etc.) instead of replacing the whole payload.
    void observeDraftConflictRow(const QJsonObject &object);
    QHash<QString, QJsonObject> m_draftPayloads;
    // #1258: baseline of the composer's last persisted draft + conflict panel.
    // m_draftAck* is the keep-local acknowledgement of the server copy: while
    // the server copy equals it the notice stays dismissed.
    QString m_draftBaseUuid, m_draftBaseSubject, m_draftBaseBody;
    // exordy finding 4818903853: when the last save carried html, the html
    // part - not the stale plain-text baseline - is what the server copy is
    // compared against, and what an adopt adopts back.
    QString m_draftBaseHtml;
    bool m_draftBaseCarriesHtml = false;
    QString m_draftAckSubject, m_draftAckBody, m_draftAckHtml;
    bool m_draftAckValid = false;
    QVariantMap m_draftConflict;
    // #1255: compose attachment slots (design doc NATIVE_DESKTOP_MAIL_COMPOSE_ATTACHMENTS.md).
    // `transfer` fences a late upload reply against a removed or re-armed slot.
    struct ComposeSlot
    {
        int id = 0;
        QString name;
        qint64 size = 0;
        QString type;
        QString path;
        QString state; // uploading | ready | error
        QString urn;
        bool retryable = false;
        quint64 transfer = 0;
    };
    QVector<ComposeSlot> m_composeSlots;
    int m_composeSlotId = 0;
    quint64 m_composeTransfer = 0;
    std::function<void()> m_composeUploadProbeGapForTest; // set via setComposeUploadProbeGapForTest
    void startComposeUpload(int slotId);
    QString m_actionError;
    quint64 m_ownerGeneration = 0;

    FileClient *m_inlineFiles = nullptr;
    MailRemoteImages *m_remoteImages = nullptr;
    int m_remoteImageStarts = 0; // #1603 test seam counter
    QString m_inlineMessage;
    // #1383 round 4: snapshot of the selected message's html body that the
    // current inline/remote image state was built for; a changed body under
    // the same uuid is a divergence, not an inline-map-only refresh.
    QString m_inlineBodyHtml;
    QVariantMap m_inlineReferences;
    QVariantMap m_inlineImageData;
    QStringList m_inlinePending;
    qsizetype m_inlineBytes = 0;
    quint64 m_inlineRevision = 0;
    quint64 m_inlineTransfer = 0;

    ApiClient *m_api;
    QString m_project;
    // #1244: true when the account owning the selected folder carries a
    // system folder of the given kind (same account scope as moveTargets).
    bool currentAccountFolderKindPresent(const QString &kind) const;

    QVariantList m_folders;
    QVariantList m_messages;
    QString m_folderId = QStringLiteral("inbox");
    QString m_state = QStringLiteral("idle");
    QString m_selectedMessage;
    // Replies older than the newest selection/refresh are dropped, never
    // allowed to overwrite fresh state.
    quint64 m_requestToken = 0;
    // Sample mode is decided ONLY by the folders response (exordy finding
    // 4712650373): the sample mailbox may surface just when the folders
    // endpoint itself was missing. If folders came from the server, a 404 on
    // the messages endpoint stays an error - never sample rows mixed under
    // server-provided folders.
    bool m_sampleMode = false;
    bool m_sampleMessages = false;
};

} // namespace workspace
