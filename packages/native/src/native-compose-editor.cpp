#include "native-compose-editor.h"

#include <algorithm>
#include <cstring>
#include <QColor>
#include <QFont>
#include <QString>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>

namespace workspace {

namespace {

constexpr unsigned char boldBit = 1u << 0;
constexpr unsigned char italicBit = 1u << 1;
constexpr unsigned char underlineBit = 1u << 2;
constexpr unsigned char strikeBit = 1u << 3;

// #1327 slice 3 block ledger keys (reference mail-compose-toolbar.ui.tsx
// formatBlock/justify*/indent/list commands @ad280b0). The ledger lives in
// custom QTextBlockFormat properties so a split inherits and a delete drops
// without a separate rebase pass (the document owns positions).
constexpr int kStyleProp = QTextFormat::UserProperty + 1;   // 0 p, 1 h1, 2 h2, 3 h3
constexpr int kAlignProp = QTextFormat::UserProperty + 2;   // 0 left, 1 center, 2 right, 3 justify
constexpr int kIndentProp = QTextFormat::UserProperty + 3;  // explicit indent steps
constexpr int kListProp = QTextFormat::UserProperty + 4;    // 0 none, 1 numbered, 2 bulleted
constexpr int kKindProp = QTextFormat::UserProperty + 5;    // 0 none, 1 quote, 2 code
constexpr int kMaxIndent = 8;
// #1377: one indent step's rendered width on the wire. Deviation from the
// reference (mail-compose-toolbar.ui.tsx indent rides as nested blockquote,
// ad280b0): the serializer emits a margin-left pixel style instead so a
// plain <blockquote> stays an unambiguous quote-kind parse on restore.
constexpr int kIndentPixel = 24;

// mail-compose.css:203-219 @ad280b0: h1 24px, h2 20px, h3 16px, weight 600,
// line-height 1.25 and margin-bottom 8px on :is(h1,h2,h3).
constexpr int kHeadingPixelSize[4] = {0, 24, 20, 16};
constexpr qreal kHeadingBottomMargin = 8.0;
constexpr qreal kQuoteLeftMargin = 12.0; // mail-compose.css:233-237 padding-inline-start

int blockProperty(const QTextBlock &block, int key)
{
    return block.blockFormat().intProperty(key);
}

Qt::Alignment alignmentFor(int alignment)
{
    switch (alignment) {
    case 1: return Qt::AlignHCenter;
    case 2: return Qt::AlignRight;
    case 3: return Qt::AlignJustify;
    default: return Qt::AlignLeft;
    }
}

// #1327 toolbar tables (reference mail-compose-toolbar.ui.tsx FONT_SIZES /
// FONT_COLORS). Index 0 of the color table means "default" (unset, inherited).
constexpr unsigned char kColorCount = 7;
constexpr const char *kColorHex[kColorCount] = {"",       "#111111", "#ef4444",
                                                "#f97316", "#15803d", "#2563eb",
                                                "#9333ea"};
constexpr int kFontSizes[] = {10, 12, 15, 18, 24, 32, 48};

class ComposeFormatHighlighter final : public QSyntaxHighlighter
{
public:
    ComposeFormatHighlighter(QTextDocument *document,
                             const QVector<NativeComposeEditor::Span> &spans,
                             const qint64 *revision, qint64 *scanWitness)
        : QSyntaxHighlighter(document), m_spans(spans), m_revision(revision),
          m_scanWitness(scanWitness)
    {
    }

protected:
    void highlightBlock(const QString &) override
    {
        const QTextBlock block = currentBlock();
        const int blockStart = block.position();
        const int blockEnd = blockStart + block.length();
        // #1327 slice 3: block-level visuals painted through the char-format
        // channel (the layout formats are the only portable render path in
        // QQuickTextEdit). Headings: 24/20/16 px DemiBold (mail-compose.css
        // :is(h1,h2,h3)); code blocks switch to the platform monospace family.
        const int blockTextLength = block.length() - 1;
        if (blockTextLength > 0) {
            const int style = blockProperty(block, kStyleProp);
            if (style >= 1 && style <= 3) {
                QTextCharFormat heading;
                // Public QTextCharFormat has no pixel-size accessor (slice 2
                // lesson); the raw FontPixelSize property is what the engine
                // honors.
                heading.setProperty(QTextCharFormat::FontPixelSize,
                                    static_cast<qreal>(kHeadingPixelSize[style]));
                heading.setFontWeight(QFont::DemiBold);
                setFormat(0, blockTextLength, heading);
            }
            if (blockProperty(block, kKindProp) == 2) {
                QTextCharFormat code;
                code.setFontFamilies({QStringLiteral("monospace")});
                setFormat(0, blockTextLength, code);
            }
        }
        // exordy finding 4819161147: the ledger walk must not re-visit every
        // span in every block (quadratic for a long formatted draft). The
        // ledger is sorted by span start (normalize() stable-sorts it), so a
        // cursor pulls newly starting spans once, and m_active carries the
        // spans that reach across block boundaries: each span is visited
        // only in the blocks it actually overlaps. A ledger mutation (any
        // normalize() bumps the revision) or an out-of-order block restarts
        // the walk.
        if (m_seenRevision != *m_revision || blockStart < m_seqBlockStart) {
            m_active.clear();
            m_cursor = 0;
        }
        m_seenRevision = *m_revision;
        m_seqBlockStart = blockStart;
        int keep = 0;
        for (int idx : std::as_const(m_active)) {
            ++*m_scanWitness;
            if (m_spans.at(idx).start + m_spans.at(idx).length > blockStart)
                m_active[keep++] = idx;
        }
        m_active.resize(keep);
        const int count = m_spans.size();
        while (m_cursor < count && m_spans.at(m_cursor).start < blockEnd) {
            ++*m_scanWitness;
            const int idx = m_cursor++;
            const NativeComposeEditor::Span &probe = m_spans.at(idx);
            if (probe.start + probe.length > blockStart)
                m_active.append(idx);
        }
        for (int idx : std::as_const(m_active)) {
            ++*m_scanWitness;
            const NativeComposeEditor::Span &span = m_spans.at(idx);
            const int from = qMax(span.start, blockStart);
            const int to = qMin(span.start + span.length, blockEnd);
            if (from >= to)
                continue;
            QTextCharFormat format;
            if (span.flags & boldBit)
                format.setFontWeight(QFont::Bold);
            if (span.flags & italicBit)
                format.setFontItalic(true);
            if (span.flags & underlineBit)
                format.setFontUnderline(true);
            if (span.flags & strikeBit)
                format.setFontStrikeOut(true);
            if (span.color)
                format.setForeground(QColor(QString::fromLatin1(kColorHex[span.color])));
            if (span.size) {
                // Public QTextCharFormat has no pixel-size accessors; the
                // FontPixelSize property itself is honored by the text engine.
                format.setProperty(QTextCharFormat::FontPixelSize,
                                   static_cast<qreal>(span.size));
            }
            setFormat(from - blockStart, to - from, format);
        }
    }

private:
    const QVector<NativeComposeEditor::Span> &m_spans;
    const qint64 *m_revision;
    qint64 *m_scanWitness;
    // Sequential walk state: valid only while the document walks blocks in
    // ascending order at an unchanged ledger revision.
    qint64 m_seenRevision = -1;
    int m_seqBlockStart = 0;
    int m_cursor = 0;
    QVector<int> m_active;
};

} // namespace

NativeComposeEditor::~NativeComposeEditor()
{
    detach();
}

void NativeComposeEditor::attach(QQuickTextDocument *textDocument)
{
    QTextDocument *document = textDocument ? textDocument->textDocument() : nullptr;
    if (document == m_document)
        return;
    detach();
    m_document = document;
    if (!m_document)
        return;
    m_contentsConnection = connect(m_document, &QTextDocument::contentsChange,
                                   this, &NativeComposeEditor::onContentsChange);
    m_blocksConnection = connect(m_document, &QTextDocument::blockCountChanged,
                                 this, &NativeComposeEditor::applyBlockFormats);
    m_highlighter = new ComposeFormatHighlighter(m_document, m_spans,
                                                &m_ledgerRevision,
                                                &m_highlightScansForTest);
    applyBlockFormats();
}

void NativeComposeEditor::detach()
{
    if (m_document) {
        disconnect(m_contentsConnection);
        disconnect(m_blocksConnection);
        // The document owns the highlighter only while it is alive; deleting
        // it here (when it is) keeps re-attach on another document clean.
        delete m_highlighter.data();
    }
    m_highlighter = nullptr;
    m_document = nullptr;
    m_spans.clear();
    m_pending = 0;
    m_pendingColor = 0;
    m_pendingSize = 0;
}

int NativeComposeEditor::bitFor(const QString &format)
{
    if (format == QLatin1String("bold"))
        return boldBit;
    if (format == QLatin1String("italic"))
        return italicBit;
    if (format == QLatin1String("underline"))
        return underlineBit;
    if (format == QLatin1String("strikeThrough"))
        return strikeBit;
    return 0;
}

int NativeComposeEditor::spanIndexAt(int position) const
{
    ++m_spanScansForTest;
    for (int index = 0; index < m_spans.size(); ++index) {
        const Span &span = m_spans.at(index);
        if (position >= span.start && position < span.start + span.length)
            return index;
    }
    return -1;
}

unsigned char NativeComposeEditor::colorAt(int position) const
{
    const int index = spanIndexAt(position);
    return index >= 0 ? m_spans.at(index).color : 0;
}

unsigned char NativeComposeEditor::sizeAt(int position) const
{
    const int index = spanIndexAt(position);
    return index >= 0 ? m_spans.at(index).size : 0;
}

unsigned char NativeComposeEditor::flagsAt(int position) const
{
    ++m_spanScansForTest;
    for (const Span &span : m_spans) {
        if (position >= span.start && position < span.start + span.length)
            return span.flags;
    }
    return 0;
}

void NativeComposeEditor::toggle(const QString &format, int start, int end)
{
    const int bit = bitFor(format);
    if (!bit || !m_document)
        return;
    const int limit = qMax(0, m_document->characterCount() - 1);
    const int from = qBound(0, qMin(start, end), limit);
    const int to = qBound(0, qMax(start, end), limit);
    if (from == to) {
        m_pending = static_cast<unsigned char>(m_pending ^ bit);
        emit selectionFormatsChanged();
        return;
    }
    applyRange(from, to, static_cast<unsigned char>(bit));
    reformat();
    emit selectionFormatsChanged();
}

bool NativeComposeEditor::active(const QString &format, int start, int end) const
{
    const int bit = bitFor(format);
    if (!bit)
        return false;
    const int from = qMin(start, end);
    const int to = qMax(start, end);
    if (from == to)
        return (m_pending & bit) != 0;
    for (int position = from; position < to; ++position) {
        if ((flagsAt(position) & bit) == 0)
            return false;
    }
    return true;
}

void NativeComposeEditor::setSelection(int start, int end)
{
    if (m_selStart == start && m_selEnd == end)
        return;
    m_selStart = start;
    m_selEnd = end;
    emit selectionFormatsChanged();
}

bool NativeComposeEditor::activeAtBit(unsigned char bit) const
{
    if (!bit)
        return false;
    if (m_selStart < 0 || m_selEnd < 0)
        return false; // no selection published yet
    const int from = qMin(m_selStart, m_selEnd);
    const int to = qMax(m_selStart, m_selEnd);
    if (from == to)
        return (m_pending & bit) != 0;
    for (int position = from; position < to; ++position) {
        if ((flagsAt(position) & bit) == 0)
            return false;
    }
    return true;
}

bool NativeComposeEditor::boldActive() const { return activeAtBit(boldBit); }
bool NativeComposeEditor::italicActive() const { return activeAtBit(italicBit); }
bool NativeComposeEditor::underlineActive() const { return activeAtBit(underlineBit); }
bool NativeComposeEditor::strikeThroughActive() const { return activeAtBit(strikeBit); }

void NativeComposeEditor::setCaret(int position)
{
    const int index = position > 0 ? spanIndexAt(position - 1) : -1;
    if (index >= 0) {
        m_pending = m_spans.at(index).flags;
        m_pendingColor = m_spans.at(index).color;
        m_pendingSize = m_spans.at(index).size;
    } else {
        m_pending = 0;
        m_pendingColor = 0;
        m_pendingSize = 0;
    }
    emit selectionFormatsChanged();
}

void NativeComposeEditor::setForeColor(int colorIndex, int start, int end)
{
    if (!m_document || colorIndex < 0 || colorIndex >= kColorCount)
        return;
    const int limit = qMax(0, m_document->characterCount() - 1);
    const int from = qBound(0, qMin(start, end), limit);
    const int to = qBound(0, qMax(start, end), limit);
    if (from == to) {
        m_pendingColor = static_cast<unsigned char>(colorIndex);
        emit selectionFormatsChanged();
        return;
    }
    applyValueRange(from, to, &Span::color, static_cast<unsigned char>(colorIndex));
    reformat();
    emit selectionFormatsChanged();
}

void NativeComposeEditor::setFontSize(int pixelSize, int start, int end)
{
    if (!m_document)
        return;
    bool allowed = pixelSize == 0;
    for (int menuSize : kFontSizes) {
        if (pixelSize == menuSize)
            allowed = true;
    }
    if (!allowed)
        return;
    const int limit = qMax(0, m_document->characterCount() - 1);
    const int from = qBound(0, qMin(start, end), limit);
    const int to = qBound(0, qMax(start, end), limit);
    if (from == to) {
        m_pendingSize = static_cast<unsigned char>(pixelSize);
        emit selectionFormatsChanged();
        return;
    }
    applyValueRange(from, to, &Span::size, static_cast<unsigned char>(pixelSize));
    reformat();
    emit selectionFormatsChanged();
}

int NativeComposeEditor::fontSizeAt(int position) const
{
    return position >= 0 ? sizeAt(position) : 0;
}

int NativeComposeEditor::foreColorIndexAt(int position) const
{
    return position >= 0 ? colorAt(position) : 0;
}

void NativeComposeEditor::applyValueRange(int start, int end, unsigned char Span::*field,
                                          unsigned char value)
{
    // Split every existing span at the range borders and ASSIGN the field on
    // the inner piece (the reference execCommand replaces just that attribute);
    // neighbours keep every other attribute untouched.
    QVector<Span> pieces;
    pieces.reserve(m_spans.size() + 2);
    for (const Span &span : m_spans) {
        const int spanEnd = span.start + span.length;
        if (spanEnd <= start || span.start >= end) {
            pieces.append(span);
            continue;
        }
        if (span.start < start) {
            Span left = span;
            left.length = start - span.start;
            pieces.append(left);
        }
        Span inner = span;
        inner.start = qMax(span.start, start);
        inner.length = qMin(spanEnd, end) - inner.start;
        inner.*field = value;
        pieces.append(inner);
        if (spanEnd > end) {
            Span right = span;
            right.start = end;
            right.length = spanEnd - end;
            pieces.append(right);
        }
    }
    // Positions inside [start, end) that no span covers gain a plain span
    // carrying only the requested attribute.
    int cursor = start;
    std::stable_sort(pieces.begin(), pieces.end(),
                     [](const Span &left, const Span &right) { return left.start < right.start; });
    QVector<Span> gaps;
    for (const Span &piece : pieces) {
        if (piece.start >= end || piece.start + piece.length <= cursor)
            continue;
        if (piece.start > cursor) {
            Span gap;
            gap.start = cursor;
            gap.length = piece.start - cursor;
            gap.*field = value;
            gaps.append(gap);
        }
        cursor = qMax(cursor, piece.start + piece.length);
        if (cursor >= end)
            break;
    }
    if (cursor < end) {
        Span gap;
        gap.start = cursor;
        gap.length = end - cursor;
        gap.*field = value;
        gaps.append(gap);
    }
    pieces += gaps;
    m_spans = pieces;
    normalize();
}

void NativeComposeEditor::applyRange(int start, int end, unsigned char bit)
{
    // Split every existing span at the range borders, toggling the inner piece.
    QVector<Span> pieces;
    pieces.reserve(m_spans.size() + 2);
    for (const Span &span : m_spans) {
        const int spanEnd = span.start + span.length;
        if (spanEnd <= start || span.start >= end) {
            pieces.append(span);
            continue;
        }
        if (span.start < start) {
            Span left = span;
            left.length = start - span.start;
            pieces.append(left);
        }
        const int innerFrom = qMax(span.start, start);
        const int innerTo = qMin(spanEnd, end);
        Span inner = span;
        inner.start = innerFrom;
        inner.length = innerTo - innerFrom;
        inner.flags = static_cast<unsigned char>(inner.flags ^ bit);
        pieces.append(inner);
        if (spanEnd > end) {
            Span right = span;
            right.start = end;
            right.length = spanEnd - end;
            pieces.append(right);
        }
    }
    // Gaps inside [start, end) carry no formatting yet, so toggling adds the bit.
    int cursor = start;
    std::stable_sort(pieces.begin(), pieces.end(),
                     [](const Span &left, const Span &right) { return left.start < right.start; });
    QVector<Span> gaps;
    for (const Span &piece : pieces) {
        if (piece.start >= end || piece.start + piece.length <= cursor)
            continue;
        if (piece.start > cursor)
            gaps.append({cursor, piece.start - cursor, bit});
        cursor = qMax(cursor, piece.start + piece.length);
        if (cursor >= end)
            break;
    }
    if (cursor < end)
        gaps.append({cursor, end - cursor, bit});
    pieces += gaps;
    m_spans = pieces;
    normalize();
}

void NativeComposeEditor::onContentsChange(int position, int charsRemoved, int charsAdded)
{
    if (charsRemoved == 0 && charsAdded == 0)
        return;
    QVector<Span> rebuilt;
    rebuilt.reserve(m_spans.size() + 1);
    const int deleteEnd = position + charsRemoved;
    for (const Span &span : m_spans) {
        const int spanEnd = span.start + span.length;
        if (spanEnd <= position) {
            rebuilt.append(span);
            continue;
        }
        if (span.start >= deleteEnd) {
            Span moved = span;
            moved.start += charsAdded - charsRemoved;
            rebuilt.append(moved);
            continue;
        }
        if (span.start < position) {
            Span left = span;
            left.length = position - span.start;
            rebuilt.append(left);
        }
        if (spanEnd > deleteEnd) {
            Span right = span;
            right.start = position + charsAdded - charsRemoved;
            right.length = spanEnd - deleteEnd;
            rebuilt.append(right);
        }
    }
    if (charsAdded > 0 && (m_pending || m_pendingColor || m_pendingSize))
        rebuilt.append({position, charsAdded, m_pending, m_pendingColor, m_pendingSize});
    m_spans = rebuilt;
    normalize();
}

void NativeComposeEditor::applyBlockFormats()
{
    if (!m_document)
        return;
    // The reference editor runs 14 px text on a 20 px line; TextEdit has no
    // public line-height property, so the fixed height lands as a block format
    // on every block (mail-compose.css:185-196). Headings carry their own
    // 1.25 line-height and 8 px bottom margin (mail-compose.css:203-219),
    // quotes a 12 px left margin (padding-inline-start, :233-237) and list
    // blocks one visual indent step (margin-inline-start, :221-231).
    for (QTextBlock block = m_document->firstBlock(); block.isValid(); block = block.next()) {
        QTextBlockFormat format = block.blockFormat();
        const int style = blockProperty(block, kStyleProp);
        const bool heading = style >= 1 && style <= 3;
        const qreal lineHeight = style == 1 ? 30.0 : style == 2 ? 25.0 : 20.0;
        const qreal bottomMargin = heading ? kHeadingBottomMargin : 0.0;
        const qreal leftMargin = blockProperty(block, kKindProp) == 1 ? kQuoteLeftMargin : 0.0;
        const int visualIndent = blockProperty(block, kIndentProp)
                                 + (blockProperty(block, kListProp) ? 1 : 0);
        if (qFuzzyCompare(format.lineHeight(), lineHeight)
            && qFuzzyCompare(format.bottomMargin(), bottomMargin)
            && qFuzzyCompare(format.leftMargin(), leftMargin)
            && format.indent() == visualIndent)
            continue;
        format.setLineHeight(lineHeight, QTextBlockFormat::FixedHeight);
        format.setBottomMargin(bottomMargin);
        format.setLeftMargin(leftMargin);
        format.setIndent(visualIndent);
        QTextCursor cursor(m_document);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
}

void NativeComposeEditor::reformat()
{
    if (m_highlighter)
        m_highlighter->rehighlight();
}

void NativeComposeEditor::normalize()
{
    std::stable_sort(m_spans.begin(), m_spans.end(),
                     [](const Span &left, const Span &right) { return left.start < right.start; });
    QVector<Span> merged;
    merged.reserve(m_spans.size());
    for (const Span &span : m_spans) {
        if (span.length <= 0)
            continue;
        if (!merged.isEmpty() && merged.last().flags == span.flags
            && merged.last().color == span.color
            && merged.last().size == span.size
            && merged.last().start + merged.last().length == span.start) {
            merged.last().length += span.length;
            continue;
        }
        merged.append(span);
    }
    m_spans = merged;
    // exordy finding 4819161147: every ledger mutation flows through this
    // function; the revision tells the highlighter its bounded walk over the
    // previous (possibly reordered) ledger must restart.
    ++m_ledgerRevision;
}

// ---- #1327 slice 3 block formats ----------------------------------------
//
// The ledger lives in the QTextBlockFormat properties themselves: a block
// split (Enter) copies the format onto the new block (the reference keeps
// the same tag family across Enter the same way) and deleting a block drops
// its entry with no rebasing bookkeeping.

namespace {

// Blocks intersecting [start, end); a collapsed range maps to its block.
QVector<QTextBlock> blocksInRange(QTextDocument *document, int start, int end)
{
    QVector<QTextBlock> blocks;
    if (!document)
        return blocks;
    const int from = qMax(0, qMin(start, end));
    const int to = qMax(0, qMax(start, end));
    QTextBlock block = document->findBlock(from);
    while (block.isValid()) {
        blocks.append(block);
        if (block.position() + block.length() > to || block.length() <= 0 && to == from)
            break;
        if (block.position() >= to)
            break;
        block = block.next();
    }
    return blocks;
}

} // namespace

void NativeComposeEditor::setBlockStyle(int style, int start, int end)
{
    if (!m_document || style < 0 || style > 3)
        return;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocksInRange(m_document, start, end)) {
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kStyleProp, style);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
    reformat();
}

void NativeComposeEditor::setBlockAlignment(int alignment, int start, int end)
{
    if (!m_document || alignment < 0 || alignment > 3)
        return;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocksInRange(m_document, start, end)) {
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kAlignProp, alignment);
        format.setAlignment(alignmentFor(alignment));
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
}

