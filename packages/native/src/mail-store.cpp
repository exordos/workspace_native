#include "mail-store.h"
#include "native-cache-service.h"
#include "domain.h"
#include "file-client.h"
#include "mail-remote-images.h"
#include "workspace-reference.h"

#include <algorithm>
#include <utility>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QMimeDatabase>
#include <QNetworkReply>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <limits>
#include <QJsonObject>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTextDocument>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#elif defined(Q_OS_WIN)
// #1470: the MSVC CRT provides the descriptor equivalents under _ names.
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <sys/types.h>
#endif
#include <cerrno>
#include <cstddef>

namespace workspace {

namespace {

// Sample mailbox compiled into the client for the pre-#852 phase: a
// deployment that does not serve /mail/* yet marks both endpoints as
// absent, and the Mail section must show the promised folders instead of
// a dead error screen (exordy finding 4712325987). Mirrors the window-test
// fixtures so both paths render the same contract.

// #995: deployments mark "the mail feature is not deployed here" in two
// ways - 404 for an unknown path, and 501 (Not Implemented), which is what
// the live deployment answers for /mail/* today. Both arm the sample
// mailbox; every other status (401, 500, ...) stays an honest error.
bool mailEndpointsAbsent(int status)
{
    return status == 404 || status == 501;
}

QVariantList sampleFolders()
{
    return {QVariantMap{{QStringLiteral("id"), QStringLiteral("inbox")},
                        {QStringLiteral("title"), QStringLiteral("Inbox")},
                        {QStringLiteral("unread"), 12}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("sent")},
                        {QStringLiteral("title"), QStringLiteral("Sent")},
                        {QStringLiteral("unread"), 0}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("drafts")},
                        {QStringLiteral("title"), QStringLiteral("Drafts")},
                        {QStringLiteral("unread"), 3}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("archive")},
                        {QStringLiteral("title"), QStringLiteral("Archive")},
                        {QStringLiteral("unread"), 0}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("spam")},
                        {QStringLiteral("title"), QStringLiteral("Spam")},
                        {QStringLiteral("unread"), 1}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("trash")},
                        {QStringLiteral("title"), QStringLiteral("Trash")},
                        {QStringLiteral("unread"), 0}}};
}

// #1239: reference formatDateJoined (shared/lib/datetime.lib.ts:114-122,
// "joined" style = {year numeric, month short, day numeric} - no weekday).
// Qt has no CLDR "medium" date format, so the localized long pattern is
// edited: the weekday token (and the separator it brought) is dropped and
// the long month token becomes the short one. That keeps the per-locale
// word order and punctuation ("Dec 4, 2026" en, "4 дек. 2026 г." ru).
QString formatDateJoined(const QDateTime &local)
{
    if (!local.isValid())
        return {};
    const auto locale = QLocale();
    auto pattern = locale.dateFormat(QLocale::LongFormat);
    pattern.remove(QRegularExpression(QStringLiteral("[ ,]*dddd[, ]*")));
    pattern.replace(QStringLiteral("MMMM"), QStringLiteral("MMM"));
    if (!pattern.contains(QLatin1Char('M')))
        return locale.toString(local.date(), QLocale::ShortFormat);
    return locale.toString(local.date(), pattern);
}

QVariantMap sampleMessage(const char *uuid, const char *sender, const char *subject,
                          const char *snippet, const char *time, bool unread, const char *body)
{
    const QStringList recipients{QStringLiteral("team@example.test")};
    return {{QStringLiteral("uuid"), QString::fromUtf8(uuid)},
            {QStringLiteral("sender"), QString::fromUtf8(sender)},
            {QStringLiteral("subject"), QString::fromUtf8(subject)},
            {QStringLiteral("snippet"), QString::fromUtf8(snippet)},
            {QStringLiteral("time"), QString::fromUtf8(time)},
            {QStringLiteral("recipients"), recipients},
            {QStringLiteral("recipientsJoined"), QLocale().createSeparatedList(recipients)},
            {QStringLiteral("body"), QString::fromUtf8(body)},
            {QStringLiteral("unread"), unread}};
}

QVariantList sampleMessages(const QString &folder)
{
    if (folder == QStringLiteral("inbox"))
        return {sampleMessage("mail-inbox-1", "Build Bot",
                              "Release 0.5.0 checks passed",
                              "All pipelines are green and artifacts are ready.",
                              "10:24", true, "Hello team,\n\nCI has completed successfully for all targets."),
                sampleMessage("mail-inbox-2", "Product Team",
                              "Demo agenda for Friday",
                              "Please review talking points before 15:00.",
                              "09:02", true, "Please review the talking points before our Friday demo."),
                sampleMessage("mail-inbox-3", "Design",
                              "Light theme polish proposal",
                              "Attached updated spacing and color recommendations.",
                              "Mon", true, "Here are the proposed spacing and color updates for the light theme.")};
    if (folder == QStringLiteral("sent"))
        return {sampleMessage("mail-sent-1", "me", "Re: demo slot",
                              "Works for me.", "Tue", false, "The proposed demo slot works for me.")};
    return {};
}

QVariantMap workspaceMessage(const QJsonObject &object)
{
    QStringList text;
    QStringList html;
    // Review round on 2f382462 (finding 3): the reader's fallback notices
    // must key on whether an ACTUAL text part existed (reference
    // imageFallback checks the plain part, mail-reader.ui.tsx:174), and the
    // html-derived body below erases that fact. A blank text part counts as
    // absent: it carries no plain-text content either.
    bool hasTextPart = false;
    for (const auto &entry : object.value("payload").toObject().value("parts").toArray()) {
        const auto part = entry.toObject();
        const auto kind = part.value("kind").toString();
        if (kind == QStringLiteral("text")) {
            const auto content = part.value("content").toString();
            // Review round on 798b6007 (still-open finding): a blank text
            // part counts as absent for BOTH facts - it must not flip
            // hasTextPart and it must not block the html-derived fallback
            // below either, or a whitespace-only text part keeps the plain
            // body empty while the html part carries the message's text.
            if (!content.trimmed().isEmpty()) {
                hasTextPart = true;
                text.append(content);
            }
        } else if (kind == QStringLiteral("html")) {
            const auto body = part.value("content").toString();
            if (!body.trimmed().isEmpty())
                html.append(body);
        }
    }
    if (text.isEmpty() && !html.isEmpty()) {
        QTextDocument document;
        document.setResourceProvider([](const QUrl &) { return QVariant{}; });
        document.setHtml(html.join(QStringLiteral("<br>")));
        text.append(document.toPlainText());
    }
    const auto body = text.join(QLatin1Char('\n'));
    const auto sentStamp = object.value("sent_at").toString();
    auto stamp = sentStamp;
    if (stamp.isEmpty())
        stamp = object.value("created_at").toString();
    const auto local = QDateTime::fromString(stamp, Qt::ISODateWithMs).toLocalTime();
    const auto locale = QLocale();
    const auto date = local.isValid() ? locale.toString(local, QLocale::ShortFormat) : QString();
    const auto time = local.isValid() ? locale.toString(local.time(), QLocale::ShortFormat) : QString();
    const auto recipients = object.value("to_addresses").toVariant().toStringList();
    // #1241: the reader renders one card per attachment, so the DTO carries the
    // urn's whole payload. The reference passes every urn through
    // parseWorkspaceMessageFileHref, which accepts image|video|file and reads
    // the name/content_type/size query parameters
    // (workspace-message-file-reference.lib.ts:66-110, mail-reader-props.hook.ts:83-97).
    // The reference fallback label "Attachment <n>" numbers the urn by its
    // position in the array (flatMap index), unparseable urns included, so the
    // fallback number travels on the row and the label stays in the QML catalog.
    QVariantList attachments;
    QSet<QString> attachmentFileUrns;
    const auto urns = object.value("attachment_urns").toArray();
    for (qsizetype urnIndex = 0; urnIndex < urns.size(); ++urnIndex) {
        const auto reference = parseWorkspaceReference(urns.at(urnIndex).toString());
        if (!reference
            || (reference->kind != WorkspaceReferenceKind::File
                && reference->kind != WorkspaceReferenceKind::Image
                && reference->kind != WorkspaceReferenceKind::Video))
            continue;
        QVariantMap row{{QStringLiteral("urn"), urns.at(urnIndex).toString().trimmed()},
                        {QStringLiteral("fileUuid"), reference->id},
                        {QStringLiteral("fileName"), reference->label},
                        {QStringLiteral("contentType"), reference->contentType},
                        {QStringLiteral("fallbackNumber"), int(urnIndex) + 1}};
        row.insert(QStringLiteral("sizeBytes"), reference->sizeBytes
            ? QVariant(qulonglong(*reference->sizeBytes)) : QVariant());
        row.insert(QStringLiteral("displaySize"), reference->sizeBytes
            ? QLocale().formattedDataSize(*reference->sizeBytes) : QString());
        attachments.append(row);
        if (reference->kind == WorkspaceReferenceKind::File)
            attachmentFileUrns.insert(QStringLiteral("urn:file:") + reference->id);
    }
    QVariantMap inlineImages;
    const auto related = object.value("payload").toObject().value("inline_images").toObject();
    for (auto it = related.constBegin(); it != related.constEnd(); ++it) {
        const auto urn = it.value().toString();
        if (it.key().size() <= 255 && !it.key().isEmpty() && attachmentFileUrns.contains(urn))
            inlineImages.insert(it.key(), urn);
    }
    return {{"uuid", object.value("uuid").toString()},
            {"sender", object.value("from_address").toString()},
            {"recipients", recipients},
            // #1242: the reference reply-all builder folds cc_addresses into
            // the response recipients and gates the replyAll button on them
            // (mail-draft-response.lib.ts:13-26 @ad280b0).
            {"cc", object.value("cc_addresses").toVariant().toStringList()},
            // #1361: a draft's bcc_addresses ride the same DTO so the
            // compose session can reseed them on reopen (the wire always
            // carried them; the compose seed just never consumed them).
            {"bcc", object.value("bcc_addresses").toVariant().toStringList()},
            // #1239: the reference reader formats the recipient list with
            // Intl.ListFormat (mail-reader.ui.tsx:164-166) - Qt's equivalent
            // is QLocale::createSeparatedList, precomputed on the DTO.
            {"recipientsJoined", QLocale().createSeparatedList(recipients)},
            // #1239: joinedDate + hasSentAt drive the reference date cell:
            // formatDateJoined(sentAt ?? createdAt) and the recordedAt
            // variant when sent_at was absent (mail-reader.ui.tsx:161-163,207).
            {"joinedDate", formatDateJoined(local)},
            {"hasSentAt", !sentStamp.isEmpty()},
            {"subject", object.value("subject").toString()},
            {"date", date}, {"time", time}, {"sentAt", local}, {"body", body},
            {"hasTextPart", hasTextPart},
            // Keep the text alternative for list previews and fallback, but
            // also preserve the original HTML for the isolated reader.
            {"bodyHtml", html.join(QStringLiteral("<br>"))},
            {"inlineImages", inlineImages},
            {"snippet", body.left(250).simplified()},
            // #1037: the backend drops attachments for imports over 16 MiB and
            // marks the DTO read-only; an absent field means false.
            {"attachments", attachments},
            {"attachmentsNotLoaded", object.value("attachments_not_loaded").toBool()},
            {"unread", !object.value("read").toBool()},
            {"starred", object.value("starred").toBool()}, {"account", object.value("external_account_uuid").toString()},
            // #1246: the reference row badge renders `threadCount > 1`
            // (mail-message-row.ui.tsx:41,88-96 @ad280b0) but the shipping
            // wire DTO never carries the field (only fixtures set it), so an
            // absent thread_count parses to 0 and the badge stays hidden -
            // the contract is ported and ready for a future server field.
            {"threadCount", object.value("thread_count").toInt()},
            {"queued", object.value("delivery_status").toString() == QStringLiteral("queued")},
            // #1047: the drafts collection answers delivery_status=draft; the
            // reader turns such rows into edit/delete targets.
            {"draft", object.value("delivery_status").toString() == QStringLiteral("draft")}};
}

} // namespace

MailStore::MailStore(ApiClient *api, QObject *parent)
    : QObject(parent), m_api(api)
{
    // #1241: reader attachment downloads ride the same authenticated
    // file transport as chat media (metadata + download, memory-capped).
    m_files = std::make_unique<FileClient>(api);
    connect(api, &ApiClient::sessionChanged, this, [this](quint64, bool sameOwnerRenewal) {
        if (!sameOwnerRenewal)
            reset();
    });
    connect(this, &MailStore::mailChanged, this, &MailStore::updateInlineImageSelection);
}

void MailStore::retireInlineImages(bool alsoRemoteImages)
{
    ++m_inlineRevision;
    const auto transfer = m_inlineTransfer;
    m_inlineTransfer = 0;
    m_inlineMessage.clear();
    m_inlineBodyHtml.clear();
    m_inlineReferences.clear();
    m_inlinePending.clear();
    m_inlineBytes = 0;
    if (alsoRemoteImages && m_remoteImages)
        m_remoteImages->retire();
    if (transfer && m_inlineFiles)
        m_inlineFiles->cancel(transfer);
    if (!m_inlineImageData.isEmpty()) {
        m_inlineImageData.clear();
        emit inlineImageDataChanged();
    }
}

QVariantMap MailStore::remoteImageData() const
{
    return m_remoteImages ? m_remoteImages->images() : QVariantMap{};
}

void MailStore::loadRemoteImages(const QString &messageUuid, const QStringList &urls)
{
    if (messageUuid != m_selectedMessage || selectedWorkspaceMessage().value("bodyHtml").toString().isEmpty())
        return;
    if (!m_remoteImages) {
        m_remoteImages = new MailRemoteImages(this);
        connect(m_remoteImages, &MailRemoteImages::changed, this, &MailStore::remoteImageDataChanged);
    }
    ++m_remoteImageStarts;
    m_remoteImages->start(urls);
}

void MailStore::preloadRemoteImagesForTest(const QString &messageUuid, const QVariantMap &images)
{
    if (messageUuid != m_selectedMessage || selectedWorkspaceMessage().value("bodyHtml").toString().isEmpty())
        return;
    if (!m_remoteImages) {
        m_remoteImages = new MailRemoteImages(this);
        connect(m_remoteImages, &MailRemoteImages::changed, this, &MailStore::remoteImageDataChanged);
    }
    m_remoteImages->preloadForTest(images);
}

void MailStore::updateInlineImageSelection()
{
    const auto row = selectedWorkspaceMessage();
    const auto bodyHtml = row.value("bodyHtml").toString();
    const auto references = bodyHtml.size() <= 160 * 1024
        ? row.value("inlineImages").toMap() : QVariantMap{};
    const bool sameBody = m_inlineMessage == m_selectedMessage
        && m_inlineBodyHtml == bodyHtml;
    if (sameBody && m_inlineReferences == references)
        return;

    // A selection change retires both image sets; an inline-map-only change
    // on the same message keeps the loaded remote rasters (#1383 round 3).
    // A changed html body under the same uuid does NOT: the reader resets
    // its external-image consent when the markup swaps, so rasters fetched
    // under the old consent - and any fetch still in flight - retire with
    // it (#1383 round 4).
    retireInlineImages(!sameBody);
    m_inlineMessage = m_selectedMessage;
    m_inlineBodyHtml = bodyHtml;
    m_inlineReferences = references;
    m_inlinePending = references.keys().mid(0, 12);
    fetchNextInlineImage(m_inlineRevision);
}

