#include "native-compose-editor.h"

#include <algorithm>
#include <QColor>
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
constexpr unsigned char strikeBit = 1u << 3;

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
            && merged.last().color == span.color
            && merged.last().size == span.size
            && merged.last().start + merged.last().length == span.start) {
            merged.last().length += span.length;
            continue;
        }
        merged.append(span);
    }
    m_spans = merged;
}

} // namespace workspace