void NativeComposeEditor::indentBlocks(int start, int end)
{
    if (!m_document)
        return;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocksInRange(m_document, start, end)) {
        const int indent = blockProperty(block, kIndentProp);
        if (indent >= kMaxIndent)
            continue;
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kIndentProp, indent + 1);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
}

void NativeComposeEditor::outdentBlocks(int start, int end)
{
    if (!m_document)
        return;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocksInRange(m_document, start, end)) {
        const int indent = blockProperty(block, kIndentProp);
        if (indent == 0)
            continue;
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kIndentProp, indent - 1);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
}

void NativeComposeEditor::toggleList(int listType, int start, int end)
{
    if (!m_document || (listType != 1 && listType != 2))
        return;
    const QVector<QTextBlock> blocks = blocksInRange(m_document, start, end);
    bool allSame = !blocks.isEmpty();
    for (const QTextBlock &block : blocks) {
        if (blockProperty(block, kListProp) != listType)
            allSame = false;
    }
    const int next = allSame ? 0 : listType;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocks) {
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kListProp, next);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
}

void NativeComposeEditor::toggleBlockKind(int kind, int start, int end)
{
    if (!m_document || (kind != 1 && kind != 2))
        return;
    const QVector<QTextBlock> blocks = blocksInRange(m_document, start, end);
    bool allSame = !blocks.isEmpty();
    for (const QTextBlock &block : blocks) {
        if (blockProperty(block, kKindProp) != kind)
            allSame = false;
    }
    const int next = allSame ? 0 : kind;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    for (const QTextBlock &block : blocks) {
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kKindProp, next);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
    reformat();
}