void MailStore::fetchNextInlineImage(quint64 revision)
{
    if (revision != m_inlineRevision || m_inlinePending.isEmpty())
        return;
    if (!m_inlineFiles) {
        FileTransferLimits limits;
        limits.memoryDownloadBytes = 2 * 1024 * 1024;
        limits.metadataBytes = 64 * 1024;
        limits.timeoutMs = 12'000;
        m_inlineFiles = new FileClient(m_api, this, limits);
    }

    const QString cid = m_inlinePending.takeFirst();
    const auto reference = parseWorkspaceReference(m_inlineReferences.value(cid).toString());
    if (!reference || reference->kind != WorkspaceReferenceKind::File) {
        fetchNextInlineImage(revision);
        return;
    }
    const QPointer<MailStore> self(this);
    m_inlineTransfer = m_inlineFiles->downloadBytes(reference->id, [self, cid, revision](const FileResult &result) {
        if (!self || revision != self->m_inlineRevision)
            return;
        self->m_inlineTransfer = 0;
        const auto size = result.bytes.size();
        if (result.ok() && size > 0 && size <= 2 * 1024 * 1024
            && self->m_inlineBytes + size <= 8 * 1024 * 1024) {
            const auto image = mailRasterDataUrl(result.bytes);
            if (!image.isEmpty()) {
                self->m_inlineBytes += size;
                self->m_inlineImageData.insert(cid, image);
                emit self->inlineImageDataChanged();
            }
        }
        // Handle synchronous transfer failures without recursing into the
        // outstanding operation assignment above.
        if (self)
            QMetaObject::invokeMethod(self, [self, revision] {
                if (self)
                    self->fetchNextInlineImage(revision);
            }, Qt::QueuedConnection);
    });
}

MailStore::~MailStore() = default;

void MailStore::setMailAttachmentSavePathForTest(const QString &path)
{
    m_mailAttachmentSavePath.clear();
    const QFileInfo info(path);
    m_mailAttachmentDownloadDir = !path.isEmpty() && info.isDir()
        ? info.absoluteFilePath()
        : QString();
}

void MailStore::cancelAttachmentTransfers()
{
    // Clear the ledger BEFORE cancelling: FileClient::cancel settles the
    // completion synchronously on this path, and the completion drops any
    // verdict whose (message, file) pair has left the map.
    QVector<quint64> ids;
    for (const auto &transfers : std::as_const(m_attachmentTransfers))
        ids.append(transfers.values());
    m_attachmentTransfers.clear();
    for (const auto id : std::as_const(ids))
        m_files->cancel(id);
}

QStringList MailStore::unavailableAttachmentUuids(const QString &messageUuid) const
{
    auto list = QStringList(m_unavailableAttachments.value(messageUuid).cbegin(),
                            m_unavailableAttachments.value(messageUuid).cend());
    list.sort();
    return list;
}

// RFC 6266 names arrive from the server and must never escape the download
// directory: keep the basename, blank separators/control characters, and
// reject the pure dot names.
static QString sanitisedDownloadName(const QString &candidate)
{
    QString name = candidate;
    name.replace(QChar(u'\\'), QChar(u'/'));
    name = name.section(QChar(u'/'), -1).trimmed();
    for (auto &ch : name) {
        const auto unicode = ch.unicode();
        if (unicode < 0x20 || ch == QChar(u'"') || ch == QChar(u'<') || ch == QChar(u'>')
            || ch == QChar(u'|'))
            ch = QChar(u'_');
    }
    if (name == QLatin1String(".") || name == QLatin1String(".."))
        return {};
    return name.left(140);
}

void MailStore::downloadAttachment(const QString &messageUuid, const QVariantMap &attachment)
{
    const QString fileUuid = attachment.value(QStringLiteral("fileUuid")).toString().toLower();
    if (messageUuid.isEmpty() || fileUuid.isEmpty()
        || m_unavailableAttachments.value(messageUuid).contains(fileUuid)
        || m_attachmentTransfers.value(messageUuid).contains(fileUuid))
        return;
    const QString urnName = attachment.value(QStringLiteral("fileName")).toString();
    const QString fallbackName = tr("Attachment %1")
        .arg(attachment.value(QStringLiteral("fallbackNumber"), 1).toInt());
    QPointer<MailStore> guard(this);
    const quint64 id = m_files->downloadBytes(fileUuid,
        [guard, messageUuid, fileUuid, urnName, fallbackName](const FileResult &result) {
        if (!guard)
            return;
        const auto messageIt = guard->m_attachmentTransfers.constFind(messageUuid);
        if (messageIt == guard->m_attachmentTransfers.constEnd())
            return; // cancelled by a message change or a retired session
        const auto transferIt = messageIt->constFind(fileUuid);
        if (transferIt == messageIt->constEnd())
            return;
        guard->m_attachmentTransfers[messageUuid].remove(fileUuid);
        if (guard->m_attachmentTransfers[messageUuid].isEmpty())
            guard->m_attachmentTransfers.remove(messageUuid);
        if (!result.ok()) {
            // Reference: 403/404 union the file into the message's
            // unavailable set (card flips to the error variant); every
            // other failure only shows the retry toast and keeps the card.
            if (result.status == 403 || result.status == 404) {
                guard->m_unavailableAttachments[messageUuid].insert(fileUuid);
                emit guard->attachmentStatesChanged();
                emit guard->attachmentDownloadFinished(messageUuid, false, 1);
            } else {
                emit guard->attachmentDownloadFinished(messageUuid, false, 2);
            }
            return;
        }
        const QStringList candidates{result.dispositionName, result.metadata.name,
                                     urnName, fallbackName};
        QString name;
        for (const auto &candidate : candidates) {
            name = sanitisedDownloadName(candidate);
            if (!name.isEmpty())
                break;
        }
        if (name.isEmpty()) {
            emit guard->attachmentDownloadFinished(messageUuid, false, 2);
            return;
        }
        // The reference hands the blob to the browser download manager, i.e.
        // the default download directory with the browser's collision
        // renaming (name (1).ext) and no dialog. The test seam may redirect
        // the directory (QStandardPaths caches special locations per process,
        // so an env override set inside a test case would not take effect).
        QString directory = guard->m_mailAttachmentDownloadDir;
        if (directory.isEmpty())
            directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (directory.isEmpty())
            directory = QDir::homePath() + QLatin1String("/Downloads");
        QDir dir(directory);
        if (!dir.mkpath(QStringLiteral("."))) {
            emit guard->attachmentDownloadFinished(messageUuid, false, 2);
            return;
        }
        QString candidate = name;
        const QFileInfo parts(name);
        for (int suffix = 1; QFileInfo::exists(dir.filePath(candidate)); ++suffix) {
            QString numbered = parts.completeBaseName()
                + QStringLiteral(" (%1)").arg(suffix);
            if (!parts.suffix().isEmpty())
                numbered += QLatin1Char('.') + parts.suffix();
            candidate = numbered;
            if (suffix > 999)
                break;
        }
        const QString destination = dir.filePath(candidate);
        QFile file(destination);
        if (!file.open(QIODevice::WriteOnly) || file.write(result.bytes) != result.bytes.size()) {
            file.close();
            QFile::remove(destination);
            emit guard->attachmentDownloadFinished(messageUuid, false, 2);
            return;
        }
        file.close();
        guard->m_mailAttachmentSavePath = destination;
        emit guard->attachmentDownloadFinished(messageUuid, true, 0);
    });
    m_attachmentTransfers[messageUuid].insert(fileUuid, id);
}

void MailStore::setProject(const QString &project)
{
    if (m_project == project)
        return;
    m_project = project;
    if (m_state != QStringLiteral("idle"))
        reset();
}

void MailStore::reset()
{
    ++m_ownerGeneration;
    // #1241: attachment transfers and the unavailable ledger belong to the
    // retired session's mailbox, exactly like the folder snapshots.
    cancelAttachmentTransfers();
    m_unavailableAttachments.clear();
    // #1256: the dormant outgoing ledger belongs to the retired session too.
    m_outgoing.clear();
    m_mailAttachmentSavePath.clear();
    retireInlineImages();
    m_actionBusy = false;
    m_folderPending = false;  // #1225: retired sessions keep no mutation state
    m_folderError.clear();
    m_draftBusy = false;
    m_draftCreateRequest = {};
    m_draftCreateOutcome = DraftCreateOutcome::None;
    m_submissionBinding.reset();
    m_submissionBusy = false;
    ++m_submissionToken;
    m_actionError.clear();
    emit ownerRetired();
    // #1058: snapshots belong to the retiring session's mailbox; a different
    // account or project must never paint another mailbox's rows.
    m_folderSnapshots.clear();
    m_pageCache.clear();
    m_pageCacheOrder.clear();
    m_pageCursors = {QByteArray{}};
    m_pageNext.clear();
    m_pageError.clear();
    m_pagePending = m_scopedPage = m_folderPagingUnsupported = m_skipPageCache = m_folderSearch = false;
    m_pageIndex = 0;
    m_pageWasAppended = false; // #1399: the flag belongs to the retired cursors
    m_refreshStaleFolders.clear(); // #1113: verdicts belong to the session too
    if (m_state == QStringLiteral("idle"))
        return;
    ++m_requestToken;
    m_folders.clear();
    m_workspaceMailbox = false;
    m_messages.clear();
    m_folderId = QStringLiteral("inbox");
    m_selectedMessage.clear();
    m_sampleMode = false;
    m_sampleMessages = false;
    m_listTruncated = false;
    m_draftsUnavailable = false;
    m_state = QStringLiteral("idle");
    emit mailChanged();
}

void MailStore::refresh()
{
    const quint64 token = ++m_requestToken;
    const bool keepVisible = m_workspaceMailbox && m_scopedPage
        && m_state == QStringLiteral("ready") && !m_skipPageCache && !m_actionBusy;
    m_pagePending = false;
    if (!m_workspaceMailbox)
        m_selectedMessage.clear();
    if (m_scopedPage && !m_pageError.isEmpty()) {
        m_pageIndex = 0;
        m_pageWasAppended = false; // #1399: retire the flag with the cursors
        m_pageCursors = {QByteArray{}};
        m_pageNext.clear();
    }
    m_listTruncated = false;
    // #1055 exordy finding 4737126270: retry IS this refresh - on the drafts
    // folder the outage verdict must survive until the new traversal answers,
    // otherwise the message pass publishes ready while the drafts request is
    // still in flight and the folder claims to be complete mid-retry.
    if (!isDraftsFolder(m_folderId))
        m_draftsUnavailable = false;
    if (!keepVisible)
        m_state = QStringLiteral("loading");
    emit mailChanged();
    if (token == m_requestToken)
        loadWorkspacePage(true, token, {}, {}, {}, keepVisible);
}

void MailStore::captureFolderSnapshot()
{
    if (!m_workspaceMailbox || m_folderId.isEmpty())
        return;
    m_folderSnapshots.insert(m_folderId, FolderSnapshot{m_messages, m_listTruncated});
}

void MailStore::loadWorkspacePage(bool folders, quint64 token, QJsonArray rows,
                                  QSet<QByteArray> markers, const QByteArray &marker,
                                  bool revalidate, bool traversalTruncated, const QString &scopedSearchFolder)
{
    // Catalog traversal and compatibility/search path. Ordinary folder opens
    // use loadFolderPage below; old servers can still return unfiltered pages.
    const QString path = folders
        ? QStringLiteral("/api/workspace/v1/mail/folders/")
        : QStringLiteral("/api/workspace/v1/mail/messages/");
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("page_limit"), QStringLiteral("100"));
    if (!scopedSearchFolder.isEmpty())
        query.addQueryItem(QStringLiteral("folder_uuid"), scopedSearchFolder);
    if (!marker.isEmpty())
        query.addQueryItem(QStringLiteral("page_marker"), QString::fromUtf8(marker));

    QPointer<MailStore> self(this);
    m_api->request("GET", path, {}, query, [self, folders, token, revalidate, traversalTruncated, scopedSearchFolder,
                   rows = std::move(rows), markers = std::move(markers),
                   marker](const ApiResult &result) mutable {
        if (!self || self->m_requestToken != token)
            return;
        // exordy finding 4730271525 (re-aimed by #1021): deployments without
        // the mail collections answer 404/501 on the workspace folders
        // route - the same "absent" marker the preview adapter already
        // honours, so both statuses hand over to the preview fallback.
        if (folders && marker.isEmpty() && mailEndpointsAbsent(result.status)) {
            if (self->m_workspaceMailbox || self->m_folderId.isEmpty())
                self->m_folderId = QStringLiteral("inbox");
            self->m_workspaceMailbox = false;
            self->m_selectedMessage.clear();
            self->loadPreviewFolders(token);
            return;
        }
        if (!scopedSearchFolder.isEmpty() && marker.isEmpty()
            && (result.status == 400 || result.status == 422)) {
            self->m_folderPagingUnsupported = true;
            self->m_folderSearch = false;
            self->loadWorkspacePage(false, token, {}, {}, {}, revalidate);
            return;
        }
        if (!result.ok() || !result.data.isArray()
            || (!result.nextMarker.isEmpty() && markers.contains(result.nextMarker))) {
            // #1058: a revalidation runs behind a folder that is already
            // painted from its snapshot - its failure must leave the known
            // rows on screen instead of blanking them into an error state.
            // A first load (no snapshot served) keeps the error + retry path.
            if (revalidate && result.status != 401 && result.status != 403) {
                // #1113: silence here let the folder keep claiming a
                // verified-complete view through the outage. Publish the
                // folder-scoped stale verdict (notice + Retry in
                // NativeMailPage); the next completing traversal clears it.
                if (result.status != 401 && result.status != 403
                    && !self->m_refreshStaleFolders.contains(self->m_folderId)) {
                    self->m_refreshStaleFolders.insert(self->m_folderId);
                    emit self->mailChanged();
                }
                return;
            }
            self->m_messages.clear();
            self->m_sampleMessages = false;
            self->m_listTruncated = false;
            if (folders) {
                self->m_folders.clear();
                self->m_sampleMode = false;
            }
            self->m_state = QStringLiteral("error");
            emit self->mailChanged();
            return;
        }
        for (const auto &row : result.data.toArray())
            rows.append(row);
        if (!result.nextMarker.isEmpty()) {
            markers.insert(result.nextMarker);
            // #1036: once the page budget is spent, keep the rows fetched so
            // far and show them with the partial-list notice instead of
            // failing the whole mailbox. The stop covers the message list
            // only: a capped folder traversal must never present an
            // incomplete folder set as complete, so folders keep the
            // hard-error verdict (exordy finding on #1042). The marker-cycle
            // corruption guard above still errors out.
            if (markers.size() >= self->m_pageCap && !folders) {
                // exordy finding 4736247200: this walk is partial - record it
                // on the traversal and publish the verdict when it completes
                // (see below), so a cached partial notice can never outlive a
                // complete revalidation of the same folder.
                traversalTruncated = true;
            } else if (markers.size() >= self->m_pageCap) {
                self->m_messages.clear();
                self->m_sampleMessages = false;
                self->m_listTruncated = false;
                self->m_folders.clear();
                self->m_sampleMode = false;
                self->m_state = QStringLiteral("error");
                emit self->mailChanged();
                return;
            } else {
                self->loadWorkspacePage(folders, token, std::move(rows), std::move(markers),
                                        result.nextMarker, revalidate, traversalTruncated, scopedSearchFolder);
                return;
            }
        }

        QVariantList items;
        QString preferred;
        const auto selectedFolder = std::find_if(self->m_folders.cbegin(), self->m_folders.cend(),
            [self](const QVariant &row) { return row.toMap().value("id") == self->m_folderId; });
        const auto selectedAccount = selectedFolder != self->m_folders.cend()
            ? selectedFolder->toMap().value("account").toString() : QString();
        QSet<QString> seen;
        for (const auto &value : rows) {
            const auto object = value.toObject();
            const auto id = object.value("uuid").toString();
            const auto externalAccount = object.value("external_account_uuid");
            const auto account = externalAccount.toString();
            if (self->m_project.isEmpty() || object.value("project_id").toString() != self->m_project
                || !isUuid(id) || seen.contains(id))
                continue;
            // Workspace's JSON packer omits null fields, so a local row may
            // carry an explicit null or omit its external account.
            if (!externalAccount.isNull() && !externalAccount.isUndefined() && !isUuid(account))
                continue;
            if (!folders && (selectedFolder == self->m_folders.cend()
                || object.value("folder_uuid").toString() != self->m_folderId || account != selectedAccount))
                continue;
            seen.insert(id);
            if (folders) {
                if (object.value(QStringLiteral("kind")).toString() == QStringLiteral("inbox") && preferred.isEmpty())
                    preferred = id;
                items.append(QVariantMap{{"id", id}, {"title", object.value("name").toString()},
                                         {"unread", object.value("unread_count").toInt()},
                                         {"kind", object.value("kind").toString()},
                                         {"account", account}});
            } else {
                // #1047 exordy finding 4733892318: message-side draft rows
                // (IMAP-synced) get the same raw-payload cache as collection
                // rows, so an edit never silently drops their html parts.
                if (object.value(QStringLiteral("delivery_status")).toString()
                        == QStringLiteral("draft")) {
                    self->m_draftPayloads.insert(id,
                        object.value(QStringLiteral("payload")).toObject());
                    // #1258: the server copy of the composer's saved draft
                    // diverged behind the composer's back - surface the panel
                    // until the user resolves it or the copy converges again.
                    self->observeDraftConflictRow(object);
                }
                items.append(workspaceMessage(object));
            }
        }
        self->m_workspaceMailbox = true;
        self->m_sampleMode = false;
        self->m_sampleMessages = false;
        bool draftsFolder = false;
        if (folders) {
            self->m_folders = items;
            const bool sameFolder = seen.contains(self->m_folderId);
            if (!sameFolder) {
                self->m_selectedMessage.clear();
                self->m_pageIndex = 0;
                self->m_pageWasAppended = false; // #1399: retire with cursors
                self->m_pageCursors = {QByteArray{}};
                self->m_pageNext.clear();
                self->m_pageError.clear();
                self->m_scopedPage = self->m_pagePending = self->m_folderSearch = false;
                self->m_folderId = !preferred.isEmpty() ? preferred
                    : items.isEmpty() ? QString() : items.first().toMap().value("id").toString();
            }
            // exordy finding 4737474183: the retry keeps the outage verdict
            // because this refresh's drafts traversal settles it - but if the
            // new folder list leaves no selected drafts folder, that
            // traversal never runs and the notice would outlive the folder it
            // describes. With no drafts selection there is nothing left to
            // settle the verdict, so clear it here.
            if (self->m_draftsUnavailable && !self->isDraftsFolder(self->m_folderId))
                self->m_draftsUnavailable = false;
            if (!self->m_folderId.isEmpty()) {
                self->loadMessages(sameFolder, revalidate && sameFolder);
                return;
            }
            self->m_messages.clear();
        } else {
            // #1047 exordy finding 4733892323: on a drafts folder the
            // collection rows land AFTER this response, so validating the
            // selection here would drop a selected collection-only draft
            // that the merge is about to re-add. Defer the check to the
            // merge; every other folder validates immediately as before.
            const auto current = std::find_if(self->m_folders.cbegin(), self->m_folders.cend(),
                [self](const QVariant &row) { return row.toMap().value("id") == self->m_folderId; });
            draftsFolder = current != self->m_folders.cend()
                && current->toMap().value("kind").toString() == QStringLiteral("drafts");
            if (draftsFolder) {
                // #1112: the collection traversal dispatched below is what can
                // add rows to this folder, so the messages-only pass may not
                // publish the folder view at all: an empty messages page would
                // blank a warm snapshot into a false "no messages" claim, or
                // settle a cold visit as ready-empty before the collection has
                // spoken. Hold the view (a warm snapshot stays painted, a cold
                // visit stays loading); the merge callback publishes the
                // combined truth, including a genuinely empty folder.
                self->m_deferSelectionValidation = !self->m_selectedMessage.isEmpty();
                // exordy finding 4736247200: a capped message walk makes the
                // folder partial either way - record it now; the combined
                // verdict is still published when the merge traversal ends.
                if (traversalTruncated)
                    self->m_listTruncated = true;
                // #1047: workspace drafts created through POST /mail/drafts/ do
                // not appear in /mail/messages/ (the deployed server keeps the
                // two collections separate, per test_mail_api.py). The drafts
                // folder view merges the drafts collection so saved rows list
                // without a restart.
                self->loadWorkspaceDrafts(token, self->m_folderId, {}, {}, {},
                                          traversalTruncated, items, !scopedSearchFolder.isEmpty());
                return;
            }
            self->m_messages = items;
            self->m_pageIndex = qMin(self->m_pageIndex, int(qMax<qsizetype>(0, items.size() - 1)) / FolderPageSize);
            self->m_listTruncated = traversalTruncated;
            // #1113: this folder's traversal completed - retire any stale
            // verdict published by an earlier failed revalidation of it.
            self->m_refreshStaleFolders.remove(self->m_folderId);
            if (!self->m_deferSelectionValidation && self->selectedWorkspaceMessage().isEmpty())
                self->m_selectedMessage.clear();
        }
        // exordy finding 4736247192: on the drafts folder the collection rows
        // merge AFTER this pass, so the snapshot must wait for the merge
        // callback (which only runs on success and preserves the previous
        // snapshot on an outage). Every other folder captures here as before.
        if (!folders && !draftsFolder && scopedSearchFolder.isEmpty())
            self->captureFolderSnapshot();
        self->m_state = QStringLiteral("ready");
        emit self->mailChanged();
    });
}

