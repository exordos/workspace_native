#pragma once

#include <QHash>
#include <QObject>
#include <QQueue>
#include <QVariantMap>
#include <functional>

namespace workspace {

// Qt's document parser is used with raw HTML disabled. Rendering never loads a
// resource; attachments are resolved separately through the authenticated API.
class NativeMarkdown final : public QObject {
    Q_OBJECT
public:
    explicit NativeMarkdown(QObject *parent = nullptr) : QObject(parent) {}
    // hideMedia drops every image/video reference from the rendered document
    // (reference hiddenWorkspaceMediaFileUuids, issue #217): the body keeps its
    // text and loses the media label the renderer would otherwise print.
    Q_INVOKABLE QVariantMap render(const QString &markdown, bool hideMedia = false);
    Q_INVOKABLE QVariantMap renderMessage(const QString &markdown, bool hideMedia, const QStringList &opened);
    // Only a mounted message supplies a resolver. Protected output bypasses the shared cache.
    using SecretResolver = std::function<QVariantMap(const QString &target, const QString &occurrence)>;
    QVariantMap renderProtected(const QString &body, const QStringList &opened, const SecretResolver &resolver);
    static bool mayContainSpoilers(const QString &markdown);
    // #1596 review round 2 (PR #1600 finding r4913273111): with localeNeutralLabels the
    // protected-fragment placeholder prints as a locale-neutral sentinel instead of the
    // translated label. Sidebar row previews memoize rendered text (m_rowPreviews), and a
    // memo must never bake in the language it was stored with: the row projection swaps
    // this sentinel back to the current tr() label at read time, the same
    // identity-vs-text rule the previewSender and the sticker label follow.
    // #1596 review round 3 (findings r4913566670 / r4913635827): a single private-use code
    // point can also arrive in user content (poll questions, literal markdown text), so the
    // marker is a two-unit token (U+E110 U+E110) while a user-supplied U+E110 is escaped as
    // (U+E110 U+E111). The escape runs where text ENTERS the render document (the renderBody
    // insertion seam, after HTML entity decoding, so numeric references that decode to U+E110
    // are neutralised too - round 5, finding r4914847245); producers that bypass the renderer
    // (poll snapshots) escape via escapeLocaleNeutralLiterals before storing, and the
    // projection decodes the pairs in that order.
    static QString localeNeutralSecretToken();
    static QString localeNeutralLiteralEscape();
    // #1596 review round 7 (PR #1600 finding r4915653619): an image with EMPTY alt text is
    // labelled by the renderer itself (tr("Image")), so a locale-neutral memo stores this
    // distinct two-unit token (U+E110 U+E112) instead of the translated label; the row
    // projection translates it at read time. A user-supplied U+E110 is always escaped to
    // (U+E110 U+E111), so user content can never spell this pair either.
    static QString localeNeutralImageToken();
    // #1596 review round 8 (PR #1600): the size-limit fallback placeholder handed
    // to a memoizing preview producer, so the localized label resolves at read
    // time like every other protected label.
    static QString localeNeutralSizeToken();
    static QString escapeLocaleNeutralLiterals(const QString &text);
    QVariantMap renderPreview(const QString &markdown, bool hideMedia = false,
                              bool localeNeutralLabels = false);
    Q_INVOKABLE QVariantMap reference(const QString &target) const;
    Q_INVOKABLE bool openExternal(const QString &target) const;
    // Workspace image/video references found in a message body in document
    // order (media gallery collection, docs/NATIVE_DESKTOP_MEDIA_VIEWER_VIDEO.md).
    QVariantList mediaReferences(const QString &markdown) const;
    // Session-local edit inventory; verbatim source survives extraction/save.
    QVariantMap editContent(const QString &markdown) const;
    QString removeEditAttachment(const QString &markdown, const QString &attachment) const;
    static QVariantList updateEditAttachments(const QString &markdown, const QVariantList &attachments);
    static QStringList missingAttachmentLinks(const QString &markdown, const QStringList &links);
    // #1118 (docs/NATIVE_DESKTOP_STICKER_MESSAGES.md): when the WHOLE message
    // content is `![sticker](urn:sticker:<uuid>)` (case-insensitive, after
    // trimming) return the lowercased Workspace UUID; otherwise an empty
    // string. Mirrors the reference parseStickerFromContent + parseStickerUrn
    // + isWorkspaceUuid chain in sticker.api.ts at workspace_ui 593a1206:
    // the urn id must be a canonical UUID, inner whitespace fails the id
    // check, and a non-UUID id never resolves.
    static QString stickerReference(const QString &content);
    static bool startsWithParagraph(const QString &markdown, const QString &paragraph);
    static QString prependEditAttachments(const QString &markdown, const QVariantList &attachments);
    // #1117 (sticker.api.ts:7-13,34 at workspace_ui 593a1206): canonical
    // standalone sticker markdown from a catalog uuid; empty on a bad id.
    static QString buildStickerMarkdown(const QString &stickerUuid);
    // #1117 draft guard (sticker.api.ts:45-47): loose anywhere match, the id
    // shape is deliberately NOT validated so a malformed token still blocks.
    static bool containsStickerReference(const QString &content);
    // #1075: witness counting the character visits of the mention-label entity
    // decoder. The wall-clock budget that used to guard the linear decode flaked
    // under CI parallel load, so the test pins the scan's work count instead.
    // Production overhead is one increment per visited character.
    static quint64 entityDecoderScanStepsForTest();
    static void resetEntityDecoderScanStepsForTest();

private:
    static quint64 s_entityDecoderScanSteps;
    QVariantMap renderBody(QString markdown, bool hideMedia, const QStringList &opened, bool expandAll, const SecretResolver &resolver = {}, bool localeNeutralLabels = false);
    QHash<QString, QVariantMap> m_cache;
    QQueue<QString> m_order;
};

}