int NativeComposeEditor::blockStyleAt(int position) const
{
    if (!m_document || position < 0)
        return 0;
    return blockProperty(m_document->findBlock(position), kStyleProp);
}

int NativeComposeEditor::blockAlignmentAt(int position) const
{
    if (!m_document || position < 0)
        return 0;
    return blockProperty(m_document->findBlock(position), kAlignProp);
}

int NativeComposeEditor::blockIndentAt(int position) const
{
    if (!m_document || position < 0)
        return 0;
    return blockProperty(m_document->findBlock(position), kIndentProp);
}

int NativeComposeEditor::listAt(int position) const
{
    if (!m_document || position < 0)
        return 0;
    return blockProperty(m_document->findBlock(position), kListProp);
}

int NativeComposeEditor::blockKindAt(int position) const
{
    if (!m_document || position < 0)
        return 0;
    return blockProperty(m_document->findBlock(position), kKindProp);
}

// #1374 wire serialization helpers. The ledger's inline dimensions
// (flags + foreColor + fontSize) map onto the QEditor subset: <b>/<i>/<u>/<s>
// tags, <span style="color:#hex"> / <span style="font-size:Npx">, and <br>
// for line breaks. parseHtml reads this subset back plus the common
// QEditor aliases; block tags (<h1..h3>, <div>/<p>, <ul>/<ol>/<li>,
// <blockquote>, <pre>) collapse to a line break for now - the block ledger
// has no html serializer yet (filed as a child task of #1374).
// exordy finding 4818903886: serialization walks the ordered span ledger
// ONCE (spans plus the default gaps between them); it must never call the
// per-position accessors per character - a crafted draft with one span per
// character would then make saving quadratic on the UI thread. The witness
// seam spanScansForTest() guards this.
QString NativeComposeEditor::toHtml() const
{
    if (!m_document)
        return {};
    const QString text = m_document->toPlainText();
    if (text.isEmpty())
        return {};
    QString html;
    int spanIndex = 0;
    // Emits the character range [from, to) with the inline span ledger.
    // exordy finding 4818903886: the ledger is walked ONCE across the whole
    // document (spanIndex carries over between block calls); it must never
    // be re-scanned per character.
    const auto emitInline = [&](int from, int to) {
    int index = from;
    while (index < to) {
        while (spanIndex < m_spans.size()
               && m_spans.at(spanIndex).start + m_spans.at(spanIndex).length <= index)
            ++spanIndex;
        unsigned char flags = 0;
        unsigned char color = 0;
        unsigned char size = 0;
        int end = to;
        if (spanIndex < m_spans.size() && m_spans.at(spanIndex).start <= index) {
            const Span &span = m_spans.at(spanIndex);
            flags = span.flags;
            color = span.color;
            size = span.size;
            end = qMin(span.start + span.length, to);
        } else if (spanIndex < m_spans.size()) {
            end = qMin(m_spans.at(spanIndex).start, to);
        }
        if (end <= index)
            end = index + 1;
        QString open;
        QString close;
        if (flags & boldBit) { open += QLatin1String("<b>"); close.prepend(QLatin1String("</b>")); }
        if (flags & italicBit) { open += QLatin1String("<i>"); close.prepend(QLatin1String("</i>")); }
        if (flags & underlineBit) { open += QLatin1String("<u>"); close.prepend(QLatin1String("</u>")); }
        if (flags & strikeBit) { open += QLatin1String("<s>"); close.prepend(QLatin1String("</s>")); }
        QString style;
        if (color > 0 && color < kColorCount)
            style += QLatin1String("color:") + QLatin1String(kColorHex[color]) + QLatin1Char(';');
        if (size > 0)
            style += QStringLiteral("font-size:%1px;").arg(static_cast<int>(size));
        if (!style.isEmpty()) {
            open += QLatin1String("<span style=\"") + style + QLatin1String("\">");
            close.prepend(QLatin1String("</span>"));
        }
        html += open;
        for (int i = index; i < end; ++i) {
            const QChar ch = text.at(i);
            switch (ch.unicode()) {
            case u'&': html += QLatin1String("&amp;"); break;
            case u'<': html += QLatin1String("&lt;"); break;
            case u'>': html += QLatin1String("&gt;"); break;
            case u'\n': html += QLatin1String("<br>"); break;
            case u'\t':
                // exordy finding 4819936062: the reference composer runs
                // white-space: pre-wrap (mail-compose.css:194 @ad280b0), so
                // tab spacing is visible while composing but collapses in
                // the delivered html. A tab therefore rides as four
                // non-breaking references (the width the editor's tab stop
                // renders); parseHtml decodes references back to ordinary
                // spaces, so restoring and re-saving keeps the spacing
                // stable from the first pass onward.
                html += QLatin1String("&nbsp;&nbsp;&nbsp;&nbsp;");
                break;
            case u' ': {
                // exordy findings 4818903867 + 4819161127: literal spaces
                // collapse when the html is rendered, but encoding EVERY
                // space as &nbsp; made the whole delivered paragraph one
                // unbreakable run. A whitespace run that sits between two
                // words keeps its FIRST space literal (that is the break
                // opportunity the recipient renderer needs) and carries the
                // extra spaces as character references; a run touching a
                // line boundary rides entirely as references, because the
                // renderer strips leading and trailing whitespace. parseHtml
                // decodes each reference back to an ordinary space, so the
                // wire stays a fixed point of the editor document.
                int runEnd = i + 1;
                while (runEnd < end && text.at(runEnd) == QLatin1Char(' '))
                    ++runEnd;
                const bool wordBefore = i > 0
                    && text.at(i - 1) != QLatin1Char(' ')
                    && text.at(i - 1) != QLatin1Char('\n');
                const bool wordAfter = runEnd < text.size()
                    && text.at(runEnd) != QLatin1Char('\n');
                const bool breakable = wordBefore && wordAfter;
                if (breakable) {
                    html += QLatin1Char(' ');
                    for (int extra = i + 1; extra < runEnd; ++extra)
                        html += QLatin1String("&nbsp;");
                } else {
                    for (int extra = i; extra < runEnd; ++extra)
                        html += QLatin1String("&nbsp;");
                }
                i = runEnd - 1;
                break;
            }
            default: html += ch;
            }
        }
        html += close;
        index = end;
    }
    };
    // #1377: the block ledger rides as block tags per block, mirroring the
    // QEditor output (h1-h3, div text-align, ul/ol li grouping, blockquote
    // for quote, pre for code; indent as a margin-left style - recorded
    // deviation from the reference's nested blockquote, see kIndentPixel).
    // Boundary rule: two untagged blocks keep the #1374 <br> separator; a
    // tagged block's own open/close tag is the boundary and parseHtml
    // coalesces adjacent markers into exactly one block break.
    struct Rec
    {
        int style;
        int align;
        int indent;
        int list;
        int kind;
    };
    QVector<Rec> recs;
    QVector<int> blockStart;
    QVector<int> blockLength;
    for (QTextBlock b = m_document->firstBlock(); b.isValid(); b = b.next()) {
        recs.append(Rec{blockProperty(b, kStyleProp), blockProperty(b, kAlignProp),
                        blockProperty(b, kIndentProp), blockProperty(b, kListProp),
                        blockProperty(b, kKindProp)});
        blockStart.append(b.position());
        blockLength.append(qMax(0, b.length() - 1));
    }
    static const char *const kAlignNames[4] = {"", "center", "right", "justify"};
    for (int i = 0; i < recs.size(); ++i) {
        const Rec &r = recs.at(i);
        const bool tagged = r.style || r.align || r.indent || r.list || r.kind;
        const bool prevTagged = i > 0
            && (recs.at(i - 1).style || recs.at(i - 1).align || recs.at(i - 1).indent
                || recs.at(i - 1).list || recs.at(i - 1).kind);
        if (i > 0 && !tagged && !prevTagged)
            html += QLatin1String("<br>");
        QString before;
        QString after;
        QString listItemOpen;
        if (r.align || r.indent) {
            QStringList style;
            if (r.align)
                style << QStringLiteral("text-align:") + QLatin1String(kAlignNames[r.align]);
            if (r.indent)
                style << QStringLiteral("margin-left:%1px").arg(r.indent * kIndentPixel);
            const QString styleText = style.join(QLatin1Char(';'));
            if (r.list) {
                // #1412: a list item rides the style on the <li> itself.
                // A per-block div wrapper closed the open <ol>/<ul> in every
                // browser parser, so the next item fell out of the list and
                // changed its marker. Keeping the group contiguous preserves
                // the numbering the editor shows.
                listItemOpen = QStringLiteral("<li style=\"%1\">").arg(styleText);
            } else {
                before += QStringLiteral("<div style=\"%1\">").arg(styleText);
                after.prepend(QStringLiteral("</div>"));
            }
        }
        if (r.list) {
            const bool newGroup = i == 0 || recs.at(i - 1).list != r.list;
            const bool endGroup = i + 1 == recs.size() || recs.at(i + 1).list != r.list;
            if (newGroup)
                before += r.list == 1 ? QLatin1String("<ol>") : QLatin1String("<ul>");
            if (endGroup)
                after.prepend(r.list == 1 ? QLatin1String("</ol>") : QLatin1String("</ul>"));
            before += listItemOpen.isEmpty() ? QLatin1String("<li>") : listItemOpen;
            after.prepend(QLatin1String("</li>"));
        }
        QString element;
        if (r.style >= 1 && r.style <= 3)
            element = QStringLiteral("h%1").arg(r.style);
        else if (r.kind == 1)
            element = QStringLiteral("blockquote");
        else if (r.kind == 2)
            element = QStringLiteral("pre");
        if (!element.isEmpty()) {
            before += QLatin1Char('<') + element + QLatin1Char('>');
            after.prepend(QLatin1String("</") + element + QLatin1String(">"));
        }
        html += before;
        emitInline(blockStart.at(i), blockStart.at(i) + blockLength.at(i));
        html += after;
    }
    return html;
}