void MailStore::loadPreviewFolders(quint64 token)
{
    QPointer<MailStore> self(this);
    m_api->request("GET",
                   QStringLiteral("/api/workspace/v1/messenger/mail/folders"),
                   QJsonValue(), QUrlQuery(),
                   [self, token](const ApiResult &result) {
        if (!self || token != self->m_requestToken)
            return;
        if (mailEndpointsAbsent(result.status)) {
            // The endpoints do not ship with the server yet (#852 owns live
            // integration; #995: 404 or 501 both mark this): show the sample
            // mailbox compiled into the client instead of a dead error
            // screen the retry could never clear.
            // This is also what arms sample mode for message loads.
            self->m_sampleMode = true;
            self->m_folders = sampleFolders();
            self->loadMessages();
            return;
        }
        if (result.status != 200 || !result.data.isObject()) {
            self->m_state = QStringLiteral("error");
            emit self->mailChanged();
            return;
        }
        // Server-provided folders: message loads must never fall back to the
        // sample mailbox under these ids.
        self->m_sampleMode = false;
        QVariantList folders;
        const auto array = result.data.toObject().value(QStringLiteral("folders")).toArray();
        for (const auto &value : array) {
            const auto object = value.toObject();
            folders.append(QVariantMap{
                {QStringLiteral("id"), object.value(QStringLiteral("id")).toString()},
                {QStringLiteral("title"), object.value(QStringLiteral("title")).toString()},
                {QStringLiteral("unread"), object.value(QStringLiteral("unread")).toInt()}});
        }
        self->m_folders = folders;
        self->loadMessages();
    });
}

// #1244: system-folder offers are scoped to the account that owns the
// selected folder - a foreign account's system folders must not arm this
// mailbox's actions (reference mail-action-props.hook.tsx:202-210).
bool MailStore::currentAccountFolderKindPresent(const QString &kind) const
{
    QString account;
    for (const auto &entry : m_folders) {
        const auto row = entry.toMap();
        if (row.value(QStringLiteral("id")) == m_folderId) {
            account = row.value(QStringLiteral("account")).toString();
            break;
        }
    }
    for (const auto &entry : m_folders) {
        const auto row = entry.toMap();
        if (row.value(QStringLiteral("kind")).toString() == kind
            && row.value(QStringLiteral("account")).toString() == account)
            return true;
    }
    return false;
}

QVariantList MailStore::moveTargets() const
{
    QVariantList targets;
    const auto message = selectedWorkspaceMessage();
    if (message.isEmpty())
        return targets;
    for (const auto &folder : m_folders) {
        const auto row = folder.toMap();
        if (row.value("id") != m_folderId && row.value("account") == message.value("account")
            && (row.value("kind") != QStringLiteral("trash") || !message.value("queued").toBool())) {
            // #1244: the reader move dropdown hides trash-kind rows (reference
            // mail-action-props.hook.tsx:132-134 filters destinations on kind),
            // so carry the kind on the row alongside the existing fields.
            targets.append(QVariantMap{{"id", row.value("id")}, {"displayLabel", row.value("title")},
                                       {"kind", row.value("kind")}});
        }
    }
    return targets;
}

QVariantMap MailStore::selectedWorkspaceMessage() const
{
    if (m_workspaceMailbox && isUuid(m_selectedMessage)) {
        for (const auto &entry : m_messages) {
            const auto row = entry.toMap();
            if (row.value("uuid") == m_selectedMessage)
                return row;
        }
    }
    return {};
}

struct MailStore::MessageBatch
{
    QString folder;
    int pageIndex = 0;
    quint64 owner = 0;
    quint64 viewRevision = 0;
    quint64 token = 0;
    QString action;
    QJsonObject body;
    QStringList pending;
    QStringList failed;
    int succeeded = 0;
};

quint64 MailStore::applyMessageBatch(const QString &action, const QStringList &messageUuids,
                                     const QString &targetFolder)
{
    static const QSet<QString> actions{"read", "unread", "star", "unstar", "trash", "restore", "move"};
    if (!m_workspaceMailbox || m_actionBusy || m_pagePending || m_state != QStringLiteral("ready")
        || messageUuids.isEmpty() || messageUuids.size() > FolderPageSize || !actions.contains(action))
        return 0;
    const auto source = std::find_if(m_folders.cbegin(), m_folders.cend(),
        [this](const QVariant &folder) { return folder.toMap().value("id") == m_folderId; });
    if (source == m_folders.cend())
        return 0;
    const auto sourceRow = source->toMap();
    const auto account = sourceRow.value("account");
    const auto kind = sourceRow.value("kind").toString();
    if (kind == QStringLiteral("drafts") || (action == QStringLiteral("restore") && kind != QStringLiteral("trash"))
        || (action == QStringLiteral("trash") && kind == QStringLiteral("trash")))
        return 0;

    QVariantMap destination;
    if (action == QStringLiteral("move")) {
        if (!isUuid(targetFolder) || targetFolder == m_folderId)
            return 0;
        for (const auto &entry : m_folders) {
            const auto row = entry.toMap();
            if (row.value("id") == targetFolder && row.value("account") == account) {
                destination = row;
                break;
            }
        }
        if (destination.isEmpty())
            return 0;
    } else if (!targetFolder.isEmpty()) {
        return 0;
    }
    const bool trashDestination = action == QStringLiteral("trash")
        || destination.value("kind") == QStringLiteral("trash");
    if (action == QStringLiteral("trash") && std::none_of(m_folders.cbegin(), m_folders.cend(),
            [&account](const QVariant &folder) {
                const auto row = folder.toMap();
                return row.value("account") == account && row.value("kind") == QStringLiteral("trash");
            }))
        return 0;

    const auto batch = std::make_shared<MessageBatch>();
    batch->folder = m_folderId;
    batch->pageIndex = m_pageIndex;
    batch->owner = m_ownerGeneration;
    batch->viewRevision = m_requestToken;
    batch->action = action;
    if (!destination.isEmpty())
        batch->body.insert("folder_uuid", targetFolder);
    QSet<QString> seen;
    for (const auto &uuid : messageUuids) {
        if (!isUuid(uuid) || seen.contains(uuid))
            return 0;
        seen.insert(uuid);
        const auto row = std::find_if(m_messages.cbegin(), m_messages.cend(),
            [&uuid](const QVariant &message) { return message.toMap().value("uuid") == uuid; });
        if (row == m_messages.cend() || row->toMap().value("account") != account)
            return 0;
        if (row->toMap().value("draft").toBool() || (trashDestination && row->toMap().value("queued").toBool()))
            batch->failed.append(uuid);
        else
            batch->pending.append(uuid);
    }
    if (batch->pending.isEmpty())
        return 0;
    batch->token = ++m_messageBatchToken;
    m_actionBusy = true;
    m_actionError.clear();
    emit mailChanged();
    // Dispatch asynchronously so QML can store the returned operation token
    // before seeing any transport completion, including an immediate refusal.
    QMetaObject::invokeMethod(this, [this, batch] { runMessageBatch(batch); }, Qt::QueuedConnection);
    return batch->token;
}

void MailStore::runMessageBatch(const std::shared_ptr<MessageBatch> &batch)
{
    if (batch->owner != m_ownerGeneration || batch->token != m_messageBatchToken)
        return;
    const bool samePage = batch->folder == m_folderId && batch->pageIndex == m_pageIndex
        && batch->viewRevision == m_requestToken;
    if (!samePage || m_state != QStringLiteral("ready")) {
        batch->failed.append(batch->pending);
        batch->pending.clear();
    }
    if (batch->pending.isEmpty()) {
        m_actionBusy = false;
        if (batch->succeeded > 0) {
            m_folderSnapshots.clear();
            // The async owner-scoped invalidation is safe even if a different
            // folder is open. Do not reset its active cursor or restart its load.
            if (samePage)
                invalidateFolderPages();
            else {
                m_pageCache.clear();
                m_pageCacheOrder.clear();
                if (m_cache)
                    m_cache->invalidate(m_cache->lease(), NativeCache::Kind::MailPage);
            }
        }
        emit messageBatchFinished(batch->token, batch->failed, batch->succeeded);
        // A signal handler can close/switch the project before this returns.
        if (batch->owner != m_ownerGeneration || batch->token != m_messageBatchToken)
            return;
        if (batch->succeeded > 0 && samePage && m_folderId == batch->folder)
            refresh();
        else
            emit mailChanged();
        return;
    }

    const auto uuid = batch->pending.takeFirst();
    QPointer<MailStore> self(this);
    m_api->request("POST", QStringLiteral("/api/workspace/v1/mail/messages/%1/actions/%2/invoke")
            .arg(uuid, batch->action), batch->body, {}, [self, batch, uuid](const ApiResult &reply) {
        if (!self || batch->owner != self->m_ownerGeneration || batch->token != self->m_messageBatchToken)
            return;
        if (reply.ok()) {
            ++batch->succeeded;
        } else {
            batch->failed.append(uuid);
            // Do not continue hammering a disconnected server, rate limiter, or
            // expired session. These rows remain explicitly failed, not retried.
            if (reply.transportFailed || reply.status == 0 || reply.status == 401 || reply.status == 429) {
                batch->failed.append(batch->pending);
                batch->pending.clear();
            }
        }
        QMetaObject::invokeMethod(self, [self, batch] {
            if (self)
                self->runMessageBatch(batch);
        }, Qt::QueuedConnection);
    });
}

void MailStore::applyMessageAction(const QString &action, const QString &targetFolder)
{
    const auto selected = selectedWorkspaceMessage();
    if (m_actionBusy || m_state != QStringLiteral("ready") || selected.isEmpty())
        return;
    QJsonObject body;
    if (action == QStringLiteral("move")) {
        const auto targets = moveTargets();
        if (!isUuid(targetFolder) || std::none_of(targets.cbegin(), targets.cend(),
            [&](const QVariant &item) { return item.toMap().value("id") == targetFolder; }))
            return;
        body.insert("folder_uuid", targetFolder);
    } else {
        // #1244: deleteForever joins the set but rides DELETE, not invoke
        // (reference mail-messages.api.ts:122-125 deleteMessage).
        static const QSet<QString> actions{"read", "unread", "star", "unstar", "trash", "restore",
                                           "deleteForever"};
        if (!actions.contains(action) || !targetFolder.isEmpty()
            || (action == QStringLiteral("trash") && selected.value("queued").toBool()))
            return;
    }
    const auto owner = m_ownerGeneration;
    const auto id = m_selectedMessage;
    const bool permanent = action == QStringLiteral("deleteForever");
    // Message actions sit on the same unprefixed mail collection (#1021,
    // mail_api.md: /mail/messages/{uuid}/actions/<name>/invoke).
    const QString path = permanent
        ? QStringLiteral("/api/workspace/v1/mail/messages/%1").arg(id)
        : QStringLiteral("/api/workspace/v1/mail/messages/%1/actions/%2/invoke").arg(id, action);
    m_actionBusy = true;
    m_actionError.clear();
    emit mailChanged();
    if (owner != m_ownerGeneration)
        return;
    QPointer<MailStore> self(this);
    m_api->request(permanent ? QByteArrayLiteral("DELETE") : QByteArrayLiteral("POST"),
                   path, body, {}, [self, owner, id, permanent](const ApiResult &reply) {
        if (!self || owner != self->m_ownerGeneration)
            return;
        self->m_actionBusy = false;
        if (!reply.ok()) {
            if (self->m_selectedMessage == id)
                self->m_actionError = reply.error;
            emit self->mailChanged();
            return;
        }
        // exordy finding 4736247207: a completed action can move a row out of
        // (or into) another folder's cached view; any snapshot taken before
        // this reply may repaint an invalidated row, so drop them all.
        self->m_folderSnapshots.clear();
        self->invalidateFolderPages();
        if (permanent && self->m_selectedMessage == id)
            self->m_selectedMessage.clear();  // #1244: the reader closes on a gone row
        self->refresh();
    });
}

