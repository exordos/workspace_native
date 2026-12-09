#pragma once

#include <QList>
#include <QPointer>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVariantList>

#include <functional>
#include <memory>

#include "heif-preview.h"

class QTimer;

class QTemporaryDir;

namespace workspace {

struct FileResult;
class FileClient;
class NativeController;
class NativeMarkdown;

// Media viewer session state (docs/NATIVE_DESKTOP_MEDIA_VIEWER.md): a snapshot
// of image slots collected from the rendered message rows, mirroring the
// reference collection contract (markdown rows only, document order, deduped
// by file uuid keeping the first occurrence). Each slot stages its full-size
// bytes through the authenticated FileClient pipeline into a per-session
// temporary directory that is removed when the session closes.
class MediaViewerModel final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ open NOTIFY mediaViewerChanged)
    Q_PROPERTY(QVariantList items READ items NOTIFY mediaViewerChanged)
    Q_PROPERTY(int index READ index NOTIFY mediaViewerChanged)
    Q_PROPERTY(int count READ count NOTIFY mediaViewerChanged)
    Q_PROPERTY(bool canPrev READ canPrev NOTIFY mediaViewerChanged)
    Q_PROPERTY(bool canNext READ canNext NOTIFY mediaViewerChanged)
public:
    explicit MediaViewerModel(NativeController *controller, QObject *parent = nullptr);
    ~MediaViewerModel() override;

    bool open() const { return m_open; }
    int index() const { return m_index; }
    int count() const { return m_slots.size(); }
    bool canPrev() const { return m_index > 0; }
    bool canNext() const { return m_index + 1 < m_slots.size(); }
    QVariantList items() const;

    // Owned elsewhere; attached alongside the controller's useFiles().
    void setFileClient(FileClient *files);

    // Test seams mirroring MessageImages' decode gate (#670 finding 2): the
    // gate stalls the serial HEIC render, the timeout shortens the render
    // watchdog. Neither changes behaviour with defaults installed.
    static void setHeifRenderGateForTests(std::function<void()> gate);
    void setHeifRenderTimeoutMsForTests(int ms);
    // #670 re-review round: a queued HEIC render is bounded separately from
    // the per-render watchdog, because the watchdog cannot kill the serial
    // worker: a render stuck mid-decode must not strand later slots in
    // loading forever. Neither knob changes behaviour with defaults installed.
    void setHeifQueueTimeoutMsForTests(int ms);

    // Returns false (viewer untouched) when there is no image slot or the
    // requested file is not part of the collected gallery.
    Q_INVOKABLE bool openFromMessages(const QVariantList &messages, const QString &fileUuid);
    Q_INVOKABLE void goTo(int index);
    Q_INVOKABLE void next();
    Q_INVOKABLE void prev();
    Q_INVOKABLE void close();
    // Issue #79: toolbar copy for image slots
    // (docs/NATIVE_DESKTOP_CLIPBOARD_IMAGE.md).
    Q_INVOKABLE bool copyCurrentImage();
    // Red test stub (issue #203): body intentionally empty until the
    // reference replace contract is implemented.
    Q_INVOKABLE void markSlotDisplayError(int index);
    // Issue #731: actionable retry for a failed attachment fetch (the bar the
    // reference gives its users through the browser's own reload affordance).
    // Only a load-error slot (bytes that never arrived) resets to loading and
    // re-dispatches the download; a display-error slot keeps the reference's
    // replace-item behaviour (the file stays download-only).
    Q_INVOKABLE void retrySlot(int index);

signals:
    void mediaViewerChanged();