namespace {

// exordy finding 4818903873: decode HTML character references the way the
// browser does - numeric (decimal and hex) plus the full named set of
// HTML 4.01 - so a foreign draft keeps its characters across reopen instead
// of keeping "&mdash;" literal (whose ampersand the serializer would then
// escape, changing the message).
uint htmlNamedEntityCodePoint(const QString &name)
{
    static const QHash<QString, uint> table = {
        {QStringLiteral("quot"), 0x22}, {QStringLiteral("amp"), 0x26},
        {QStringLiteral("apos"), 0x27}, {QStringLiteral("lt"), 0x3C},
        {QStringLiteral("gt"), 0x3E},
        {QStringLiteral("nbsp"), 0xA0}, {QStringLiteral("iexcl"), 0xA1},
        {QStringLiteral("cent"), 0xA2}, {QStringLiteral("pound"), 0xA3},
        {QStringLiteral("curren"), 0xA4}, {QStringLiteral("yen"), 0xA5},
        {QStringLiteral("brvbar"), 0xA6}, {QStringLiteral("sect"), 0xA7},
        {QStringLiteral("uml"), 0xA8}, {QStringLiteral("copy"), 0xA9},
        {QStringLiteral("ordf"), 0xAA}, {QStringLiteral("laquo"), 0xAB},
        {QStringLiteral("not"), 0xAC}, {QStringLiteral("shy"), 0xAD},
        {QStringLiteral("reg"), 0xAE}, {QStringLiteral("macr"), 0xAF},
        {QStringLiteral("deg"), 0xB0}, {QStringLiteral("plusmn"), 0xB1},
        {QStringLiteral("sup2"), 0xB2}, {QStringLiteral("sup3"), 0xB3},
        {QStringLiteral("acute"), 0xB4}, {QStringLiteral("micro"), 0xB5},
        {QStringLiteral("para"), 0xB6}, {QStringLiteral("middot"), 0xB7},
        {QStringLiteral("cedil"), 0xB8}, {QStringLiteral("sup1"), 0xB9},
        {QStringLiteral("ordm"), 0xBA}, {QStringLiteral("raquo"), 0xBB},
        {QStringLiteral("frac14"), 0xBC}, {QStringLiteral("frac12"), 0xBD},
        {QStringLiteral("frac34"), 0xBE}, {QStringLiteral("iquest"), 0xBF},
        {QStringLiteral("Agrave"), 0xC0}, {QStringLiteral("Aacute"), 0xC1},
        {QStringLiteral("Acirc"), 0xC2}, {QStringLiteral("Atilde"), 0xC3},
        {QStringLiteral("Auml"), 0xC4}, {QStringLiteral("Aring"), 0xC5},
        {QStringLiteral("AE"), 0xC6}, {QStringLiteral("Ccedil"), 0xC7},
        {QStringLiteral("Egrave"), 0xC8}, {QStringLiteral("Eacute"), 0xC9},
        {QStringLiteral("Ecirc"), 0xCA}, {QStringLiteral("Euml"), 0xCB},
        {QStringLiteral("Igrave"), 0xCC}, {QStringLiteral("Iacute"), 0xCD},
        {QStringLiteral("Icirc"), 0xCE}, {QStringLiteral("Iuml"), 0xCF},
        {QStringLiteral("ETH"), 0xD0}, {QStringLiteral("Ntilde"), 0xD1},
        {QStringLiteral("Ograve"), 0xD2}, {QStringLiteral("Oacute"), 0xD3},
        {QStringLiteral("Ocirc"), 0xD4}, {QStringLiteral("Otilde"), 0xD5},
        {QStringLiteral("Ouml"), 0xD6}, {QStringLiteral("times"), 0xD7},
        {QStringLiteral("Oslash"), 0xD8}, {QStringLiteral("Ugrave"), 0xD9},
        {QStringLiteral("Uacute"), 0xDA}, {QStringLiteral("Ucirc"), 0xDB},
        {QStringLiteral("Uuml"), 0xDC}, {QStringLiteral("Yacute"), 0xDD},
        {QStringLiteral("THORN"), 0xDE}, {QStringLiteral("szlig"), 0xDF},
        {QStringLiteral("agrave"), 0xE0}, {QStringLiteral("aacute"), 0xE1},
        {QStringLiteral("acirc"), 0xE2}, {QStringLiteral("atilde"), 0xE3},
        {QStringLiteral("auml"), 0xE4}, {QStringLiteral("aring"), 0xE5},
        {QStringLiteral("ae"), 0xE6}, {QStringLiteral("ccedil"), 0xE7},
        {QStringLiteral("egrave"), 0xE8}, {QStringLiteral("eacute"), 0xE9},
        {QStringLiteral("ecirc"), 0xEA}, {QStringLiteral("euml"), 0xEB},
        {QStringLiteral("igrave"), 0xEC}, {QStringLiteral("iacute"), 0xED},
        {QStringLiteral("icirc"), 0xEE}, {QStringLiteral("iuml"), 0xEF},
        {QStringLiteral("eth"), 0xF0}, {QStringLiteral("ntilde"), 0xF1},
        {QStringLiteral("ograve"), 0xF2}, {QStringLiteral("oacute"), 0xF3},
        {QStringLiteral("ocirc"), 0xF4}, {QStringLiteral("otilde"), 0xF5},
        {QStringLiteral("ouml"), 0xF6}, {QStringLiteral("divide"), 0xF7},
        {QStringLiteral("oslash"), 0xF8}, {QStringLiteral("ugrave"), 0xF9},
        {QStringLiteral("uacute"), 0xFA}, {QStringLiteral("ucirc"), 0xFB},
        {QStringLiteral("uuml"), 0xFC}, {QStringLiteral("yacute"), 0xFD},
        {QStringLiteral("thorn"), 0xFE}, {QStringLiteral("yuml"), 0xFF},
        {QStringLiteral("fnof"), 0x192}, {QStringLiteral("Alpha"), 0x391},
        {QStringLiteral("Beta"), 0x392}, {QStringLiteral("Gamma"), 0x393},
        {QStringLiteral("Delta"), 0x394}, {QStringLiteral("Epsilon"), 0x395},
        {QStringLiteral("Zeta"), 0x396}, {QStringLiteral("Eta"), 0x397},
        {QStringLiteral("Theta"), 0x398}, {QStringLiteral("Iota"), 0x399},
        {QStringLiteral("Kappa"), 0x39A}, {QStringLiteral("Lambda"), 0x39B},
        {QStringLiteral("Mu"), 0x39C}, {QStringLiteral("Nu"), 0x39D},
        {QStringLiteral("Xi"), 0x39E}, {QStringLiteral("Omicron"), 0x39F},
        {QStringLiteral("Pi"), 0x3A0}, {QStringLiteral("Rho"), 0x3A1},
        {QStringLiteral("Sigma"), 0x3A3}, {QStringLiteral("Tau"), 0x3A4},
        {QStringLiteral("Upsilon"), 0x3A5}, {QStringLiteral("Phi"), 0x3A6},
        {QStringLiteral("Chi"), 0x3A7}, {QStringLiteral("Psi"), 0x3A8},
        {QStringLiteral("Omega"), 0x3A9}, {QStringLiteral("alpha"), 0x3B1},
        {QStringLiteral("beta"), 0x3B2}, {QStringLiteral("gamma"), 0x3B3},
        {QStringLiteral("delta"), 0x3B4}, {QStringLiteral("epsilon"), 0x3B5},
        {QStringLiteral("zeta"), 0x3B6}, {QStringLiteral("eta"), 0x3B7},
        {QStringLiteral("theta"), 0x3B8}, {QStringLiteral("iota"), 0x3B9},
        {QStringLiteral("kappa"), 0x3BA}, {QStringLiteral("lambda"), 0x3BB},
        {QStringLiteral("mu"), 0x3BC}, {QStringLiteral("nu"), 0x3BD},
        {QStringLiteral("xi"), 0x3BE}, {QStringLiteral("omicron"), 0x3BF},
        {QStringLiteral("pi"), 0x3C0}, {QStringLiteral("rho"), 0x3C1},
        {QStringLiteral("sigmaf"), 0x3C2}, {QStringLiteral("sigma"), 0x3C3},
        {QStringLiteral("tau"), 0x3C4}, {QStringLiteral("upsilon"), 0x3C5},
        {QStringLiteral("phi"), 0x3C6}, {QStringLiteral("chi"), 0x3C7},
        {QStringLiteral("psi"), 0x3C8}, {QStringLiteral("omega"), 0x3C9},
        {QStringLiteral("thetasym"), 0x3D1}, {QStringLiteral("upsih"), 0x3D2},
        {QStringLiteral("piv"), 0x3D6},
        {QStringLiteral("bull"), 0x2022}, {QStringLiteral("hellip"), 0x2026},
        {QStringLiteral("prime"), 0x2032}, {QStringLiteral("Prime"), 0x2033},
        {QStringLiteral("oline"), 0x203E}, {QStringLiteral("frasl"), 0x2044},
        {QStringLiteral("weierp"), 0x2118}, {QStringLiteral("image"), 0x2111},
        {QStringLiteral("real"), 0x211C}, {QStringLiteral("trade"), 0x2122},
        {QStringLiteral("alefsym"), 0x2135},
        {QStringLiteral("larr"), 0x2190}, {QStringLiteral("uarr"), 0x2191},
        {QStringLiteral("rarr"), 0x2192}, {QStringLiteral("darr"), 0x2193},
        {QStringLiteral("harr"), 0x2194}, {QStringLiteral("crarr"), 0x21B5},
        {QStringLiteral("lArr"), 0x21D0}, {QStringLiteral("uArr"), 0x21D1},
        {QStringLiteral("rArr"), 0x21D2}, {QStringLiteral("dArr"), 0x21D3},
        {QStringLiteral("hArr"), 0x21D4},
        {QStringLiteral("forall"), 0x2200}, {QStringLiteral("part"), 0x2202},
        {QStringLiteral("exist"), 0x2203}, {QStringLiteral("empty"), 0x2205},
        {QStringLiteral("nabla"), 0x2207}, {QStringLiteral("isin"), 0x2208},
        {QStringLiteral("notin"), 0x2209}, {QStringLiteral("ni"), 0x220B},
        {QStringLiteral("prod"), 0x220F}, {QStringLiteral("sum"), 0x2211},
        {QStringLiteral("minus"), 0x2212}, {QStringLiteral("lowast"), 0x2217},
        {QStringLiteral("radic"), 0x221A}, {QStringLiteral("prop"), 0x221D},
        {QStringLiteral("infin"), 0x221E}, {QStringLiteral("ang"), 0x2220},
        {QStringLiteral("and"), 0x2227}, {QStringLiteral("or"), 0x2228},
        {QStringLiteral("cap"), 0x2229}, {QStringLiteral("cup"), 0x222A},
        {QStringLiteral("int"), 0x222B}, {QStringLiteral("there4"), 0x2234},
        {QStringLiteral("sim"), 0x223C}, {QStringLiteral("cong"), 0x2245},
        {QStringLiteral("asymp"), 0x2248}, {QStringLiteral("ne"), 0x2260},
        {QStringLiteral("equiv"), 0x2261}, {QStringLiteral("le"), 0x2264},
        {QStringLiteral("ge"), 0x2265}, {QStringLiteral("sub"), 0x2282},
        {QStringLiteral("sup"), 0x2283}, {QStringLiteral("nsub"), 0x2284},
        {QStringLiteral("sube"), 0x2286}, {QStringLiteral("supe"), 0x2287},
        {QStringLiteral("oplus"), 0x2295}, {QStringLiteral("otimes"), 0x2297},
        {QStringLiteral("perp"), 0x22A5}, {QStringLiteral("sdot"), 0x22C5},
        {QStringLiteral("lceil"), 0x2308}, {QStringLiteral("rceil"), 0x2309},
        {QStringLiteral("lfloor"), 0x230A}, {QStringLiteral("rfloor"), 0x230B},
        {QStringLiteral("lang"), 0x2329}, {QStringLiteral("rang"), 0x232A},
        {QStringLiteral("loz"), 0x25CA}, {QStringLiteral("spades"), 0x2660},
        {QStringLiteral("clubs"), 0x2663}, {QStringLiteral("hearts"), 0x2665},
        {QStringLiteral("diams"), 0x2666},
        {QStringLiteral("OElig"), 0x152}, {QStringLiteral("oelig"), 0x153},
        {QStringLiteral("Scaron"), 0x160}, {QStringLiteral("scaron"), 0x161},
        {QStringLiteral("Yuml"), 0x178}, {QStringLiteral("circ"), 0x2C6},
        {QStringLiteral("tilde"), 0x2DC},
        {QStringLiteral("ensp"), 0x2002}, {QStringLiteral("emsp"), 0x2003},
        {QStringLiteral("thinsp"), 0x2009}, {QStringLiteral("zwnj"), 0x200C},
        {QStringLiteral("zwj"), 0x200D}, {QStringLiteral("lrm"), 0x200E},
        {QStringLiteral("rlm"), 0x200F}, {QStringLiteral("ndash"), 0x2013},
        {QStringLiteral("mdash"), 0x2014}, {QStringLiteral("lsquo"), 0x2018},
        {QStringLiteral("rsquo"), 0x2019}, {QStringLiteral("sbquo"), 0x201A},
        {QStringLiteral("ldquo"), 0x201C}, {QStringLiteral("rdquo"), 0x201D},
        {QStringLiteral("bdquo"), 0x201E}, {QStringLiteral("dagger"), 0x2020},
        {QStringLiteral("Dagger"), 0x2021}, {QStringLiteral("permil"), 0x2030},
        {QStringLiteral("lsaquo"), 0x2039}, {QStringLiteral("rsaquo"), 0x203A},
        {QStringLiteral("euro"), 0x20AC},
    };
    return table.value(name, 0);
}

// Parse one character reference body (text between '&' and ';'); 0 = the
// sequence is not a known reference and stays literal.
uint entityCodePoint(const QString &reference)
{
    if (reference.isEmpty())
        return 0;
    if (reference.at(0) == QLatin1Char('#')) {
        bool ok = false;
        uint codePoint = 0;
        if (reference.size() > 2
            && (reference.at(1) == QLatin1Char('x') || reference.at(1) == QLatin1Char('X')))
            codePoint = reference.mid(2).toUInt(&ok, 16);
        else
            codePoint = reference.mid(1).toUInt(&ok, 10);
        if (!ok || codePoint == 0 || codePoint > 0x10FFFF
            || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
            return 0;
        return codePoint;
    }
    return htmlNamedEntityCodePoint(reference);
}

// Value of one attribute in a tag's attribute tail, honoring both the quoted
// and the unquoted shape (exordy finding 4818903855: the quoted value must
// be read from its OPENING delimiter - searching for a quote after the
// value start mistakes the closing quote for the opening one and reads an
// empty style, silently dropping the serializer's own color/size output).
QString tagAttributeValue(const QString &attrs, const QString &name)
{
    const int at = attrs.indexOf(name + QLatin1Char('='));
    if (at < 0)
        return {};
    const int valueAt = at + name.size() + 1;
    if (valueAt >= attrs.size())
        return {};
    const QChar quote = attrs.at(valueAt);
    if (quote == QLatin1Char('"') || quote == QLatin1Char('\'')) {
        const int end = attrs.indexOf(quote, valueAt + 1);
        return attrs.mid(valueAt + 1, end < 0 ? -1 : end - valueAt - 1);
    }
    const int end = attrs.indexOf(QLatin1Char(' '), valueAt);
    return attrs.mid(valueAt, end < 0 ? -1 : end - valueAt);
}

} // namespace

QVariantMap NativeComposeEditor::parseHtml(const QString &html) const
{
    // exordy finding 4821106581: a crafted draft (cheap repeating format
    // pairs far below the 16 MiB response cap) must not amplify into
    // millions of span maps when the composer opens it. A draft whose
    // html crosses the input bound parses text-only (no ledger is ever
    // built), and a parse whose format-run count crosses the run bound
    // drops its ledger and degrades to the same text-only result:
    // formatting is dropped as a whole, never half, and the text stays.
    // exordy finding 4822467205 adds the nesting-depth bound (repeating
    // opening tags never flush a run, so the run bound cannot catch them)
    // and finding 4822467222 the restored block-count bound (every parsed
    // break installs a block, so a break-heavy draft under the input
    // bound could still materialize millions of editor blocks).
    static constexpr qsizetype kParseHtmlMaxBytes = 8 * 1024 * 1024;
    static constexpr int kParseHtmlMaxRuns = 16384;
    static constexpr int kParseHtmlMaxDepth = 1024;
    static constexpr int kParseHtmlMaxBlocks = 16384;
    bool ledgerDisabled = html.size() > kParseHtmlMaxBytes;
    QString text;
    QVector<Span> spans;
    unsigned char flags = 0;
    unsigned char color = 0;
    unsigned char size = 0;
    int runStart = 0;
    bool pendingBreak = false;
    // exordy finding 4820140155: outside <pre>, HTML source whitespace is
    // markup formatting, not content - a renderer collapses each whitespace
    // run to a single space and drops a run adjacent to a block boundary or
    // an explicit line break. Entity-decoded spaces arrive through put
    // directly and therefore stay protected from the collapse.
    bool pendingSpace = false;
    const auto flushRun = [&]() {
        if (text.size() <= runStart || ledgerDisabled)
            return;
        if (spans.size() < kParseHtmlMaxRuns) {
            // #1440: text.size() is qsizetype; the macOS toolchain rejects
            // the brace-narrowing to Span::length. The 8 MiB parse bound
            // makes the cast lossless; behaviour is unchanged.
            spans.append(
                Span{runStart, static_cast<int>(text.size() - runStart), flags, color, size});
            return;
        }
        spans.clear();
        ledgerDisabled = true;
    };
    const auto setAttrs = [&](unsigned char newFlags, unsigned char newColor, unsigned char newSize) {
        if (newFlags == flags && newColor == color && newSize == size)
            return;
        // The pending collapsed space sits BEFORE the format tag that
        // produced this boundary, so it belongs to the outgoing run - but
        // only once the block ledger is known: exordy finding 4820454595,
        // a run whose block break is still pending (<div>a</div>\n<b>b</b>)
        // is adjacent to that boundary and must be dropped exactly like
        // put() drops it, instead of landing before the newline where the
        // next save would persist it.
        if (pendingSpace) {
            pendingSpace = false;
            if (!pendingBreak && !text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
                text += QLatin1Char(' ');
        }
        flushRun();
        flags = newFlags;
        color = newColor;
        size = newSize;
        runStart = text.size();
    };
    // exordy finding 4822467222: crossing the restored block bound freezes
    // the text - the kept prefix is intact and complete, the overflow is
    // dropped - and the ledger goes with it as a whole, exactly like the
    // run bound drops it.
    // exordy finding 4822726831: freezing the text silently would let the
    // dialog save the frozen prefix back over the intact draft, so the
    // result reports the truncation; a dropped ledger or dropped frame
    // tracking keeps the full text and does NOT report it.
    int blockCount = 1;
    bool textFrozen = false;
    bool truncated = false;
    // #1377: block ledger rows, one per installed text block, plus the
    // stamp record for the block the next committed break opens. Stamps
    // (h1-h3, div styles, list context, blockquote, pre) land on
    // pendingBlock; every committed '\n' installs it as the new block's
    // row. The leading-break absorption (html that starts with a block tag
    // materializes no newline) lands the stamps on block 0 instead.
    struct BlockRec
    {
        int style = 0;
        int align = 0;
        int indent = 0;
        int list = 0;
        int kind = 0;
    };
    QVector<BlockRec> blockRows{BlockRec{}};
    BlockRec pendingBlock;
    QVector<int> listStack; // open <ol>/<ul> context: 1 numbered, 2 bulleted
    const auto put = [&](QChar ch) {
        if (textFrozen)
            return;
        if (pendingBreak)
            pendingSpace = false;
        if (pendingSpace) {
            pendingSpace = false;
            if (ch != QLatin1Char('\n') && !text.isEmpty()
                && !text.endsWith(QLatin1Char('\n')))
                text += QLatin1Char(' ');
        }
        if (pendingBreak) {
            pendingBreak = false;
            if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n'))) {
                if (blockCount >= kParseHtmlMaxBlocks) {
                    textFrozen = true;
                    truncated = true;
                    spans.clear();
                    ledgerDisabled = true;
                    return;
                }
                text += QLatin1Char('\n');
                ++blockCount;
                blockRows.append(pendingBlock);
                pendingBlock = BlockRec();
            } else if (text.isEmpty()) {
                // Leading block tag (html that opens with <h1>...): the
                // break stays absorbed and the stamps belong to block 0.
                blockRows[0] = pendingBlock;
                pendingBlock = BlockRec();
            }
        }
        if (ch == QLatin1Char('\n')) {
            // exordy finding 4822467222: an explicit <br> arrives as a
            // direct newline put, so the block bound guards here too.
            if (blockCount >= kParseHtmlMaxBlocks) {
                textFrozen = true;
                truncated = true;
                spans.clear();
                ledgerDisabled = true;
                return;
            }
            text += ch;
            ++blockCount;
            blockRows.append(pendingBlock);
            pendingBlock = BlockRec();
            return;
        }
        text += ch;
    };
    // exordy finding 4818903882: a closing tag must restore the state the
    // matching opening tag replaced, so nested formats survive inner closes.
    // Each opening inline tag pushes the state it overwrote; the closing tag
    // pops the nearest matching frame (tolerating unbalanced foreign html).
    struct Frame
    {
        QString key;
        unsigned char flags;
        unsigned char color;
        unsigned char size;
    };
    QVector<Frame> openStack;
    // exordy finding 4819161139: track which inline keys currently have open
    // frames, so a close tag with no matching open is rejected from the
    // ledger without scanning the stack (scanning the whole stack per stray
    // close made nested foreign html quadratic on the UI thread).
    QHash<QString, int> openCounts;
    const auto pushFrame = [&](const QString &key) {
        // exordy finding 4822467205: nesting depth is bounded. A crafted
        // draft of millions of opening tags never flushes a run, so the
        // run bound cannot catch it and the frame stack grew one frame per
        // opener. Past the depth bound the parse degrades to the same
        // text-only result and frame tracking stops entirely.
        if (ledgerDisabled)
            return;
        if (openStack.size() >= kParseHtmlMaxDepth) {
            spans.clear();
            ledgerDisabled = true;
            openStack.clear();
            openCounts.clear();
            return;
        }
        openStack.append(Frame{key, flags, color, size});
        ++openCounts[key];
    };
    const auto popFrame = [&](const QString &key) {
        if (openCounts.value(key, 0) == 0)
            return;
        for (int s = openStack.size() - 1; s >= 0; --s) {
            ++m_frameScansForTest;
            if (openStack.at(s).key == key) {
                const Frame outer = openStack.at(s);
                for (int drop = s; drop < openStack.size(); ++drop)
                    --openCounts[openStack.at(drop).key];
                openStack.remove(s, openStack.size() - s);
                setAttrs(outer.flags, outer.color, outer.size);
                return;
            }
        }
    };
    // Table-index lookup for a color literal; 0 = unset when unknown.
    const auto colorIndexFor = [](QString value) -> unsigned char {
        value = value.trimmed().toLower();
        if (value.startsWith(QLatin1String("rgb(")) && value.endsWith(QLatin1Char(')'))) {
            const QStringList parts =
                value.mid(4, value.size() - 5).split(QLatin1Char(','), Qt::SkipEmptyParts);
            if (parts.size() == 3) {
                value = QStringLiteral("#%1%2%3")
                            .arg(parts.at(0).trimmed().toInt(), 2, 16, QLatin1Char('0'))
                            .arg(parts.at(1).trimmed().toInt(), 2, 16, QLatin1Char('0'))
                            .arg(parts.at(2).trimmed().toInt(), 2, 16, QLatin1Char('0'));
            }
        }
        for (unsigned char i = 1; i < kColorCount; ++i) {
            if (value == QLatin1String(kColorHex[i]))
                return i;
        }
        return 0;
    };
    // Extract "name:value" pairs from an inline style="" attribute body.
    const auto styleValue = [](QString style, const QString &name) -> QString {
        int at = style.indexOf(name + QLatin1Char(':'));
        if (at < 0)
            return {};
        at += name.size() + 1;
        const int end = style.indexOf(QLatin1Char(';'), at);
        return style.mid(at, end < 0 ? -1 : end - at).trimmed();
    };
    bool inPre = false;
    int i = 0;
    while (i < html.size()) {
        const QChar ch = html.at(i);
        if (ch == QLatin1Char('&')) {
            // exordy findings 4818903873 + 4819161130/4819161137: decode
            // character references comprehensively (numeric decimal/hex plus
            // the named set) so a foreign draft keeps its characters across
            // reopen; an unknown sequence stays literal text. The semicolon
            // search is bounded to the longest legal reference (33 chars
            // from the ampersand) - scanning the whole remaining html per
            // ampersand made ampersand-heavy drafts quadratic on the UI
            // thread.
            uint codePoint = 0u;
            int semi = -1;
            const int searchEnd = qMin(html.size(), i + 34);
            for (int k = i + 1; k < searchEnd; ++k) {
                ++m_entityScansForTest;
                if (html.at(k) == QLatin1Char(';')) {
                    semi = k;
                    codePoint = entityCodePoint(html.mid(i + 1, k - i - 1));
                    break;
                }
            }
            if (codePoint != 0) {
                // exordy finding 4819161127: the serializer carries spaces
                // that must survive render-time collapsing as &nbsp;; the
                // plain-text editor has no non-breaking representation, so
                // the reference decodes back to an ordinary space and the
                // wire stays a fixed point of the editor document.
                const uint units[1] = {codePoint};
                const QString decoded = codePoint == 0xA0
                    ? QString(QChar(u' ')) : QString::fromUcs4(units, 1);
                for (const QChar out : decoded)
                    put(out);
                i = semi + 1;
                continue;
            }
            put(QLatin1Char('&'));
            ++i;
            continue;
        }
        if (ch == QLatin1Char('<')) {
            const int close = html.indexOf(QLatin1Char('>'), i + 1);
            if (close < 0) {
                for (; i < html.size(); ++i)
                    put(html.at(i));
                break;
            }
            const QString raw = html.mid(i + 1, close - i - 1);
            QString tag = raw.trimmed().toLower();
            i = close + 1;
            if (tag.startsWith(QLatin1Char('!'))) // comment / doctype
                continue;
            const int space = tag.indexOf(QLatin1Char(' '));
            const QString attrs = space >= 0 ? tag.mid(space + 1) : QString();
            if (space >= 0)
                tag.truncate(space);
            const bool closing = tag.startsWith(QLatin1Char('/'));
            if (closing)
                tag.remove(0, 1);
            const bool selfClosing = tag.endsWith(QLatin1Char('/'));
            // exordy finding 4819161134: foreign drafts use the XHTML
            // self-closing form (<br/>); strip the trailing slash so it
            // parses like its HTML counterpart.
            if (selfClosing)
                tag.chop(1);
            // exordy finding 4819987919: head, style, script, title and
            // noscript carry no rendered content; a full-document draft
            // must not leak their text into the message. Skip each such
            // element wholesale through its closing tag - CSS/JS bodies
            // legally contain '<' and '>' the tag scanner must never see
            // as markup, so a per-character walk cannot do this leg.
            if (!closing && !selfClosing
                    && (tag == QLatin1String("style")
                        || tag == QLatin1String("script")
                        || tag == QLatin1String("head")
                        || tag == QLatin1String("title")
                        || tag == QLatin1String("noscript"))) {
                const int end = html.indexOf(QLatin1String("</") + tag, i,
                                             Qt::CaseInsensitive);
                if (end < 0)
                    i = html.size(); // unterminated: rest is the element body
                else
                    i = html.indexOf(QLatin1Char('>'), end);
                if (i < 0)
                    i = html.size();
                else
                    ++i;
                continue;
            }
            if (tag == QLatin1String("br")) {
                put(QLatin1Char('\n'));
            } else if (tag == QLatin1String("div") || tag == QLatin1String("p")
                       || tag == QLatin1String("h1") || tag == QLatin1String("h2")
                       || tag == QLatin1String("h3") || tag == QLatin1String("li")
                       || tag == QLatin1String("ul") || tag == QLatin1String("ol")
                       || tag == QLatin1String("blockquote") || tag == QLatin1String("pre")) {
                pendingBreak = true;
                // exordy finding 4820140155: <pre> content is preformatted -
                // its literal whitespace must survive restore untouched, so
                // the collapse outside of it is switched off while open.
                if (tag == QLatin1String("pre"))
                    inPre = !closing && !selfClosing;
                // #1377: the block tags carry the block ledger. Opening
                // tags stamp the pending block record; closes only break
                // (and pop the list context). Unknown style values land as
                // the default 0 - unknown tags already keep their text.
                if (!closing) {
                    if (tag == QLatin1String("h1"))
                        pendingBlock.style = 1;
                    else if (tag == QLatin1String("h2"))
                        pendingBlock.style = 2;
                    else if (tag == QLatin1String("h3"))
                        pendingBlock.style = 3;
                    else if (tag == QLatin1String("div") || tag == QLatin1String("p")) {
                        const QString style = tagAttributeValue(attrs, QStringLiteral("style"));
                        const QString alignValue = styleValue(style, QStringLiteral("text-align"));
                        if (alignValue == QLatin1String("center"))
                            pendingBlock.align = 1;
                        else if (alignValue == QLatin1String("right"))
                            pendingBlock.align = 2;
                        else if (alignValue == QLatin1String("justify"))
                            pendingBlock.align = 3;
                        const QString marginValue = styleValue(style, QStringLiteral("margin-left"));
                        if (marginValue.endsWith(QLatin1String("px")))
                            pendingBlock.indent = qBound(0,
                                marginValue.left(marginValue.size() - 2).trimmed().toInt()
                                    / kIndentPixel,
                                kMaxIndent);
                    } else if (tag == QLatin1String("li")) {
                        pendingBlock.list = listStack.isEmpty() ? 0 : listStack.last();
                        // #1412: list items carry align/indent as a style
                        // on the <li> itself (same stamp as div/p).
                        const QString style = tagAttributeValue(attrs, QStringLiteral("style"));
                        const QString alignValue = styleValue(style, QStringLiteral("text-align"));
                        if (alignValue == QLatin1String("center"))
                            pendingBlock.align = 1;
                        else if (alignValue == QLatin1String("right"))
                            pendingBlock.align = 2;
                        else if (alignValue == QLatin1String("justify"))
                            pendingBlock.align = 3;
                        const QString marginValue = styleValue(style, QStringLiteral("margin-left"));
                        if (marginValue.endsWith(QLatin1String("px")))
                            pendingBlock.indent = qBound(0,
                                marginValue.left(marginValue.size() - 2).trimmed().toInt()
                                    / kIndentPixel,
                                kMaxIndent);
                    } else if (tag == QLatin1String("ol")) {
                        listStack.append(1);
                    } else if (tag == QLatin1String("ul")) {
                        listStack.append(2);
                    } else if (tag == QLatin1String("blockquote")) {
                        // The serializer emits a plain <blockquote> per
                        // quote block; deeper nesting (foreign html) reads
                        // back as extra indent steps instead.
                        if (pendingBlock.kind == 0)
                            pendingBlock.kind = 1;
                        else
                            pendingBlock.indent = qMin(pendingBlock.indent + 1, kMaxIndent);
                    } else if (tag == QLatin1String("pre")) {
                        pendingBlock.kind = 2;
                    }
                }
                if ((closing || selfClosing)
                    && (tag == QLatin1String("ul") || tag == QLatin1String("ol"))
                    && !listStack.isEmpty())
                    listStack.removeLast();
            } else if (tag == QLatin1String("b") || tag == QLatin1String("strong")) {
                if (closing)
                    popFrame(QStringLiteral("b"));
                else {
                    pushFrame(QStringLiteral("b"));
                    setAttrs(static_cast<unsigned char>(flags | boldBit), color, size);
                }
            } else if (tag == QLatin1String("i") || tag == QLatin1String("em")) {
                if (closing)
                    popFrame(QStringLiteral("i"));
                else {
                    pushFrame(QStringLiteral("i"));
                    setAttrs(static_cast<unsigned char>(flags | italicBit), color, size);
                }
            } else if (tag == QLatin1String("u")) {
                if (closing)
                    popFrame(QStringLiteral("u"));
                else {
                    pushFrame(QStringLiteral("u"));
                    setAttrs(static_cast<unsigned char>(flags | underlineBit), color, size);
                }
            } else if (tag == QLatin1String("s") || tag == QLatin1String("strike")
                       || tag == QLatin1String("del")) {
                if (closing)
                    popFrame(QStringLiteral("s"));
                else {
                    pushFrame(QStringLiteral("s"));
                    setAttrs(static_cast<unsigned char>(flags | strikeBit), color, size);
                }
            } else if (tag == QLatin1String("span")) {
                if (closing) {
                    popFrame(QStringLiteral("span"));
                } else {
                    unsigned char newColor = color;
                    unsigned char newSize = size;
                    // exordy finding 4818903855: read the quoted style value
                    // from its opening delimiter (tagAttributeValue), then
                    // cover the serializer's own color:/font-size: output.
                    const QString style = tagAttributeValue(attrs, QStringLiteral("style"));
                    const QString colorValue = styleValue(style, QStringLiteral("color"));
                    if (!colorValue.isEmpty())
                        newColor = colorIndexFor(colorValue);
                    const QString sizeValue = styleValue(style, QStringLiteral("font-size"));
                    if (sizeValue.endsWith(QLatin1String("px")))
                        newSize = uchar(qBound(0, sizeValue.left(sizeValue.size() - 2).toInt(), 255));
                    pushFrame(QStringLiteral("span"));
                    setAttrs(flags, newColor, newSize);
                }
            } else if (tag == QLatin1String("font")) {
                if (closing) {
                    popFrame(QStringLiteral("font"));
                } else {
                    unsigned char newColor = color;
                    unsigned char newSize = size;
                    const QString colorValue = tagAttributeValue(attrs, QStringLiteral("color"));
                    if (!colorValue.isEmpty())
                        newColor = colorIndexFor(colorValue);
                    const QString legacySize = tagAttributeValue(attrs, QStringLiteral("size"));
                    bool ok = false;
                    const int legacy = legacySize.toInt(&ok);
                    if (ok && legacy >= 1 && legacy <= 7)
                        newSize = uchar(kFontSizes[legacy - 1]);
                    pushFrame(QStringLiteral("font"));
                    setAttrs(flags, newColor, newSize);
                }
            }
            continue; // every other tag (a, body, ...) is stripped, text kept
        }
        // exordy finding 4820140155: source whitespace outside <pre> is not
        // content - remember the run, let put() emit at most one space (and
        // drop it at block boundaries and before explicit breaks).
        if (!inPre && (ch == QLatin1Char(' ') || ch == QLatin1Char('\t')
                       || ch == QLatin1Char('\n') || ch == QLatin1Char('\f')
                       || ch == QLatin1Char('\r'))) {
            pendingSpace = true;
            ++i;
            continue;
        }
        put(ch);
        ++i;
    }
    flushRun();
    QVariantList rows;
    rows.reserve(spans.size());
    for (const Span &span : std::as_const(spans)) {
        rows.append(QVariantMap{{QStringLiteral("start"), span.start},
                                {QStringLiteral("length"), span.length},
                                {QStringLiteral("flags"), int(span.flags)},
                                {QStringLiteral("color"), int(span.color)},
                                {QStringLiteral("size"), int(span.size)}});
    }
    QVariantList blockList;
    blockList.reserve(blockRows.size());
    for (const BlockRec &rec : std::as_const(blockRows)) {
        blockList.append(QVariantMap{{QStringLiteral("style"), rec.style},
                                     {QStringLiteral("align"), rec.align},
                                     {QStringLiteral("indent"), rec.indent},
                                     {QStringLiteral("list"), rec.list},
                                     {QStringLiteral("kind"), rec.kind}});
    }
    return {{QStringLiteral("text"), text},
            {QStringLiteral("spans"), rows},
            {QStringLiteral("blocks"), blockList},
            {QStringLiteral("truncated"), truncated}};
}

// #1377: installs parseHtml's per-block ledger rows onto the document.
// Every block is rewritten (missing rows reset the block to the default
// ledger) so a remount can never keep the previous draft's block formats.
void NativeComposeEditor::loadBlocks(const QVariantList &rows)
{
    if (!m_document)
        return;
    QTextCursor cursor(m_document);
    cursor.beginEditBlock();
    int index = 0;
    for (QTextBlock block = m_document->firstBlock(); block.isValid();
         block = block.next(), ++index) {
        const QVariantMap row = index < rows.size() ? rows.at(index).toMap()
                                                    : QVariantMap{};
        QTextBlockFormat format = block.blockFormat();
        format.setProperty(kStyleProp, qBound(0, row.value(QStringLiteral("style")).toInt(), 3));
        const int align = qBound(0, row.value(QStringLiteral("align")).toInt(), 3);
        format.setProperty(kAlignProp, align);
        format.setAlignment(alignmentFor(align));
        format.setProperty(kIndentProp,
                           qBound(0, row.value(QStringLiteral("indent")).toInt(), kMaxIndent));
        const int list = row.value(QStringLiteral("list")).toInt();
        format.setProperty(kListProp, list == 1 || list == 2 ? list : 0);
        const int kind = row.value(QStringLiteral("kind")).toInt();
        format.setProperty(kKindProp, kind == 1 || kind == 2 ? kind : 0);
        cursor.setPosition(block.position());
        cursor.setBlockFormat(format);
    }
    cursor.endEditBlock();
    applyBlockFormats();
    reformat();
}

void NativeComposeEditor::loadSpans(const QVariantList &spans)
{
    m_spans.clear();
    m_pending = 0;
    m_pendingColor = 0;
    m_pendingSize = 0;
    if (m_document) {
        const int limit = qMax(0, m_document->characterCount() - 1);
        for (const QVariant &entry : spans) {
            const QVariantMap row = entry.toMap();
            const int start = qBound(0, row.value(QStringLiteral("start")).toInt(), limit);
            const int end = qBound(start,
                                   row.value(QStringLiteral("start")).toInt()
                                       + row.value(QStringLiteral("length")).toInt(),
                                   limit);
            if (end <= start)
                continue;
            Span span;
            span.start = start;
            span.length = end - start;
            span.flags = uchar(row.value(QStringLiteral("flags")).toUInt());
            span.color = uchar(row.value(QStringLiteral("color")).toUInt());
            span.size = uchar(row.value(QStringLiteral("size")).toUInt());
            m_spans.append(span);
        }
    }
    normalize();
    reformat();
    emit selectionFormatsChanged();
}

} // namespace workspace