// #1225: the three custom-folder mutations share their transport bookkeeping.
// The reference (mailboxes.model.ts changeFolder :390-419) keeps one pending
// flag and one error line for all of them: while a write is in flight the
// `mail.actions.pending` line renders, a DELETE that the server rejects with
// 400 maps to `mail.sidebar.folderNotEmpty`, everything else to
// `mail.sidebar.folderChangeError`, and a success re-reads the catalog.
void MailStore::sendFolderMutation(const QByteArray &verb, const QString &path,
                                   const QJsonObject &body, bool deleting)
{
    const auto owner = m_ownerGeneration;
    m_folderPending = true;
    m_folderError.clear();
    emit mailChanged();
    QPointer<MailStore> self(this);
    m_api->request(verb, path, body, {}, [self, owner, deleting](const ApiResult &reply) {
        if (!self || owner != self->m_ownerGeneration)
            return;
        self->m_folderPending = false;
        if (!reply.ok()) {
            self->m_folderError = deleting && reply.status == 400
                ? tr("Move the messages out of this folder before deleting it.")
                : tr("Could not change the folder.");
            emit self->mailChanged();
            return;
        }
        // The server assigns the uuid and ordering of a new folder, so the
        // catalogue is re-read instead of guessed - and the stale folder
        // snapshots must not repaint the pre-mutation rows behind it.
        self->m_folderSnapshots.clear();
        self->invalidateFolderPages();
        self->refresh();
    });
}

void MailStore::createFolder(const QString &accountUuid, const QString &name)
{
    const QString trimmed = name.trimmed();
    if (!m_workspaceMailbox || m_folderPending || trimmed.isEmpty()
        || !isUuid(accountUuid))
        return;
    sendFolderMutation("POST", QStringLiteral("/api/workspace/v1/mail/folders/"),
                       QJsonObject{{QStringLiteral("external_account_uuid"), accountUuid},
                                   {QStringLiteral("name"), trimmed},
                                   {QStringLiteral("kind"), QStringLiteral("custom")}},
                       false);
}

void MailStore::renameFolder(const QString &folderUuid, const QString &name)
{
    const QString trimmed = name.trimmed();
    if (!m_workspaceMailbox || m_folderPending || trimmed.isEmpty())
        return;
    const auto row = std::find_if(m_folders.cbegin(), m_folders.cend(),
        [&folderUuid](const QVariant &item) {
            return item.toMap().value(QStringLiteral("id")) == folderUuid;
        });
    if (row == m_folders.cend()
        || row->toMap().value(QStringLiteral("kind")).toString() != QStringLiteral("custom")) {
        // Reference changeFolder refuses non-custom targets client-side and
        // surfaces the generic line without touching the wire.
        m_folderError = tr("Could not change the folder.");
        emit mailChanged();
        return;
    }
    sendFolderMutation("PUT",
                       QStringLiteral("/api/workspace/v1/mail/folders/%1").arg(folderUuid),
                       QJsonObject{{QStringLiteral("name"), trimmed}}, false);
}

void MailStore::deleteFolder(const QString &folderUuid)
{
    if (!m_workspaceMailbox || m_folderPending)
        return;
    const auto row = std::find_if(m_folders.cbegin(), m_folders.cend(),
        [&folderUuid](const QVariant &item) {
            return item.toMap().value(QStringLiteral("id")) == folderUuid;
        });
    if (row == m_folders.cend()
        || row->toMap().value(QStringLiteral("kind")).toString() != QStringLiteral("custom")) {
        m_folderError = tr("Could not change the folder.");
        emit mailChanged();
        return;
    }
    sendFolderMutation("DELETE",
                       QStringLiteral("/api/workspace/v1/mail/folders/%1").arg(folderUuid),
                       QJsonObject{}, true);
}

void MailStore::clearFolderError()
{
    if (m_folderError.isEmpty())
        return;
    m_folderError.clear();
    emit mailChanged();
}

void MailStore::loadWorkspaceDrafts(quint64 token, const QString &folderUuid,
                                    QJsonArray rows, QSet<QByteArray> markers,
                                    const QByteArray &marker, bool messageTruncated,
                                    QVariantList messagesSide, bool scoped)
{
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("page_limit"), QStringLiteral("100"));
    if (scoped)
        query.addQueryItem(QStringLiteral("folder_uuid"), folderUuid);
    if (!marker.isEmpty())
        query.addQueryItem(QStringLiteral("page_marker"), QString::fromUtf8(marker));
    QPointer<MailStore> self(this);
    m_api->request("GET", QStringLiteral("/api/workspace/v1/mail/drafts/"), QJsonValue(), query,
                   [self, token, folderUuid, rows = std::move(rows),
                    markers = std::move(markers), marker,
                    messageTruncated, scoped, messagesSide = std::move(messagesSide)](const ApiResult &result) mutable {
        if (!self || self->m_requestToken != token || self->m_folderId != folderUuid)
            return;
        // A drafts-collection outage must never fail the folder view: the
        // message-side rows (IMAP-synced draft rows) stay listed as-is. But
        // the folder is known incomplete (#1055): expose that as
        // draftsUnavailable so the page can say so and offer a retry at
        // the point of failure instead of silently claiming a complete
        // view. The deferred selection check stays armed - the next successful
        // pass re-validates, and a stale selection on an unreachable collection
        // is preferable to discarding the user's selection on a network hit.
        if (scoped && marker.isEmpty() && (result.status == 400 || result.status == 422)) {
            self->loadWorkspaceDrafts(token, folderUuid, {}, {}, {}, messageTruncated,
                                      std::move(messagesSide), false);
            return;
        }
        if (!result.ok() || !result.data.isArray()) {
            // #1112: the held messages-side pass is the healthiest thing this
            // traversal proved, so the outage settles the held view: publish
            // those rows (a cold visit ends pending, a warm one lands its
            // message-side rows) with the incomplete notice. No snapshot is
            // captured - an incomplete traversal must not become a cached view.
            self->m_draftsUnavailable = true;
            self->m_messages = std::move(messagesSide);
            self->m_state = QStringLiteral("ready");
            emit self->mailChanged();
            return;
        }
        for (const auto &row : result.data.toArray())
            rows.append(row);
        // #1047 exordy finding 4733892331: mirror the message loader's guard -
        // a visited-marker set stops cycles (A, B, A) and the page budget
        // bounds pathological markers; rows fetched before the stop still
        // merge (tolerant partial list, no hard error for a side collection).
        if (!result.nextMarker.isEmpty() && !markers.contains(result.nextMarker)
            && markers.size() < self->m_pageCap) {
            markers.insert(result.nextMarker);
            self->loadWorkspaceDrafts(token, folderUuid, std::move(rows),
                                       std::move(markers), result.nextMarker,
                                       messageTruncated, std::move(messagesSide), scoped);
            return;
        }
        // #1047 exordy finding 4733962796: a walk that stops while a next
        // marker is still offered ended on the page budget or a visited
        // marker - the merged rows are a partial folder. Raise the same
        // partial-list verdict the capped message traversal sets, so the UI
        // never presents the folder as complete, and leave the deferred
        // selection check armed: judging it against pages the walk never
        // fetched would discard a valid selection on a later page (the next
        // complete traversal re-validates, like the outage path above).
        // exordy finding 4736566877: the verdict published on completion is
        // the COMBINED traversal result - a capped message walk counts even
        // when this drafts walk finished uncapped, and only an uncapped pair
        // clears a notice painted from the cached snapshot.
        const bool draftsTruncated = !result.nextMarker.isEmpty();
        const bool traversalTruncated = draftsTruncated || messageTruncated;
        self->m_listTruncated = traversalTruncated;
        // #1055: a complete traversal settles the outage verdict - the
        // folder is whole again and the notice must leave with the reply.
        self->m_draftsUnavailable = false;
        // #1267: on the drafts folder this traversal owns the publish - the
        // messages branch returned into the collection dispatch before ever
        // reaching its stale-verdict clear, so a Retry that recovered BOTH
        // collections would keep painting the notice of the failed
        // revalidation. This merged, complete traversal is the folder's
        // recovery verdict: retire the stale flag exactly as the messages
        // branch does for every other folder.
        self->m_refreshStaleFolders.remove(self->m_folderId);
        // #1112: this callback owns the drafts-folder publish (the messages
        // pass holds its view for exactly this merge): rebuild the list from
        // THIS traversal's messages-side rows plus the unseen collection rows,
        // so changed rows land, merged rows appear, and a folder that genuinely
        // emptied publishes the empty state instead of lingering on the held
        // snapshot. Replacing (not appending) is what makes the verdict true.
        QVariantList mergedRows = std::move(messagesSide);
        QVariantList collectionRows;
        QSet<QString> listed;
        for (const auto &entry : mergedRows)
            listed.insert(entry.toMap().value(QStringLiteral("uuid")).toString());
        for (const auto &value : rows) {
            const auto object = value.toObject();
            const auto uuid = object.value(QStringLiteral("uuid")).toString();
            if (object.value(QStringLiteral("project_id")).toString() != self->m_project
                || object.value(QStringLiteral("folder_uuid")).toString() != folderUuid
                || !isUuid(uuid))
                continue;
            // #1047 exordy finding 4733892318: remember the raw payload so an
            // edit PUT can preserve the parts the text dialog cannot express.
            if (object.value(QStringLiteral("delivery_status")).toString()
                    == QStringLiteral("draft")) {
                self->m_draftPayloads.insert(uuid,
                    object.value(QStringLiteral("payload")).toObject());
                // #1258: the drafts-collection traversal is where the composer's
                // saved draft is re-seen; a server copy that diverged from what
                // this client persisted surfaces the conflict panel.
                self->observeDraftConflictRow(object);
            }
            if (listed.contains(uuid))
                continue;
            listed.insert(uuid);
            collectionRows.append(workspaceMessage(object));
        }
        // #1367: interleave the collection rows with the message-side rows by
        // date instead of appending them. Both upstream streams arrive
        // newest-first (server order), so this is an in-order merge that never
        // reorders the message side; the collection side is stable-sorted
        // defensively, and a row without a usable timestamp sorts to the end
        // of its stream rather than jumping the list.
        const auto stampOf = [](const QVariant &row) -> qint64 {
            const auto at = row.toMap().value(QStringLiteral("sentAt")).toDateTime();
            return at.isValid() ? at.toMSecsSinceEpoch() : std::numeric_limits<qint64>::min();
        };
        std::stable_sort(collectionRows.begin(), collectionRows.end(),
            [&stampOf](const QVariant &left, const QVariant &right) {
                return stampOf(left) > stampOf(right);
            });
        QVariantList interleaved;
        interleaved.reserve(mergedRows.size() + collectionRows.size());
        qsizetype collectionIndex = 0;
        for (const auto &messageRow : std::as_const(mergedRows)) {
            while (collectionIndex < collectionRows.size()
                   && stampOf(collectionRows.at(collectionIndex)) > stampOf(messageRow))
                interleaved.append(collectionRows.at(collectionIndex++));
            interleaved.append(messageRow);
        }
        while (collectionIndex < collectionRows.size())
            interleaved.append(collectionRows.at(collectionIndex++));
        mergedRows = std::move(interleaved);
        self->m_pageIndex = qMin(self->m_pageIndex, int(qMax<qsizetype>(0, mergedRows.size() - 1)) / FolderPageSize);
        self->m_messages = std::move(mergedRows);
        // #1047 exordy finding 4733892323: the message pass deferred the
        // selection check for this folder; now that every row is present,
        // a selection that neither page supplied clears exactly as before.
        if (self->m_deferSelectionValidation && !traversalTruncated) {
            self->m_deferSelectionValidation = false;
            if (self->selectedWorkspaceMessage().isEmpty())
                self->m_selectedMessage.clear();
        }
        // #1058: the drafts merge appended collection rows after the message
        // snapshot was captured - refresh it so a later switch back paints
        // the complete merged folder, not just the message-page rows.
        self->captureFolderSnapshot();
        // #1112: the merged traversal is the folder's publish point (it also
        // releases a cold visit that stayed pending), so it announces itself.
        self->m_state = QStringLiteral("ready");
        emit self->mailChanged();
    });
}

void MailStore::useTextSubmission(MailTextSubmission::OwnerProbe owner,
                                  std::function<QVariantList()> accounts)
{
    m_submissionOwner = std::move(owner);
    m_submissionAccounts = std::move(accounts);
    m_textSubmission = std::make_unique<MailTextSubmission>(m_api, m_submissionOwner);
}

QVariantMap MailStore::activeSender(const QString &accountUuid) const
{
    if (!m_submissionAccounts)
        return {};
    for (const auto &value : m_submissionAccounts()) {
        const auto row = value.toMap();
        if (row.value("id") == accountUuid && row.value("provider") == QStringLiteral("imap_smtp")
            && row.value("status") == QStringLiteral("active") && !row.value("disabled").toBool()
            && !row.value("email").toString().isEmpty())
            return row;
    }
    return {};
}

QVariantMap MailStore::bindNewTextSubmission()
{
    if (!m_textSubmission || !m_workspaceMailbox || m_sampleMode || m_submissionBusy)
        return {};
    const auto owner = m_submissionOwner();
    m_submissionBinding.reset();
    if (!owner.ready || owner.projectUuid != m_project || !isUuid(owner.userUuid))
        return {};
    const auto selected = std::find_if(m_folders.cbegin(), m_folders.cend(), [this](const QVariant &value) {
        return value.toMap().value("id") == m_folderId;
    });
    if (selected == m_folders.cend())
        return {};
    const auto account = selected->toMap().value("account").toString();
    const auto sender = activeSender(account);
    if (!isUuid(account) || sender.isEmpty())
        return {};
    QString drafts;
    for (const auto &value : std::as_const(m_folders)) {
        const auto row = value.toMap();
        if (row.value("account") != account || row.value("kind") != QStringLiteral("drafts"))
            continue;
        if (!drafts.isEmpty())
            return {}; // Never choose between multiple Drafts folders heuristically.
        drafts = row.value("id").toString();
    }
    if (!isUuid(drafts))
        return {};
    const auto address = sender.value("email").toString();
    m_submissionBinding = MailSubmissionBinding{owner, account, drafts, address};
    return {{"token", QVariant::fromValue(++m_submissionToken)},
            {"account", account}, {"address", address}, {"label", sender.value("label")}};
}

