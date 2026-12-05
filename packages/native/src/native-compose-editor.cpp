#include "native-compose-editor.h"

#include <algorithm>
#include <QFont>
#include <QString>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextDocument>

namespace workspace {

namespace {

constexpr unsigned char boldBit = 1u << 0;
constexpr unsigned char italicBit = 1u << 1;
constexpr unsigned char underlineBit = 1u << 2;

class ComposeFormatHighlighter final : public QSyntaxHighlighter
{
public:
    ComposeFormatHighlighter(QTextDocument *document, const QVector<NativeComposeEditor::Span> &spans)
        : QSyntaxHighlighter(document), m_spans(spans)
    {
    }

protected:
    void highlightBlock(const QString &) override
    {
        const QTextBlock block = currentBlock();
        const int blockStart = block.position();
        const int blockEnd = blockStart + block.length();
        for (const NativeComposeEditor::Span &span : m_spans) {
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
            setFormat(from - blockStart, to - from, format);
        }
    }

private:
    const QVector<NativeComposeEditor::Span> &m_spans;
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
    m_highlighter = new ComposeFormatHighlighter(m_document, m_spans);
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
}

int NativeComposeEditor::bitFor(const QString &format)
{
    if (format == QLatin1String("bold"))
        return boldBit;
    if (format == QLatin1String("italic"))
        return italicBit;
    if (format == QLatin1String("underline"))
        return underlineBit;
    return 0;
}

unsigned char NativeComposeEditor::flagsAt(int position) const
{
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
        return;
    }
    applyRange(from, to, static_cast<unsigned char>(bit));
    reformat();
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

void NativeComposeEditor::setCaret(int position)
{
    m_pending = position > 0 ? flagsAt(position - 1) : 0;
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
        if (span.start < start)
            pieces.append({span.start, start - span.start, span.flags});
        const int innerFrom = qMax(span.start, start);
        const int innerTo = qMin(spanEnd, end);
        pieces.append({innerFrom, innerTo - innerFrom,
                       static_cast<unsigned char>(span.flags ^ bit)});
        if (spanEnd > end)
            pieces.append({end, spanEnd - end, span.flags});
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
            rebuilt.append({span.start + charsAdded - charsRemoved, span.length, span.flags});
            continue;
        }
        if (span.start < position)
            rebuilt.append({span.start, position - span.start, span.flags});
        if (spanEnd > deleteEnd)
            rebuilt.append({position + charsAdded - charsRemoved, spanEnd - deleteEnd, span.flags});
    }
    if (charsAdded > 0 && m_pending)
        rebuilt.append({position, charsAdded, m_pending});
    m_spans = rebuilt;
    normalize();
}

void NativeComposeEditor::applyBlockFormats()
{
    if (!m_document)
        return;
    // The reference editor runs 14 px text on a 20 px line; TextEdit has no
    // public line-height property, so the fixed height lands as a block format
    // on every block (mail-compose.css:185-196).
    for (QTextBlock block = m_document->firstBlock(); block.isValid(); block = block.next()) {
        QTextBlockFormat format = block.blockFormat();
        if (qFuzzyCompare(format.lineHeight(), 20.0))
            continue;
        format.setLineHeight(20.0, QTextBlockFormat::FixedHeight);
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
            && merged.last().start + merged.last().length == span.start) {
            merged.last().length += span.length;
            continue;
        }
        merged.append(span);
    }
    m_spans = merged;
}

} // namespace workspace