private:
    struct Slot {
        QString uuid;
        QString kind;  // "image" | "video" (media-viewer.types.ts:8)
        QString state; // "loading" | "ready" | "load-error" | "display-error" (types.ts:9)
        QString url;   // file:// URL of the staged full-size bytes once ready
        QString name;  // server-provided file name once metadata resolved
        quint64 operation = 0;
        bool started = false; // video slots other than the opened one load lazily
        // Issue #1157 (part of #1101): identity of the encrypted source behind
        // an entry (reference encryptedSource { streamUuid, keyUuid },
        // workspace_ui 9c27376 workspace-message-list-media.lib.ts:75-80).
        // Empty for plain-chat entries; #1158 subscribes invalidation on them.
        QString keyUuid;
        QString streamUuid;
        // Identity of the message row that contributed this entry. The
        // transient grace is ROW-scoped: a sibling row sharing the slot's key
        // proves nothing about a vanished source row.
        QString sourceRowUuid;
        // #670 finding 2: the HEIC render wait is bounded like the reference
        // decode timeout; a stalled serial render settles display-error and a
        // late render is discarded by the existing fences.
        QTimer *renderTimer = nullptr;
        bool renderPending = false;
        // #670 re-review round: the wait for the serial worker to even TAKE
        // this render is bounded on its own (the render watchdog only starts
        // at worker start and the worker can be stuck inside an earlier job).
        // Round 3 (finding 4656047886): the bound is a model-level worker-stall
        // clock re-armed by every worker start, so a merely QUEUED (healthy)
        // render never expires before its turn; queuePending marks membership.
        bool queuePending = false;
    };

    void closeSession();
    // An encrypted entry lives while a live row presents the decrypted
    // contribution matching the slot's own (file, key) pair, or while the
    // slot's OWN source row still sits mid-preparation (preparing/unavailable)
    // under the slot's key AND the vault confirms the key material
    // (NativeController::chatKeyPresence). The state alone is not proof:
    // "unavailable" also marks a REJECTED preparation window and persists
    // while the window stands - and a sibling row sharing the slot's key but
    // not its identity must not carry the slot: only the
    // contributing row's live presence grants grace. A confirmed
    // loss - the row vanished from the live page, the projection settled on
    // locked/missing/error, or the vault positively lacks the slot's key -
    // clears the decrypted projection for good; the gallery then retires the
    // whole session instead of splicing slots, which would desynchronize the
    // index-keyed in-flight download fences.
    void retireRevokedEncryptedEntries();
    void startSlot(int slot);
    void startPendingSlot(int slot);
    void slotDownloaded(int slot, quint64 generation, const FileResult &result);
    void heifRendered(int slot, quint64 generation, const QString &displayPath);
    void renderStarted(int slot, quint64 generation);
    void armHeifRenderWatchdog(int slot);
    void cancelRenderWatchdog(Slot &slot);
    void heifRenderTimeoutExpired(QTimer *timer, int slot, quint64 generation);
    void armHeifQueueWatchdog(int slot);
    void cancelRenderQueueWatchdog(Slot &slot);
    void rearmQueueStallClock();
    void heifQueueStallExpired();
    QPointer<NativeController> m_controller;
    QPointer<FileClient> m_files;
    std::unique_ptr<NativeMarkdown> m_markdown;
    std::unique_ptr<QTemporaryDir> m_directory;
    QList<Slot> m_slots;
    bool m_open = false;
    int m_index = 0;
    quint64 m_generation = 0;
    QString m_ownerKey, m_stream, m_topic;
    bool m_authenticated = false;
    // Issue #638 sec 4.2: image slots whose staged bytes are HEIC get their
    // display render decoded on a dedicated worker thread (QML Image cannot
    // read ISO-BMFF); results are fenced by m_generation like the downloads.
    QThread *m_decodeThread = nullptr;
    QPointer<QObject> m_decoder;
    // #688: a serial libheif decode cannot be interrupted mid-call, so the
    // destructor waits at most this bound for the worker and then abandons
    // it (intentional leak of the hung thread and its owned buffers, the
    // #670 watchdog accounting precedent applied to shutdown).
    static constexpr int kDecodeShutdownBoundMs = 2000;
    int m_renderTimeoutMs = kHeifDecodeTimeoutMs; // #670 finding 2
    // Queue bound (#670 re-review round 3): the maximum time the serial worker
    // may go without STARTING any render while slots wait in the queue. Every
    // worker start re-arms it, so a healthy gallery whose full drain exceeds
    // the bound keeps every slot; only a stalled worker expires the queued
    // ones (deliberately larger than the per-render bound).
    int m_queueTimeoutMs = kHeifDecodeTimeoutMs * 4; // #670 re-review round
    QTimer *m_queueStallTimer = nullptr; // model-level, armed while queuePending slots exist
    bool m_stopping = false;
    Q_SIGNAL void heifRenderRequested(int slot, quint64 generation, const QString &path,
        const QString &outPath);
};

} // namespace workspace