QVariantMap MailStore::rebindNewTextSubmission(const QString &accountUuid)
{
    // #1360: the From selector's single-source-of-truth seam. A send already
    // in flight (or already owned by its draft uuid) can never be retargeted,
    // and only an active mailbox with exactly one Drafts folder is bindable.
    if (!m_textSubmission || !m_workspaceMailbox || m_sampleMode || m_submissionBusy
        || !m_submissionBinding)
        return {};
    if (!isUuid(accountUuid))
        return {};
    const auto sender = activeSender(accountUuid);
    if (sender.isEmpty())
        return {};
    const auto current = *m_submissionBinding;
    if (current.accountUuid == accountUuid)
        return {{"token", QVariant::fromValue(m_submissionToken)},
                {"account", accountUuid}, {"address", current.senderAddress},
                {"label", sender.value("label")}};
    const auto owner = m_submissionOwner();
    if (!owner.ready || owner.projectUuid != m_project || !isUuid(owner.userUuid))
        return {};
    QString drafts;
    for (const auto &value : std::as_const(m_folders)) {
        const auto row = value.toMap();
        if (row.value("account") != accountUuid || row.value("kind") != QStringLiteral("drafts"))
            continue;
        if (!drafts.isEmpty())
            return {}; // Never choose between multiple Drafts folders heuristically.
        drafts = row.value("id").toString();
    }
    if (!isUuid(drafts))
        return {};
    const auto address = sender.value("email").toString();
    m_submissionBinding = MailSubmissionBinding{owner, accountUuid, drafts, address};
    return {{"token", QVariant::fromValue(++m_submissionToken)},
            {"account", accountUuid}, {"address", address}, {"label", sender.value("label")}};
}

bool MailStore::sendNewText(quint64 token, const QStringList &recipients,
                           const QStringList &cc, const QStringList &bcc,
                           const QString &subject, const QString &body,
                           const QString &bodyHtml)
{
    if (!m_submissionBinding || m_submissionBusy || m_draftBusy || token != m_submissionToken)
        return false;
    const auto binding = *m_submissionBinding;
    if (activeSender(binding.accountUuid).value("email") != binding.senderAddress)
        return false;

    m_submissionBusy = true;
    const auto self = QPointer<MailStore>(this);
    // #1333: the guarded send carries the full envelope (#1253 chips) so Cc
    // and Bcc can never be silently dropped on a direct compose send.
    m_textSubmission->submit({binding, {}, recipients, cc, bcc, subject, body, bodyHtml},
        [self, token](MailTextSubmission::Result result) {
            if (!self || token != self->m_submissionToken)
                return;
            self->m_submissionBusy = false;
            using Outcome = MailTextSubmission::Outcome;
            QString outcome;
            switch (result.outcome) {
            case Outcome::Queued: outcome = QStringLiteral("queued"); break;
            case Outcome::Sent: outcome = QStringLiteral("sent"); break;
            case Outcome::DraftChanged: outcome = QStringLiteral("changed"); break;
            case Outcome::DeliveryFailed: outcome = QStringLiteral("failed"); break;
            case Outcome::Unknown: outcome = QStringLiteral("unknown"); break;
            case Outcome::Rejected: outcome = QStringLiteral("rejected"); break;
            default: outcome = QStringLiteral("unverified"); break;
            }
            // Once there is a UUID, pressing send again in this composer
            // could create a second draft or duplicate an ambiguous send.
            if (!result.messageUuid.isEmpty())
                self->m_submissionBinding.reset();
            emit self->textSubmissionFinished(token, outcome, result.messageUuid);
        });
    return true;
}

QString MailStore::draftsFolderUuid(const QString &account) const
{
    for (const auto &folder : m_folders) {
        const auto row = folder.toMap();
        if (row.value(QStringLiteral("kind")).toString() != QStringLiteral("drafts"))
            continue;
        // #1253: with a sender chosen, the draft belongs to that mailbox's
        // own drafts folder (reference senderId -> sender folder). The
        // folder rows carry the account under "account" (#1244 shape).
        if (!account.isEmpty()
                && row.value(QStringLiteral("account")).toString() != account)
            continue;
        return row.value(QStringLiteral("id")).toString();
    }
    return {};
}

bool MailStore::isDraftsFolder(const QString &folderId) const
{
    const auto found = std::find_if(m_folders.cbegin(), m_folders.cend(),
        [folderId](const QVariant &row) { return row.toMap().value(QStringLiteral("id")) == folderId; });
    return found != m_folders.cend()
        && found->toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("drafts");
}

// exordy finding 4736566860: a mailbox can expose several drafts-kind
// folders, and a draft row may live in any of them - a completed draft
// mutation must drop every snapshot that could still list the row, not
// just the first drafts folder the folder list happens to report.
void MailStore::invalidateDraftsFolderSnapshots()
{
    for (const auto &folder : std::as_const(m_folders)) {
        const auto row = folder.toMap();
        if (row.value(QStringLiteral("kind")).toString() == QStringLiteral("drafts"))
            m_folderSnapshots.remove(row.value(QStringLiteral("id")).toString());
    }
}

bool MailStore::canSaveDraft() const
{
    return m_workspaceMailbox && !m_draftBusy && !m_submissionBusy && isUuid(draftsFolderUuid());
}

QStringList MailStore::recipientDirectory() const
{
    // #1253: every address the downloaded mail carries (senders first, then
    // recipients and cc), first-seen order. Native has no contact email
    // ledger yet; the reference passes its workspace contacts here.
    QStringList out;
    QSet<QString> seen;
    for (const auto &entry : m_messages) {
        const auto row = entry.toMap();
        QStringList addresses;
        addresses << row.value(QStringLiteral("sender")).toString();
        addresses << row.value(QStringLiteral("recipients")).toStringList();
        addresses << row.value(QStringLiteral("cc")).toStringList();
        for (const auto &address : addresses) {
            const auto value = address.trimmed();
            if (value.isEmpty())
                continue;
            const auto key = value.toLower();
            if (seen.contains(key))
                continue;
            seen.insert(key);
            out.push_back(value);
        }
    }
    return out;
}

quint64 MailStore::saveDraft(const QString &draftUuid, const QStringList &recipients,
                             const QString &subject, const QString &body)
{
    return saveDraft(draftUuid, recipients, {}, {}, subject, body, {});
}

quint64 MailStore::saveDraft(const QString &draftUuid, const QStringList &recipients,
                             const QStringList &cc, const QStringList &bcc,
                             const QString &subject, const QString &body,
                             const QString &accountUuid, const QVariant &bodyHtml)
{
    if (m_draftBusy || m_submissionBusy)
        return 0;
    auto folder = draftsFolderUuid(accountUuid);
    if (folder.isEmpty() && !accountUuid.isEmpty()) {
        // The workspace folder catalog is loaded scoped to the active
        // mailbox (#1244), so a sender from another mailbox may have no
        // folder rows yet. Fall back to the active drafts folder rather
        // than failing the save outright; per-sender filing improves once
        // per-account folder loads land (tracked on #1253).
        folder = draftsFolderUuid();
    }
    const bool edit = !draftUuid.isEmpty();
    if (!m_workspaceMailbox || !isUuid(folder) || (edit && !isUuid(draftUuid))) {
        emit draftFailed(0, tr("Drafts are unavailable in this mailbox."));
        return 0;
    }
    // Backend docs/en/mail_api.md: addresses and subject are top-level draft
    // fields and `payload` carries the typed body parts; POST creates, PUT
    // {uuid} edits (partial updates are legal, the full shape keeps the row
    // deterministic after the server echo).
    // #1255: a save is gated on every compose slot having a resolved urn
    // (reference mail-draft-sync.lib.ts:131) - an uploading or failed slot
    // refuses the save without touching the wire.
    QStringList attachmentUrns;
    for (const auto &slot : m_composeSlots) {
        if (slot.state != QStringLiteral("ready") || slot.urn.isEmpty()) {
            emit draftFailed(0, tr("Attachments are still uploading."));
            return 0;
        }
        attachmentUrns.append(slot.urn);
    }
    QJsonArray addresses;
    for (const auto &recipient : recipients)
        addresses.append(recipient);
    // #1253: cc/bcc ride the same top-level shape as the message DTO and the
    // reference draft content (mail-draft-sync.lib.ts:100-102 @ad280b0).
    QJsonArray ccAddresses;
    for (const auto &recipient : cc)
        ccAddresses.append(recipient);
    QJsonArray bccAddresses;
    for (const auto &recipient : bcc)
        bccAddresses.append(recipient);
    // #1374: when the caller carries the serialized editor content, it rides
    // as the html part mirroring the reference draft wire
    // (mail-draft-sync.lib.ts:104 @ad280b0); the plain body stays the fallback
    // for callers without editor state.
    // #1047 exordy finding 4733892318 + exordy finding 4818903861: a null
    // bodyHtml is a caller without editor state - the cached parts the
    // submitted part kind cannot express stay (a cached html survives a
    // text-only edit). An explicit value, even an empty one, is the editor's
    // own document: it replaces the cached html part, so clearing the editor
    // does not leave the deleted body on the wire.
    const bool htmlProvided = !bodyHtml.isNull();
    const QString htmlContent = bodyHtml.toString();
    const bool carriesHtml = htmlProvided && !htmlContent.isEmpty();
    QJsonArray parts;
    if (carriesHtml)
        parts.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("html")},
                                 {QStringLiteral("content"), htmlContent}});
    else
        parts.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                 {QStringLiteral("content"), body}});
    if (edit) {
        for (const auto &entry : m_draftPayloads.value(draftUuid)
                                     .value(QStringLiteral("parts")).toArray()) {
            const auto part = entry.toObject();
            const auto kind = part.value(QStringLiteral("kind")).toString();
            if (kind != QStringLiteral("text")
                && !(htmlProvided && kind == QStringLiteral("html")))
                parts.append(part);
        }
    }
    QJsonObject request{{QStringLiteral("to_addresses"), addresses},
                        {QStringLiteral("cc_addresses"), ccAddresses},
                        {QStringLiteral("bcc_addresses"), bccAddresses},
                        {QStringLiteral("subject"), subject},
                        {QStringLiteral("payload"), QJsonObject{
                            {QStringLiteral("kind"), QStringLiteral("multipart")},
                            {QStringLiteral("parts"), parts}}}};
    // #1255: resolved compose attachments ride the draft row as urn:file
    // entries (mail-draft-sync.lib.ts:109,153).
    if (!attachmentUrns.isEmpty()) {
        QJsonArray urns;
        for (const auto &urn : attachmentUrns)
            urns.append(urn);
        request.insert(QStringLiteral("attachment_urns"), urns);
    }
    QString path = QStringLiteral("/api/workspace/v1/mail/drafts/");
    // #1189: the verdict shared by every save that must wait for an
    // unconfirmed create to resolve; the composer keeps its edit in all
    // of those paths.
    const QString pendingText = tr(
        "The previous draft save is still unconfirmed. Your changes are kept - try again shortly.");
    bool reconcilePrior = false;
    bool mixedSenderSave = false;
    QString priorUuid;
    if (edit) {
        path += draftUuid;
    } else {
        request.insert(QStringLiteral("folder_uuid"), folder);
        auto prior = m_draftCreateRequest;
        priorUuid = prior.take("uuid").toString();
        if (isUuid(priorUuid) && prior != request
            && m_draftCreateOutcome == DraftCreateOutcome::Uncertain) {
            if (prior.value(QStringLiteral("folder_uuid")).toString() != folder) {
                // #1189: the user switched the sender while the earlier
                // create stayed unconfirmed. The landed row - if the POST
                // committed - sits in the PREVIOUS sender's Drafts folder,
                // and the reconciliation PUT cannot move a row between
                // mailboxes (the reference updateDraft body carries no
                // folder_uuid), so adopting it would silently keep the
                // draft in the old mailbox. A fresh identity instead
                // twins the draft whenever the original POST did land.
                // Refuse the mixed save: the composer keeps its edit and
                // the lineage stays intact for a same-sender retry, which
                // reconciles normally.
                mixedSenderSave = true;
            } else {
                // #1189: the earlier create is unconfirmed and this save carries
                // newer edits. The original POST may have committed on the
                // server, so POSTing a fresh identity could twin the draft -
                // reconcile the scoped identity before writing instead.
                reconcilePrior = true;
            }
        } else {
            // An unchanged retry reuses the identity it already owns; so does
            // a newer snapshot after a read back proved the row absent.
            // Anything else opens a fresh identity.
            const bool reuseScoped = isUuid(priorUuid)
                && (prior == request || m_draftCreateOutcome == DraftCreateOutcome::Missing);
            request.insert("uuid", reuseScoped
                ? priorUuid : QUuid::createUuid().toString(QUuid::WithoutBraces));
            // #1189: reusing a proven-absent identity for a newer snapshot
            // must NOT replace the ledger snapshot of the original. A
            // timed-out POST can still commit after the 404 proved it absent;
            // storing the newer snapshot here made an identical retry look
            // unchanged, so it blind-POSTed into a permanent conflict with
            // the late row. The ledger keeps the original until the lineage
            // resolves - which also keeps the mixed-sender guard honest for
            // later saves - and the conflict itself resolves through the
            // read-back probe below.
            if (reuseScoped && prior != request) {
                auto original = prior;
                original.insert(QStringLiteral("uuid"), priorUuid);
                m_draftCreateRequest = original;
            } else {
                m_draftCreateRequest = request;
            }
        }
    }
    const auto owner = m_ownerGeneration;
    const quint64 session = ++m_draftSession;
    m_draftBusy = true;
    QPointer<MailStore> self(this);
    const auto current = [self, owner, session] {
        return self && owner == self->m_ownerGeneration && self->m_draftBusy && self->m_draftSession == session;
    };
    const auto finish = [self, current, edit, draftUuid, session, subject, body,
                         htmlContent, carriesHtml](const ApiResult &reply,
                         const QString &adopted = QString()) {
        if (!current())
            return;
        self->m_draftBusy = false;
        if (!reply.ok()) {
            emit self->draftFailed(session, reply.error);
            emit self->mailChanged();
            return;
        }
        if (!edit) {
            self->m_draftCreateRequest = {};
            self->m_draftCreateOutcome = DraftCreateOutcome::None;
        }
        const auto uuid = reply.data.toObject().value(QStringLiteral("uuid")).toString();
        const auto savedUuid = edit ? draftUuid
            : !adopted.isEmpty() ? adopted
            : (isUuid(uuid) ? uuid : QString());
        emit self->draftSaved(session, savedUuid);
        // #1258: the persisted copy becomes the composer's baseline; a newer
        // server copy diverging from it re-arms the conflict notice.
        // exordy finding 4818903853: an html save tracks the html baseline -
        // comparing text parts against the plain baseline would report a
        // false conflict on every refresh of an html draft.
        self->m_draftBaseUuid = savedUuid;
        self->m_draftBaseSubject = subject;
        self->m_draftBaseBody = body;
        self->m_draftBaseHtml = htmlContent;
        self->m_draftBaseCarriesHtml = carriesHtml;
        self->m_draftAckValid = false;
        self->m_draftConflict = {};
        emit self->mailChanged();
        // exordy finding 4736247207 (draft leg) + 4736566860: the drafts
        // view just changed; no drafts-folder snapshot may survive this save.
        self->invalidateDraftsFolderSnapshots();
        self->refresh();
    };
    // A create POST may commit on the server and still lose its reply, so any
    // transport failure, conflict or 5xx consults the client-scoped identity
    // before declaring the save failed. The verdict also records whether the
    // original outcome stayed unknowable (#1189).
    const auto createReply = [self, current, finish, path, session](
            const QJsonObject &sent, const ApiResult &reply) {
        if (!current())
            return;
        if (reply.ok() || !(reply.transportFailed || reply.status == 409 || reply.status >= 500)) {
            finish(reply);
            return;
        }
        const auto uuid = sent.value("uuid").toString();
        self->m_api->request("GET", path + uuid, {}, {},
            [self, current, finish, path, sent, reply, session](const ApiResult &readBack) {
            if (!current())
                return;
            const auto draft = readBack.data.toObject();
            // exordy finding 4842825767: this match decides whether the late
            // row may be adopted WITHOUT a PUT, so every field the request
            // persists must participate - comparing to_addresses, subject and
            // payload alone let a row that landed before a CC/BCC-only edit
            // pass the match and silently discard that edit. Arrays are
            // compared via toArray() so a server that omits an empty array
            // still matches an empty request field.
            const bool matches = draft.value("delivery_status") == QJsonValue("draft")
                && draft.value("uuid") == sent.value("uuid")
                && draft.value("folder_uuid") == sent.value("folder_uuid")
                && draft.value("to_addresses").toArray() == sent.value("to_addresses").toArray()
                && draft.value("cc_addresses").toArray() == sent.value("cc_addresses").toArray()
                && draft.value("bcc_addresses").toArray() == sent.value("bcc_addresses").toArray()
                && draft.value("subject") == sent.value("subject")
                && draft.value("payload") == sent.value("payload")
                && draft.value("attachment_urns").toArray() == sent.value("attachment_urns").toArray();
            if (matches && readBack.ok()) {
                finish(readBack);
                return;
            }
            // #1189: probe after a conflict. A readable draft under THIS
            // composer's own uuid in the same mailbox is its own create that
            // landed late or drifted since; PUT the sent snapshot in place
            // instead of declaring the save failed - an identical retry
            // would only POST the same conflict again. The mailbox must
            // match: the reference update body cannot move a row between
            // folders, so a row that landed under the previous sender is
            // never adopted.
            if (readBack.ok()
                && draft.value("uuid") == sent.value("uuid")
                && draft.value("delivery_status") == QJsonValue("draft")
                && draft.value("folder_uuid") == sent.value("folder_uuid")) {
                const auto adoptedUuid = sent.value("uuid").toString();
                auto reconciled = sent;
                reconciled.remove(QStringLiteral("uuid"));
                reconciled.remove(QStringLiteral("folder_uuid"));
                self->m_api->request("PUT", path + adoptedUuid, reconciled, {},
                    [finish, adoptedUuid](const ApiResult &reply) {
                        finish(reply, adoptedUuid);
                    });
                return;
            }
            // #1189: a read that proves the row absent lets the next save
            // reuse the identity without probing; anything that proves
            // neither side leaves the create uncertain. If this composer
            // was destroyed while the create was in flight, its verdict is
            // NOT parked into the store's ledger - a replacement composer
            // must not inherit an abandoned identity (it would probe and
            // could overwrite the original draft).
            if (self->m_draftAbandonedSession != session) {
                // #1189: only a 404 PROVES absence. A
                // readable row that no longer matches the sent body is a
                // changed draft, not an absent one - marking it Missing let
                // every later edited save re-POST the same identity and
                // conflict forever. Keep the verdict uncertain so the next
                // save probes the row and reconciles it with a PUT.
                self->m_draftCreateOutcome = readBack.status == 404
                    ? DraftCreateOutcome::Missing
                    : DraftCreateOutcome::Uncertain;
            }
            finish(reply);
        });
    };
    emit mailChanged();
    if (!current()) return session;
    if (mixedSenderSave) {
        // #1189: the mixed sender save is refused before any wire traffic -
        // the ledger and the composer's edit both stay intact for the
        // same-sender retry that reconciles the pending create.
        // #1189: deliver the refusal on the next loop
        // pass. The compose dialog records the session returned by saveDraft
        // AFTER the call returns (NativeMailComposeDialog.qml:349) and drops
        // draftFailed tokens for sessions it has not recorded yet (:373), so
        // a synchronous emit here would land before the assignment and never
        // reach the dialog. The context-object guard makes the deferral safe
        // across teardown, and a superseding save keeps its own session and
        // correctly ignores this now-stale token.
        m_draftBusy = false;
        QTimer::singleShot(0, this, [this, session, pendingText] {
            emit draftFailed(session, pendingText);
            emit mailChanged();
        });
        return session;
    }
    if (reconcilePrior) {
        // #1189: probe the unconfirmed original before writing a newer
        // snapshot. A row that landed is PUT in place; a proven absence
        // retries the create under the same identity; an unreadable probe
        // holds the identity and fails without ever issuing a second create.
        const QString probeUuid = priorUuid;
        m_api->request("GET", path + probeUuid, {}, {},
            [self, current, finish, createReply, request, path, probeUuid, pendingText, session](
                const ApiResult &probe) {
            if (!current())
                return;
            const auto row = probe.data.toObject();
            // #1189: the ledger is composer-scoped - the compose dialog
            // owns it and calls abandonUnconfirmedDraftCreate() on
            // destruction, so a replacement composer never sees it. The
            // probe uuid was minted by THIS composer, so a draft row found
            // under it is this composer's own landed create - adoption is
            // correct even when the user edited subject or recipients in
            // the meantime (ordinary edits, not a different draft).
            const bool landed = probe.ok()
                && row.value("uuid") == probeUuid
                && row.value("delivery_status") == QJsonValue("draft");
            if (landed) {
                auto edited = request;
                edited.remove(QStringLiteral("uuid"));
                edited.remove(QStringLiteral("folder_uuid"));
                self->m_api->request("PUT", path + probeUuid, edited, {},
                    [finish, probeUuid](const ApiResult &reply) {
                        finish(reply, probeUuid);
                    });
                return;
            }
            if (probe.ok() || probe.status == 404) {
                auto retry = request;
                retry.insert("uuid", probeUuid);
                if (self->m_draftAbandonedSession != self->m_draftSession) {
                    self->m_draftCreateRequest = retry;
                    self->m_draftCreateOutcome = DraftCreateOutcome::Missing;
                }
                self->m_api->request("POST", path, retry, {},
                    [createReply, retry](const ApiResult &reply) {
                        createReply(retry, reply);
                    });
                return;
            }
            // #1189: the identity ledger keeps the
            // ORIGINAL sent snapshot, never the held edit. Storing the newer
            // snapshot made the next unchanged retry look identical to the
            // identity and blind-POST it; if the server had committed the
            // original, that POST conflicted forever and the edit never
            // persisted. The retry now re-probes the original lineage until
            // its outcome resolves; the composer itself holds the edit.
            if (self->m_draftAbandonedSession != self->m_draftSession)
                self->m_draftCreateOutcome = DraftCreateOutcome::Uncertain;
            self->m_draftBusy = false;
            emit self->draftFailed(session, pendingText);
            emit self->mailChanged();
        });
        return session;
    }
    if (edit) {
        m_api->request("PUT", path, request, {},
            [finish](const ApiResult &reply) { finish(reply); });
    } else {
        m_api->request("POST", path, request, {},
            [createReply, request](const ApiResult &reply) {
                createReply(request, reply);
            });
    }
    return session;
}

