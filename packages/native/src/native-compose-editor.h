#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QQuickTextDocument>
#include <QVector>

class QSyntaxHighlighter;
class QTextDocument;

namespace workspace {

// #1325 compose editor core: owns the formatting ledger (bold/italic/underline
// spans over the plain-text body) and paints it through the layout-format
// channel the chat composer typography already uses. Draft persistence keeps
// seeing the plain text unchanged; docs/NATIVE_DESKTOP_MAIL_COMPOSE_EDITOR.md.
class NativeComposeEditor : public QObject
{
    Q_OBJECT

public:
    struct Span
    {
        int start = 0;
        int length = 0;
        unsigned char flags = 0;
        // #1327 value attributes (reference foreColor/fontSize are SET
        // operations, unlike the toggle bit flags): 0 means unset /
        // inherit-the-base. color indexes the shared hex table, size stores
        // the pixel size directly (10..48).
        unsigned char color = 0;
        unsigned char size = 0;
    };

    Q_PROPERTY(bool boldActive READ boldActive NOTIFY selectionFormatsChanged)
    Q_PROPERTY(bool italicActive READ italicActive NOTIFY selectionFormatsChanged)
    Q_PROPERTY(bool underlineActive READ underlineActive NOTIFY selectionFormatsChanged)
    Q_PROPERTY(bool strikeThroughActive READ strikeThroughActive NOTIFY selectionFormatsChanged)

    using QObject::QObject;
    ~NativeComposeEditor() override;

    Q_INVOKABLE void attach(QQuickTextDocument *textDocument);
    Q_INVOKABLE void detach();

    // format is "bold", "italic", "underline" or "strikeThrough". A collapsed
    // range flips the pending caret format instead of painting a range.
    Q_INVOKABLE void toggle(const QString &format, int start, int end);
    Q_INVOKABLE bool active(const QString &format, int start, int end) const;

    // #1327 toolbar SET operations (reference mail-compose-toolbar.ui.tsx):
    // colorIndex is 0 (default) .. 6 (purple) over the shared hex table,
    // pixelSize is one of the seven menu sizes or 0 for default. A collapsed
    // range stores the pending caret value instead of painting.
    Q_INVOKABLE void setForeColor(int colorIndex, int start, int end);
    Q_INVOKABLE void setFontSize(int pixelSize, int start, int end);
    // Reads for the menu checked states and the size button caption.
    Q_INVOKABLE int fontSizeAt(int position) const;
    Q_INVOKABLE int foreColorIndexAt(int position) const;

    // Selection mirror for the toolbar pressed states (reference
    // activeCommands read from the editor): QML publishes the live
    // selection/caret so the boldActive-style properties can answer
    // without the caller re-passing the range.
    Q_INVOKABLE void setSelection(int start, int end);
    bool boldActive() const;
    bool italicActive() const;
    bool underlineActive() const;
    bool strikeThroughActive() const;

    // Recomputes the caret's pending format from the character to its left so
    // typed text inherits the formatting of where the caret sits.
    Q_INVOKABLE void setCaret(int position);

    // #1327 slice 3 block formats (reference formatBlock/justify*/indent/
    // outdent/insertOrderedList/insertUnorderedList commands, see
    // mail-compose-toolbar.ui.tsx:200-232 @ad280b0). The ledger lives in
    // custom QTextBlockFormat properties, so splits inherit and deletes drop
    // for free (the document rebases it). style: 0 p, 1 h1, 2 h2, 3 h3;
    // alignment: 0 left, 1 center, 2 right, 3 justify; list: 0 none,
    // 1 numbered, 2 bulleted; kind: 0 none, 1 quote, 2 code.
    Q_INVOKABLE void setBlockStyle(int style, int start, int end);
    Q_INVOKABLE void setBlockAlignment(int alignment, int start, int end);
    Q_INVOKABLE void indentBlocks(int start, int end);
    Q_INVOKABLE void outdentBlocks(int start, int end);
    Q_INVOKABLE void toggleList(int listType, int start, int end);
    Q_INVOKABLE void toggleBlockKind(int kind, int start, int end);
    Q_INVOKABLE int blockStyleAt(int position) const;
    Q_INVOKABLE int blockAlignmentAt(int position) const;
    Q_INVOKABLE int blockIndentAt(int position) const;
    Q_INVOKABLE int listAt(int position) const;
    Q_INVOKABLE int blockKindAt(int position) const;

signals:
    void selectionFormatsChanged();

private:
    static int bitFor(const QString &format);

    unsigned char flagsAt(int position) const;
    bool activeAtBit(unsigned char bit) const;
    int spanIndexAt(int position) const;
    unsigned char colorAt(int position) const;
    unsigned char sizeAt(int position) const;
    void applyRange(int start, int end, unsigned char bit);
    void applyValueRange(int start, int end, unsigned char Span::*field, unsigned char value);
    void onContentsChange(int position, int charsRemoved, int charsAdded);
    void applyBlockFormats();
    void reformat();
    void normalize();

    // QPointer: the highlighter is owned by the QTextDocument, which may die
    // before this object when the whole QML subtree is torn down; deleting a
    // child of an already-freed document is the segfault this guard prevents.
    QPointer<QSyntaxHighlighter> m_highlighter;
    QPointer<QTextDocument> m_document;
    QMetaObject::Connection m_contentsConnection;
    QMetaObject::Connection m_blocksConnection;
    QVector<Span> m_spans;
    unsigned char m_pending = 0;
    int m_selStart = -1;
    int m_selEnd = -1;
    unsigned char m_pendingColor = 0;
    unsigned char m_pendingSize = 0;
};

} // namespace workspace
