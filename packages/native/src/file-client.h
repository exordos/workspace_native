#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSize>
#include <QString>

#include <functional>
#include <memory>

namespace workspace {

class ApiClient;

enum class FileKind { File, Image, Video };

struct FileMetadata {
    QString uuid;
    QString streamUuid;
    QString name;
    QString contentType;
    qint64 sizeBytes = 0;
    QByteArray sha256; // Empty when the server supplies no digest.
    QSize dimensions;

    FileKind kind() const;
    // Reference buildWorkspaceComposerAttachmentMetadata (e0194ff): an
    // isHeicAttachment(name, content_type) forces urnType "image" even when
    // the MIME is absent or a binary placeholder, and skips the local
    // dimension probe, so a HEIC urn never carries w/h.
    bool heicAttachment() const;
    FileKind urnKind() const;
    QString urn() const;
};

// #1364 (recurrence pin): context-free verdict codes for local upload
// validation failures. The localized display text that validateUpload returns
// (or that a FileResult::error carries) belongs to FileClient's translation
// context AT CAPTURE TIME, while the controller classification seam re-evaluates
// the same text at splice time; under shard load the two evaluation points can
// observe different catalog states, and any branch selection keyed on localized
// string equality can flip to the generic fallback. Classification must key on
// these codes, which carry the verdict independent of any translation state.
enum class FileValidationCode : int { None = 0, SizeOrStream, BadName, Unreadable, ImageMismatch };

struct FileResult {
    FileMetadata metadata;
    QString path;
    QString error;
    int status = 0;
    FileValidationCode validationCode = FileValidationCode::None; // Set on local validation failures only.
    bool checksumVerified = false;
    QByteArray bytes; // Success-only downloadBytes result; path stays empty.
    // Download responses may carry a Content-Disposition filename (RFC 6266);
    // it takes precedence over the stored metadata name on save (#1241).
    QString dispositionName;

    bool ok() const { return status >= 200 && status < 300 && error.isEmpty(); }
};

struct FileTransferLimits {
    // Matches the existing desktop composer's upload policy, not a backend limit.
    qint64 uploadBytes = 25 * 1024 * 1024;
    qsizetype metadataBytes = 1024 * 1024;
    int timeoutMs = 300'000;
    qint64 memoryDownloadBytes = 25 * 1024 * 1024;
};

class FileClient final : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(const FileResult &)>;
    using Progress = std::function<void(qint64 received, qint64 total)>;
    enum class DestinationMode { Replace, KeepExisting };
    static constexpr qint64 MemoryDownloadLimitBytes = 25 * 1024 * 1024;
    explicit FileClient(ApiClient *api, QObject *parent = nullptr,
                        const FileTransferLimits &limits = {});
    ~FileClient() override;

    // Local validation can complete synchronously. Cancellation completes once
    // with status 0; destruction suppresses callbacks and removes staged files.
    // Lightweight admission validation; upload rechecks its immutable snapshot
    // because the selected file can change while it is queued.
    // #1364: the optional code out-param carries the context-free verdict so the
    // controller can branch without comparing localized text (see FileValidationCode).
    static QString validateUpload(const QString &path, const QString &streamUuid, const QString &name,
                                  QString *imageName = nullptr, FileValidationCode *code = nullptr);
    // #1364: test seam - the next count validateUpload() calls behave exactly like
    // a first open that fails for a transient reason (fd pressure under bucket
    // co-runners). Lets a test pin the controller's validation retry deterministically.
    static void failNextValidationOpensForTest(int count) { s_failValidationOpensForTest = count; }
    static inline int s_failValidationOpensForTest = 0;
    // RFC 6266 relaxed parser: prefers filename* (RFC 5987 charset'lang'value)
    // over filename=; returns empty when the header carries no usable name.
    static QString contentDispositionFileName(const QString &value);
    quint64 upload(const QString &path, const QString &streamUuid, const QString &name,
                   Completion completion, Progress progress = {});
    quint64 download(const QString &uuid, const QString &destination, Completion completion,
                     Progress progress = {}, DestinationMode mode = DestinationMode::Replace);
    // Fixed memory cap; metadata and the streamed body must both fit. No disk staging.
    quint64 downloadBytes(const QString &uuid, Completion completion);
    void cancel(quint64 operation);
    void cancelAll();

private:
    struct Operation;
    quint64 begin(Completion completion);
    void fail(quint64 operation, const QString &error, int status = 0,
              FileValidationCode verdict = FileValidationCode::None);
    void complete(quint64 operation, FileResult result);
    void startUpload(quint64 id, const QSize &dimensions = {});
    void readMetadata(quint64 operation);
    void finishMetadata(quint64 operation);
    void startDownload(quint64 operation);
    void readDownload(quint64 operation);
    void finishDownload(quint64 operation);
    bool current(quint64 operation);

    QPointer<ApiClient> m_api;
    FileTransferLimits m_limits;
    quint64 m_nextOperation = 0;
    QHash<quint64, std::shared_ptr<Operation>> m_operations;
};

} // namespace workspace