void MailStore::abandonUnconfirmedDraftCreate()
{
    // #1189: called when the compose
    // dialog (the composer session) is destroyed. A create whose reply is
    // still in flight keeps the store busy, so its own callbacks still
    // settle it - but the session is stamped abandoned so those callbacks
    // never park an identity into the ledger; a parked identity dies with
    // the composer that owns it.
    m_draftCreateRequest = {};
    m_draftCreateOutcome = DraftCreateOutcome::None;
    if (m_draftBusy)
        m_draftAbandonedSession = m_draftSession;
}

void MailStore::observeDraftConflictRow(const QJsonObject &object)
{
    const QString id = object.value(QStringLiteral("uuid")).toString();
    if (m_draftBaseUuid.isEmpty() || id != m_draftBaseUuid)
        return;
    QString serverText;
    QString serverHtml;
    const auto serverParts = object.value(QStringLiteral("payload"))
        .toObject().value(QStringLiteral("parts")).toArray();
    for (const auto &entry : serverParts) {
        const auto part = entry.toObject();
        const auto kind = part.value(QStringLiteral("kind")).toString();
        if (kind == QStringLiteral("text") && serverText.isNull())
            serverText = part.value(QStringLiteral("content")).toString();
        else if (kind == QStringLiteral("html") && serverHtml.isNull())
            serverHtml = part.value(QStringLiteral("content")).toString();
        if (!serverText.isNull() && !serverHtml.isNull())
            break;
    }
    // exordy finding 4818903853: compare the part kind the composer's last
    // save actually wrote; for an html save the plain baseline is stale and
    // would report a false conflict on every refresh.
    const QString serverSubject = object.value(QStringLiteral("subject")).toString();
    const QString baseContent = m_draftBaseCarriesHtml ? m_draftBaseHtml : m_draftBaseBody;
    const QString serverContent = m_draftBaseCarriesHtml ? serverHtml : serverText;
    const bool diverged = serverSubject != m_draftBaseSubject || serverContent != baseContent;
    const bool acknowledged = m_draftAckValid
        && serverSubject == m_draftAckSubject && serverText == m_draftAckBody
        && serverHtml == m_draftAckHtml;
    if (diverged && !acknowledged)
        m_draftConflict = {{QStringLiteral("uuid"), id},
            {QStringLiteral("subject"), serverSubject},
            {QStringLiteral("body"), serverText},
            // exordy finding 4818903853: the adopt leg needs the server html
            // too, so an html draft remounts with its formatting.
            {QStringLiteral("html"), serverHtml}};
    else if (!m_draftConflict.isEmpty()
             && m_draftConflict.value(QStringLiteral("uuid")).toString() == id)
        m_draftConflict = {};
}

void MailStore::resolveDraftConflict(const QString &draftUuid, bool useServer)
{
    // #1359: the conflict belongs to the draft it was observed for; a composer
    // editing a new message (empty uuid) or another draft resolves nothing
    // (reference mail-drafts.model.ts:711-729 bails without the owning draft).
    if (m_draftConflict.isEmpty()
        || m_draftConflict.value(QStringLiteral("uuid")).toString() != draftUuid)
        return;
    const QString serverSubject = m_draftConflict.value(QStringLiteral("subject")).toString();
    const QString serverBody = m_draftConflict.value(QStringLiteral("body")).toString();
    const QString serverHtml = m_draftConflict.value(QStringLiteral("html")).toString();
    if (useServer) {
        // exordy finding 4818903853: adopting remounts the editor on the
        // server copy - the baseline follows the adopted kind so the same
        // server copy does not re-arm the notice.
        m_draftBaseSubject = serverSubject;
        m_draftBaseBody = serverBody;
        m_draftBaseHtml = serverHtml;
        m_draftBaseCarriesHtml = !serverHtml.isEmpty();
        m_draftAckValid = false;
        emit draftServerDraftChosen(draftUuid, serverSubject, serverBody,
                                    serverHtml);
    } else {
        // keep-local: the composer keeps its text and the notice stays dismissed
        // while the server copy is unchanged (reference resolveConflict("local")).
        m_draftAckSubject = serverSubject;
        m_draftAckBody = serverBody;
        m_draftAckHtml = serverHtml;
        m_draftAckValid = true;
    }
    m_draftConflict = {};
    emit mailChanged();
}

void MailStore::deleteDraft(const QString &uuid)
{
    if (m_draftBusy)
        return;
    if (!m_workspaceMailbox || !isUuid(uuid)) {
        emit draftFailed(0, tr("Drafts are unavailable in this mailbox."));
        return;
    }
    const auto owner = m_ownerGeneration;
    const quint64 session = ++m_draftSession;
    m_draftBusy = true;
    m_actionError.clear();
    emit mailChanged();
    QPointer<MailStore> self(this);
    m_api->request("DELETE", QStringLiteral("/api/workspace/v1/mail/drafts/%1").arg(uuid),
                   QJsonValue(), {}, [self, owner, uuid, session](const ApiResult &reply) {
        if (!self || owner != self->m_ownerGeneration)
            return;
        self->m_draftBusy = false;
        if (!reply.ok()) {
            // #1047 exordy finding 4733892327: the delete is offered by the
            // reader, so the refusal must land in mail.actionError (the
            // reader's visible banner) and not only in draftFailed, which
            // only the compose dialog listens to.
            if (self->m_selectedMessage == uuid)
                self->m_actionError = reply.error;
            emit self->draftFailed(session, reply.error);
            emit self->mailChanged();
            return;
        }
        emit self->draftDeleted(uuid);
        emit self->mailChanged();
        // exordy finding 4736247207 (draft leg) + 4736566860: the row is
        // gone from its drafts folder; no drafts-folder snapshot may
        // repaint it.
        self->invalidateDraftsFolderSnapshots();
        self->refresh();
    });
}

void MailStore::selectFolder(const QString &folder)
{
    if (m_workspaceMailbox && std::none_of(m_folders.cbegin(), m_folders.cend(),
        [&folder](const QVariant &row) { return row.toMap().value("id") == folder; }))
        return;
    m_actionError.clear();
    m_pageIndex = 0;
    m_pageWasAppended = false; // #1399: retire the flag with the cursors
    m_pageCursors = {QByteArray{}};
    m_pageNext.clear();
    m_pageError.clear();
    m_scopedPage = m_pagePending = m_folderSearch = false;
    m_folderId = folder;
    loadMessages(false, true);
}

QVariantList MailStore::describeAttachments(const QList<QUrl> &urls) const
{
    QVariantList rows;
    for (const auto &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (file.isFile())
            rows.append(QVariantMap{{QStringLiteral("name"), file.fileName()},
                                    {QStringLiteral("displaySize"), QLocale().formattedDataSize(file.size())}});
    }
    return rows;
}

// #1255: compose attachment slots. The reference starts the upload the moment
// a file is added (mail-drafts.model.ts:552-583 through messenger-files.api.ts
// POST /files/ multipart file + acl {"mode":"owner"}); the resolved uuid
// becomes urn:file:<uuid> on the draft entry (mail-draft-sync.lib.ts:109).
namespace {
QString composeContentType(const QString &path)
{
    QMimeDatabase db;
    return db.mimeTypeForFile(path).name();
}

// exordy findings 4866548220/4866548228/4866818179: a compose slot path is
// user data a local process may substitute at any time - e.g. replacing the
// selected file with a FIFO. A blocking O_RDONLY open on such a path waits
// for a writer on the GUI thread forever, so this opens with O_NONBLOCK,
// checks regularity via fstat on the very fd it opened, and hands out that
// descriptor: a caller must read from exactly the fd that was validated,
// because re-opening the path would reintroduce a substitution window.
int openRegularFile(const QString &path)
{
#ifdef Q_OS_UNIX
    const int fd = ::open(QFile::encodeName(path).constData(),
                          O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct ::stat info;
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
        ::close(fd);
        return -1;
    }
    return fd;
#else
    // #1470: MSVC CRT equivalent. _O_NOINHERIT mirrors O_CLOEXEC. The CRT
    // has no O_NONBLOCK, so on Windows opening a named pipe substituted
    // into the slot path can block until the pipe default timeout (named
    // platform deviation, tracked in #1470; a POSIX-grade non-blocking
    // open would need overlapped CreateFile outside this lane). The
    // regularity check still runs on the very descriptor the upload reads:
    // _fstat reports _S_IFIFO for pipes, so a substituted path never
    // reaches the reader.
    const int fd = ::_wsopen(reinterpret_cast<const wchar_t *>(path.utf16()),
                             _O_RDONLY | _O_BINARY | _O_NOINHERIT, _SH_DENYNO);
    if (fd < 0)
        return -1;
    // _fstat takes the CRT's own struct _stat, not POSIX struct stat: on
    // MSVC these are distinct tags and C++ rejects the pointer conversion.
    struct ::_stat info;
    if (::_fstat(fd, &info) != 0 || (info.st_mode & _S_IFMT) != _S_IFREG) {
        ::_close(fd);
        return -1;
    }
    return fd;
#endif
}

long readRegularFile(int fd, char *buffer, std::size_t size)
{
#ifdef Q_OS_UNIX
    return ::read(fd, buffer, size);
#else
    // _read takes an int count; every caller passes a 64 KiB stack buffer.
    return ::_read(fd, buffer, static_cast<int>(size));
#endif
}

void closeRegularFile(int fd)
{
#ifdef Q_OS_UNIX
    ::close(fd);
#else
    ::_close(fd);
#endif
}

bool regularFileReadable(const QString &path)
{
    const int fd = openRegularFile(path);
    if (fd < 0)
        return false;
    closeRegularFile(fd);
    return true;
}
} // namespace

QVariantList MailStore::composeAttachmentRows() const
{
    QVariantList rows;
    for (const auto &slot : m_composeSlots) {
        // exordy finding 4866314628: the Retry / re-select split must mirror
        // what startComposeUpload actually does - it OPENS the file for
        // reading - so an existing file the process cannot open belongs to
        // the re-select branch (a Retry would fail the very same open).
        // Findings 4866548220/4866548228: the probe must never block - this
        // getter runs inside QML binding evaluation on the GUI thread.
        const bool pathOpenable =
            !slot.path.isEmpty() && regularFileReadable(slot.path);
        rows.append(QVariantMap{{QStringLiteral("id"), slot.id},
                                {QStringLiteral("name"), slot.name},
                                {QStringLiteral("size"), slot.size},
                                {QStringLiteral("type"), slot.type},
                                {QStringLiteral("path"), slot.path},
                                {QStringLiteral("state"), slot.state},
                                {QStringLiteral("urn"), slot.urn},
                                {QStringLiteral("retryable"), slot.retryable},
                                // #1358: the compose card renders the formatted
                                // size and must split Retry (file handle still
                                // readable) from re-select (handle gone, the
                                // reference reselect branch) without QML stat.
                                {QStringLiteral("displaySize"),
                                 slot.size > 0 ? QLocale().formattedDataSize(slot.size)
                                               : QStringLiteral("")},
                                {QStringLiteral("pathReadable"), pathOpenable}});
    }
    return rows;
}

void MailStore::setComposeUploadProbeGapForTest(std::function<void()> hook)
{
    m_composeUploadProbeGapForTest = std::move(hook);
}

void MailStore::startComposeUpload(int slotId)
{
    const auto slot = std::find_if(m_composeSlots.begin(), m_composeSlots.end(),
                                   [slotId](const ComposeSlot &entry) { return entry.id == slotId; });
    if (slot == m_composeSlots.end())
        return;
    // exordy findings 4866548220/4866548228 + 4866818179: the slot path is
    // opened exactly once - the non-blocking regular-file check runs via
    // fstat on the very descriptor the upload then reads - so a path
    // substituted after selection (e.g. replaced by a FIFO) flips the slot to
    // the error state instead of blocking the GUI thread, and no substitution
    // can slip in between a probe open and the read.
    const int uploadFd = openRegularFile(slot->path);
    if (uploadFd < 0) {
        slot->state = QStringLiteral("error");
        slot->retryable = true;
        return;
    }
    if (m_composeUploadProbeGapForTest)
        m_composeUploadProbeGapForTest();
    QByteArray bytes;
    bool readFailed = false;
    for (;;) {
        char buffer[64 * 1024];
        const long count = readRegularFile(uploadFd, buffer, sizeof(buffer));
        if (count > 0) {
            bytes.append(buffer, static_cast<int>(count));
            continue;
        }
        if (count < 0 && errno == EINTR)
            continue;
        readFailed = count < 0;
        break;
    }
    closeRegularFile(uploadFd);
    if (readFailed) {
        slot->state = QStringLiteral("error");
        slot->retryable = true;
        return;
    }
    auto *body = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QStringLiteral("form-data; name=\"file\"; filename=\"%1\"").arg(slot->name)));
    filePart.setHeader(QNetworkRequest::ContentTypeHeader,
                       slot->type.isEmpty() ? QStringLiteral("application/octet-stream") : slot->type);
    filePart.setBody(bytes);
    QHttpPart aclPart;
    aclPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                      QVariant(QStringLiteral("form-data; name=\"acl\"")));
    aclPart.setBody(QJsonDocument(QJsonObject{{QStringLiteral("mode"), QStringLiteral("owner")}})
                        .toJson(QJsonDocument::Compact));
    body->append(filePart);
    body->append(aclPart);
    const quint64 transfer = ++m_composeTransfer;
    slot->transfer = transfer;
    slot->state = QStringLiteral("uploading");
    slot->retryable = false;
    QNetworkReply *reply = m_api->startFileUpload(body);
    if (!reply) { // retired session or unauthenticated transport: fail the slot visibly
        delete body;
        slot->state = QStringLiteral("error");
        slot->retryable = true;
        return;
    }
    QPointer<MailStore> self(this);
    connect(reply, &QNetworkReply::finished, this, [self, reply, slotId, transfer] {
        reply->deleteLater();
        if (!self)
            return;
        const auto settled = std::find_if(self->m_composeSlots.begin(), self->m_composeSlots.end(),
                                          [slotId, transfer](const ComposeSlot &entry) {
                                              return entry.id == slotId && entry.transfer == transfer;
                                          });
        if (settled == self->m_composeSlots.end())
            return; // slot removed or re-armed by a newer upload
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject payload = QJsonDocument::fromJson(reply->readAll()).object();
        const QString uuid = payload.value(QStringLiteral("uuid")).toString().toLower();
        if (reply->error() == QNetworkReply::NoError && status >= 200 && status < 300 && isUuid(uuid)) {
            settled->state = QStringLiteral("ready");
            settled->urn = QStringLiteral("urn:file:") + uuid;
            settled->retryable = false;
        } else {
            settled->state = QStringLiteral("error");
            settled->retryable = true;
        }
        emit self->composeAttachmentsChanged();
    });
}

void MailStore::addComposeAttachments(const QList<QUrl> &urls)
{
    bool changed = false;
    for (const auto &url : urls) {
        if (!url.isLocalFile())
            continue;
        const QFileInfo file(url.toLocalFile());
        if (!file.isFile())
            continue;
        ComposeSlot slot;
        slot.id = ++m_composeSlotId;
        slot.name = file.fileName();
        slot.size = file.size();
        slot.type = composeContentType(file.absoluteFilePath());
        slot.path = file.absoluteFilePath();
        slot.state = QStringLiteral("uploading");
        m_composeSlots.append(slot);
        startComposeUpload(slot.id);
        changed = true;
    }
    if (changed)
        emit composeAttachmentsChanged();
}

void MailStore::replaceComposeAttachment(int slotId, const QUrl &url)
{
    const auto slot = std::find_if(m_composeSlots.begin(), m_composeSlots.end(),
                                   [slotId](const ComposeSlot &entry) { return entry.id == slotId; });
    if (slot == m_composeSlots.end() || !url.isLocalFile())
        return;
    const QFileInfo file(url.toLocalFile());
    if (!file.isFile())
        return;
    // Reference replacementId flow (mail-compose.ui.tsx:302-308): the slot
    // stays in place and only its file handle is swapped before re-upload.
    slot->name = file.fileName();
    slot->size = file.size();
    slot->type = composeContentType(file.absoluteFilePath());
    slot->path = file.absoluteFilePath();
    startComposeUpload(slotId);
    emit composeAttachmentsChanged();
}

void MailStore::removeComposeAttachment(int slotId)
{
    const auto slot = std::find_if(m_composeSlots.begin(), m_composeSlots.end(),
                                   [slotId](const ComposeSlot &entry) { return entry.id == slotId; });
    if (slot == m_composeSlots.end())
        return;
    m_composeSlots.erase(slot);
    emit composeAttachmentsChanged();
}

void MailStore::retryComposeAttachment(int slotId)
{
    const auto slot = std::find_if(m_composeSlots.begin(), m_composeSlots.end(),
                                   [slotId](const ComposeSlot &entry) { return entry.id == slotId; });
    if (slot == m_composeSlots.end())
        return;
    // A slot whose file handle is gone keeps the error state: the dialog opens
    // the file picker for that slot (replaceComposeAttachment), like the
    // reference reselect-attachment branch.
    if (!QFileInfo::exists(slot->path))
        return;
    startComposeUpload(slotId);
    emit composeAttachmentsChanged();
}

void MailStore::adoptDraftAttachments(const QVariantList &rows)
{
    // Draft reopen: server rows carry attachment_urns back (reference falls
    // back to the urn itself as the display name when no metadata is cached).
    m_composeSlots.clear();
    for (const auto &value : rows) {
        const auto row = value.toMap();
        QString urn = row.value(QStringLiteral("urn")).toString();
        if (urn.isEmpty()) {
            const QString fileUuid = row.value(QStringLiteral("fileUuid")).toString().toLower();
            if (!isUuid(fileUuid))
                continue;
            urn = QStringLiteral("urn:file:") + fileUuid;
        }
        ComposeSlot slot;
        slot.id = ++m_composeSlotId;
        slot.name = row.value(QStringLiteral("fileName")).toString();
        if (slot.name.isEmpty())
            slot.name = urn;
        slot.size = row.value(QStringLiteral("size")).toLongLong();
        slot.type = row.value(QStringLiteral("type")).toString();
        slot.state = QStringLiteral("ready");
        slot.urn = urn;
        m_composeSlots.append(slot);
    }
    emit composeAttachmentsChanged();
}

void MailStore::resetComposeAttachments()
{
    if (m_composeSlots.isEmpty())
        return;
    m_composeSlots.clear();
    emit composeAttachmentsChanged();
}

void MailStore::selectMessage(const QString &uuid)
{
    if (m_selectedMessage == uuid)
        return;
    // #1241: opening a different message aborts every in-flight attachment
    // download of the message being closed (reference isCurrent() guard).
    cancelAttachmentTransfers();
    m_actionError.clear();
    m_selectedMessage = uuid;
    emit mailChanged();
    if (!selectedWorkspaceMessage().value(QStringLiteral("cachedSummary")).toBool())
        return;
    const auto token = m_requestToken;
    const auto folder = m_folderId;
    const auto account = selectedWorkspaceMessage().value(QStringLiteral("account")).toString();
    QPointer<MailStore> self(this);
    m_api->request("GET", QStringLiteral("/api/workspace/v1/mail/messages/") + uuid, {}, {},
        [self, token, uuid, folder, account](const ApiResult &result) {
            if (!self || token != self->m_requestToken || uuid != self->m_selectedMessage
                || !self->selectedWorkspaceMessage().value(QStringLiteral("cachedSummary")).toBool())
                return;
            const auto checked = result.ok() && result.data.toObject().value("uuid").toString() == uuid
                ? self->folderPageRows(QJsonArray{result.data}, folder, account, false)
                : std::nullopt;
            if (checked && checked->size() == 1) {
                for (auto &entry : self->m_messages)
                    if (entry.toMap().value("uuid").toString() == uuid) {
                        entry = checked->first();
                        break;
                    }
            } else {
                self->m_selectedMessage.clear();
                self->m_pageError = tr("Could not open the saved message. Refresh the folder and try again.");
            }
            emit self->mailChanged();
        });
}

void MailStore::useCache(NativeCacheService *cache)
{
    m_cache = cache;
}

bool MailStore::pageHasNext() const
{
    return m_scopedPage ? !m_pageNext.isEmpty()
                        : qsizetype(m_pageIndex + 1) * FolderPageSize < m_messages.size();
}

void MailStore::previousPage()
{
    if (m_pagePending || m_actionBusy || m_state != QStringLiteral("ready") || !pageHasPrevious())
        return;
    if (m_scopedPage) {
        loadFolderPage(++m_requestToken, m_pageIndex - 1, true, true);
    } else {
        --m_pageIndex;
        m_selectedMessage.clear();
        emit mailChanged();
    }
}

void MailStore::nextPage()
{
    if (m_pagePending || m_actionBusy || m_state != QStringLiteral("ready") || !pageHasNext())
        return;
    if (m_scopedPage) {
        loadFolderPage(++m_requestToken, m_pageIndex + 1, true, true);
    } else {
        ++m_pageIndex;
        m_selectedMessage.clear();
        emit mailChanged();
    }
}

// #1368: scroll-edge continuation fetches the next marker page but APPENDS
// its rows below the ones on screen, so the reader keeps the row and offset
// they had reached. Guarded exactly like nextPage(); the local (non server-
// paged) mode has no marker pages to append and keeps nextPage()'s slice.
void MailStore::appendNextPage()
{
    if (m_pagePending || m_actionBusy || m_state != QStringLiteral("ready")
        || !pageHasNext() || !m_scopedPage)
        return;
    loadFolderPage(++m_requestToken, m_pageIndex + 1, true, false, true);
}

void MailStore::setFolderSearchMode(bool enabled)
{
    if (enabled == m_folderSearch || !m_workspaceMailbox || !m_folderPagingEnabled
        || m_folderPagingUnsupported || isDraftsFolder(m_folderId)
        || (enabled && !m_scopedPage))
        return;
    m_folderSearch = enabled;
    m_pageIndex = 0;
    m_pageWasAppended = false; // #1399: retire the flag with the cursors
    m_pageCursors = {QByteArray{}};
    m_pageNext.clear();
    loadMessages(false, true);
}

void MailStore::invalidateFolderPages()
{
    m_pageCache.clear();
    m_pageCacheOrder.clear();
    m_pageCursors = {QByteArray{}};
    m_pageIndex = 0;
    // #1399 exordy: a successful batch resets the index BEFORE its refresh
    // publishes the replacement page, and QML may consume the page-number
    // change while the append flag is still set - the guard would then skip
    // the clear and the replacement (same index) never re-notifies. Retire
    // the flag together with the cursors it belongs to.
    m_pageWasAppended = false;
    m_pageNext.clear();
    m_skipPageCache = true;
    if (m_cache)
        m_cache->invalidate(m_cache->lease(), NativeCache::Kind::MailPage);
}

std::optional<QVariantList> MailStore::folderPageRows(const QJsonArray &rows,
    const QString &folder, const QString &account, bool summary) const
{
    QVariantList result;
    QSet<QString> seen;
    if (rows.size() > FolderPageSize)
        return std::nullopt;
    for (const auto &value : rows) {
        const auto row = value.toObject();
        const auto uuid = row.value("uuid").toString();
        const auto external = row.value("external_account_uuid");
        if (!isUuid(uuid) || seen.contains(uuid) || m_project.isEmpty()
            || row.value("project_id").toString() != m_project
            || row.value("folder_uuid").toString() != folder
            || external.toString() != account
            || (!external.isNull() && !external.isUndefined() && !isUuid(account)))
            return std::nullopt;
        seen.insert(uuid);
        auto display = workspaceMessage(row);
        if (summary)
            display.insert(QStringLiteral("cachedSummary"), true);
        result.append(display);
    }
    return result;
}

void MailStore::publishFolderPage(QVariantList rows, int index, const QByteArray &next, bool fresh)
{
    if (index + 1 < m_pageCursors.size() && m_pageCursors.at(index + 1) != next)
        m_pageCursors.resize(index + 1);
    if (!next.isEmpty() && m_pageCursors.size() == index + 1)
        m_pageCursors.append(next);
    m_pageIndex = index;
    m_pageNext = next;
    m_scopedPage = true;
    m_messages = std::move(rows);
    m_state = QStringLiteral("ready");
    // #1368: a replacing publish resets the page top - only an append keeps
    // the reading position, so the flag must not survive a replace.
    m_pageWasAppended = false;
    if (selectedWorkspaceMessage().isEmpty())
        m_selectedMessage.clear();
    if (fresh) {
        m_pagePending = false;
        m_refreshStaleFolders.remove(m_folderId);
        m_pageError.clear();
    }
    emit mailChanged();
}

// #1368: continuation publish. Rows already listed stay listed; the fetched
// batch lands below them (deduped by uuid, server markers do not overlap but
// a duplicate row must never double-render). Cursor bookkeeping matches
// publishFolderPage so Next/Prev keep addressing real pages.
void MailStore::appendFolderPage(QVariantList rows, int index, const QByteArray &next)
{
    QSet<QString> seen;
    for (const auto &row : m_messages)
        seen.insert(row.toMap().value(QStringLiteral("uuid")).toString());
    for (const auto &row : rows) {
        const auto uuid = row.toMap().value(QStringLiteral("uuid")).toString();
        if (seen.contains(uuid))
            continue;
        seen.insert(uuid);
        m_messages.append(row);
    }
    if (index + 1 < m_pageCursors.size() && m_pageCursors.at(index + 1) != next)
        m_pageCursors.resize(index + 1);
    if (!next.isEmpty() && m_pageCursors.size() == index + 1)
        m_pageCursors.append(next);
    m_pageIndex = index;
    m_pageNext = next;
    m_pageWasAppended = true;
    m_pagePending = false;
    m_refreshStaleFolders.remove(m_folderId);
    m_pageError.clear();
    emit mailChanged();
}

bool MailStore::loadFolderPage(quint64 token, int index, bool allowSnapshot, bool navigation,
                               bool append)
{
    const auto row = std::find_if(m_folders.cbegin(), m_folders.cend(),
        [this](const QVariant &candidate) { return candidate.toMap().value("id") == m_folderId; });
    if (row == m_folders.cend() || index < 0 || index >= m_pageCursors.size())
        return false;
    const auto folder = m_folderId;
    const auto account = row->toMap().value("account").toString();
    const auto marker = m_pageCursors.at(index);
    const auto memoryKey = folder + QLatin1Char('|') + account + QLatin1Char('|') + QString::fromUtf8(marker);
    const NativeCache::Key cacheKey{NativeCache::Kind::MailPage, folder, account, marker};
    const QPointer<NativeCacheService> cache = m_cache;
    const auto lease = cache ? cache->lease() : NativeCache::Lease{};
    const auto skip = std::exchange(m_skipPageCache, false);
    const auto memory = m_pageCache.constFind(memoryKey);
    m_pagePending = true;
    m_pageError.clear();
    if (navigation)
        m_selectedMessage.clear();
    // #1368: an append keeps the rows on screen and the ready state - no
    // snapshot publish, no loading flash; only the network reply extends the
    // list. The pending marker below is what paints the continuation row.
    const bool warm = !append && !skip && memory != m_pageCache.cend()
        && (allowSnapshot || m_state != QStringLiteral("ready"));
    if (warm)
        publishFolderPage(memory->rows, index, memory->next, false);
    else {
        if (!append && !navigation && (!allowSnapshot || !m_scopedPage)) {
            if (!m_scopedPage)
                m_messages.clear();
            m_state = QStringLiteral("loading");
        }
        emit mailChanged();
    }
    if (token != m_requestToken)
        return true;
    const QPointer<MailStore> self(this);
    if (cache && !lease.owner.isEmpty() && !warm && !skip && !append
        && (allowSnapshot || !navigation))
        cache->get(lease, cacheKey, this,
            [self, token, folder, account, index, marker, navigation](std::optional<NativeCache::Entry> entry) {
                if (!self || !entry || self->m_requestToken != token || !self->m_pagePending
                    || self->m_folderId != folder || (entry->nextMarker == marker && !marker.isEmpty()))
                    return;
                // Do not overwrite a full body page currently on screen with disk headers.
                if (!navigation && self->m_state == QStringLiteral("ready") && self->m_scopedPage
                    && self->m_pageIndex == index)
                    return;
                if (auto rows = self->folderPageRows(entry->rows, folder, account, true))
                    self->publishFolderPage(std::move(*rows), index, entry->nextMarker, false);
            });

    QUrlQuery query{{QStringLiteral("folder_uuid"), folder},
                    {QStringLiteral("page_limit"), QString::number(FolderPageSize)}};
    if (!marker.isEmpty())
        query.addQueryItem(QStringLiteral("page_marker"), QString::fromUtf8(marker));
    m_api->request("GET", QStringLiteral("/api/workspace/v1/mail/messages/"), {}, query,
        [self, cache, lease, cacheKey, token, folder, account, index, marker, memoryKey,
         navigation, append](const ApiResult &result) {
            if (!self || self->m_requestToken != token || self->m_folderId != folder)
                return;
            std::optional<QVariantList> rows;
            if (result.ok() && result.data.isArray())
                rows = self->folderPageRows(result.data.toArray(), folder, account, false);
            const bool legacy = index == 0
                && (result.status == 400 || result.status == 422 || (result.ok() && result.data.isArray() && !rows));
            if (legacy) {
                self->m_folderPagingUnsupported = true;
                self->m_pagePending = false;
                self->m_scopedPage = false;
                self->m_pageIndex = 0;
                self->m_pageWasAppended = false; // #1399: retire with cursors
                self->loadMessages(true, false);
                return;
            }
            const auto next = result.nextMarker;
            const bool invalidCursor = !next.isEmpty()
                && (!isUuid(QString::fromUtf8(next)) || next == marker
                    || self->m_pageCursors.mid(0, index + 1).contains(next));
            if (!rows || invalidCursor) {
                self->m_pagePending = false;
                if (result.status == 401 || result.status == 403 || (index == 0 && result.status == 404)) {
                    self->invalidateFolderPages();
                    self->m_messages.clear();
                    self->m_selectedMessage.clear();
                    self->m_state = QStringLiteral("error");
                } else if (self->m_state == QStringLiteral("ready")) {
                    if (navigation) {
                        self->m_pageError = tr("Could not load this page. Refresh the folder and try again.");
                        // Restart from page one when the server no longer recognizes a cursor.
                        if (result.status == 400 || result.status == 404 || result.status == 422 || invalidCursor)
                            self->m_pageNext.clear();
                    } else {
                        self->m_refreshStaleFolders.insert(folder);
                    }
                } else {
                    self->m_messages.clear();
                    self->m_state = QStringLiteral("error");
                }
                emit self->mailChanged();
                return;
            }
            if (cache && !lease.owner.isEmpty())
                cache->put(lease, cacheKey, result.data.toArray(), next);
            // Bound full-bodied in-memory pages separately from the durable header-only cache.
            const auto bytes = QJsonDocument(result.data.toArray()).toJson(QJsonDocument::Compact).size();
            if (bytes <= 2 * 1024 * 1024) {
                self->m_pageCache.insert(memoryKey, CachedFolderPage{*rows, next});
                self->m_pageCacheOrder.removeAll(memoryKey);
                self->m_pageCacheOrder.append(memoryKey);
                while (self->m_pageCacheOrder.size() > 10)
                    self->m_pageCache.remove(self->m_pageCacheOrder.takeFirst());
            } else {
                self->m_pageCache.remove(memoryKey);
                self->m_pageCacheOrder.removeAll(memoryKey);
            }
            if (append)
                self->appendFolderPage(std::move(*rows), index, next);
            else
                self->publishFolderPage(std::move(*rows), index, next, true);
        });
    return true;
}

void MailStore::loadMessages(bool preserveSelection, bool allowSnapshot)
{
    const quint64 token = ++m_requestToken;
    m_listTruncated = false;
    // #1055 exordy finding 4737126270: on the drafts folder this traversal
    // itself settles the outage verdict (it is raised on failure, cleared on
    // a complete traversal), so an eager reset here would publish the folder
    // as complete while the traversal is pending. Other folders get no
    // drafts request that could settle a stale verdict - clear there.
    if (!isDraftsFolder(m_folderId))
        m_draftsUnavailable = false;
    if (!preserveSelection)
        m_selectedMessage.clear();
    // Full-folder filtering is explicitly requested, never part of initial paint.
    if (m_workspaceMailbox && m_folderSearch) {
        m_pagePending = false;
        m_scopedPage = false;
        m_state = QStringLiteral("loading");
        emit mailChanged();
        if (token == m_requestToken)
            loadWorkspacePage(false, token, {}, {}, {}, false, false, m_folderId);
        return;
    }
    if (m_workspaceMailbox && m_folderPagingEnabled && !m_folderPagingUnsupported
        && !isDraftsFolder(m_folderId) && loadFolderPage(token, m_pageIndex, allowSnapshot))
        return;
    m_pagePending = m_scopedPage = false;
    m_pageNext.clear();
    const auto cached = allowSnapshot ? m_folderSnapshots.constFind(m_folderId)
                                      : m_folderSnapshots.constEnd();
    if (m_workspaceMailbox && cached != m_folderSnapshots.constEnd()) {
        m_messages = cached->rows;
        m_listTruncated = cached->truncated;
        m_state = QStringLiteral("ready");
        emit mailChanged();
        if (token == m_requestToken)
            loadWorkspacePage(false, token, {}, {}, {}, true, false,
                m_folderPagingEnabled && !m_folderPagingUnsupported && isDraftsFolder(m_folderId)
                    ? m_folderId : QString{});
        return;
    }
    m_state = QStringLiteral("loading");
    emit mailChanged();
    if (token != m_requestToken)
        return;
    if (m_workspaceMailbox) {
        loadWorkspacePage(false, token, {}, {}, {}, false, false,
            m_folderPagingEnabled && !m_folderPagingUnsupported && isDraftsFolder(m_folderId)
                ? m_folderId : QString{});
        return;
    }
    QPointer<MailStore> self(this);
    const QString folder = m_folderId;
    m_api->request("GET",
                   QStringLiteral("/api/workspace/v1/messenger/mail/messages"),
                   QJsonValue(),
                   QUrlQuery{{QStringLiteral("folder"), folder}},
                   [self, token, folder](const ApiResult &result) {
        if (!self || token != self->m_requestToken)
            return;
        if (mailEndpointsAbsent(result.status) && self->m_sampleMode) {
            // Only a deployment whose folders endpoint was missing too may
            // show sample messages; mixing sample rows under server folders
            // would fabricate mailbox content (finding 4712650373).
            if (self->m_folderId != folder)
                return;
            self->m_messages = sampleMessages(folder);
            self->m_sampleMessages = true;
            self->m_state = QStringLiteral("ready");
            emit self->mailChanged();
            return;
        }
        if (result.status != 200 || !result.data.isObject()) {
            self->m_messages.clear();
            self->m_sampleMessages = false;
            self->m_state = QStringLiteral("error");
            emit self->mailChanged();
            return;
        }
        QVariantList messages;
        const auto array = result.data.toObject().value(QStringLiteral("messages")).toArray();
        for (const auto &value : array) {
            const auto object = value.toObject();
            QStringList recipients;
            const auto addresses = object.value(QStringLiteral("recipients")).toArray();
            for (const auto &address : addresses) {
                if (address.isString())
                    recipients.append(address.toString());
            }
            QVariantMap row{
                {QStringLiteral("uuid"), object.value(QStringLiteral("uuid")).toString()},
                {QStringLiteral("sender"), object.value(QStringLiteral("sender")).toString()},
                {QStringLiteral("subject"), object.value(QStringLiteral("subject")).toString()},
                {QStringLiteral("recipients"), recipients},
                {QStringLiteral("date"), object.value(QStringLiteral("date")).toString()},
                {QStringLiteral("snippet"), object.value(QStringLiteral("snippet")).toString()},
                {QStringLiteral("time"), object.value(QStringLiteral("time")).toString()},
                {QStringLiteral("unread"), object.value(QStringLiteral("unread")).toBool()}};
            const auto body = object.value(QStringLiteral("body"));
            if (body.isString())
                row.insert(QStringLiteral("body"), body.toString());
            messages.append(row);
        }
        // A reply that raced a folder switch would list the wrong folder's
        // rows; re-checking the folder keeps the list consistent with the
        // sidebar selection even when the token check passed.
        if (self->m_folderId != folder)
            return;
        self->m_messages = messages;
        self->m_sampleMessages = false;
        self->m_state = QStringLiteral("ready");
        emit self->mailChanged();
    });
}

// #1256: dormant outgoing attempts ledger (docs/NATIVE_DESKTOP_MAIL_OUTBOX.md).
// Everything below is local state only - the send wire API round will drive the
// real transitions - mirroring the reference mail-outgoing.model.ts selection
// and guard contract (@ad280b0).
QVariantList MailStore::outboxItems(const QString &accountUuid) const
{
    QList<const OutgoingAttempt *> visible;
    visible.reserve(m_outgoing.size());
    for (const auto &attempt : m_outgoing) {
        if (attempt.accountUuid != accountUuid || attempt.status == QStringLiteral("sent"))
            continue;
        visible.append(&attempt);
    }
    std::sort(visible.begin(), visible.end(), [](const OutgoingAttempt *left, const OutgoingAttempt *right) {
        const bool leftAttention = outboxNeedsAttention(left->status);
        const bool rightAttention = outboxNeedsAttention(right->status);
        if (leftAttention != rightAttention)
            return leftAttention;
        if (left->updatedAt != right->updatedAt)
            return left->updatedAt > right->updatedAt;
        return left->uuid < right->uuid;
    });
    QVariantList rows;
    rows.reserve(visible.size());
    for (const auto *attempt : visible) {
        rows.append(QVariantMap{
            {QStringLiteral("uuid"), attempt->uuid},
            {QStringLiteral("account"), attempt->accountUuid},
            {QStringLiteral("subject"), attempt->subjectNull
                ? QVariant() : QVariant(attempt->subject)},
            {QStringLiteral("status"), attempt->status},
            {QStringLiteral("needsAttention"), outboxNeedsAttention(attempt->status)},
            {QStringLiteral("updatedAt"), attempt->updatedAt.toString(Qt::ISODate)},
        });
    }
    return rows;
}

int MailStore::outboxAttentionCount(const QString &accountUuid) const
{
    int count = 0;
    for (const auto &attempt : m_outgoing)
        if (attempt.accountUuid == accountUuid && outboxNeedsAttention(attempt.status))
            ++count;
    return count;
}

bool MailStore::retryOutgoingAttempt(const QString &uuid)
{
    for (auto &attempt : m_outgoing) {
        if (attempt.uuid != uuid)
            continue;
        // Reference retrySend guard: only a retryable attempt may retry.
        if (attempt.status != QStringLiteral("retryable"))
            return false;
        attempt.status = QStringLiteral("prepared");
        attempt.updatedAt = QDateTime::currentDateTimeUtc();
        emit mailChanged();
        // #1372: a retry is a real transition; "prepared" itself carries no
        // toast (the QML map only reacts to the four contract statuses).
        emit outgoingAttemptTransitioned(uuid, attempt.accountUuid,
                                         QStringLiteral("retryable"), QStringLiteral("prepared"));
        return true;
    }
    return false;
}

bool MailStore::copyFailedOutgoingAttempt(const QString &uuid)
{
    for (auto &attempt : m_outgoing) {
        if (attempt.uuid != uuid)
            continue;
        // Reference copyFailedMessage guard: only a failed attempt copies.
        // The draft copy itself arrives with the send API round; the guard
        // is the contract for now.
        return attempt.status == QStringLiteral("failed");
    }
    return false;
}

void MailStore::seedOutgoingAttemptForTest(const QVariantMap &row)
{
    const auto uuid = row.value(QStringLiteral("uuid")).toString();
    if (uuid.isEmpty())
        return;
    for (auto &attempt : m_outgoing) {
        if (attempt.uuid != uuid)
            continue;
        // #1372: capture the pre-write status so a real transition can be
        // announced after the ledger settles; the insert branch below has no
        // previous status and stays silent by contract.
        const auto previousStatus = attempt.status;
        attempt.subjectNull = !row.contains(QStringLiteral("subject"));
        attempt.subject = row.value(QStringLiteral("subject")).toString();
        attempt.status = row.value(QStringLiteral("status"), attempt.status).toString();
        attempt.accountUuid = row.value(QStringLiteral("account"), attempt.accountUuid).toString();
        if (row.contains(QStringLiteral("updatedAt")))
            attempt.updatedAt = QDateTime::fromString(row.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
        emit mailChanged();
        if (!previousStatus.isEmpty() && previousStatus != attempt.status)
            emit outgoingAttemptTransitioned(uuid, attempt.accountUuid,
                                             previousStatus, attempt.status);
        return;
    }
    // A caller-supplied updatedAt is the single source of truth on BOTH
    // branches (Bug #1337): seeding on the insert branch used to ignore it,
    // so pinned ledger ordering silently rode on wall-clock insert drift.
    QDateTime seededAt = QDateTime::currentDateTimeUtc();
    if (row.contains(QStringLiteral("updatedAt"))) {
        const QDateTime supplied = QDateTime::fromString(
            row.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
        if (supplied.isValid())
            seededAt = supplied;
    }
    m_outgoing.append(OutgoingAttempt{
        uuid,
        row.value(QStringLiteral("account")).toString(),
        row.value(QStringLiteral("subject")).toString(),
        !row.contains(QStringLiteral("subject")),
        row.value(QStringLiteral("status")).toString(),
        seededAt,
    });
    emit mailChanged();
}

void MailStore::clearOutgoingAttemptsForTest()
{
    m_outgoing.clear();
    emit mailChanged();
}

} // namespace workspace
