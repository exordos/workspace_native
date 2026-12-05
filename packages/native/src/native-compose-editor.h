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
    };

    using QObject::QObject;
    ~NativeComposeEditor() override;

    Q_INVOKABLE void attach(QQuickTextDocument *textDocument);
    Q_INVOKABLE void detach();

    // format is "bold", "italic" or "underline". A collapsed range flips the
    // pending caret format instead of painting a range.
    Q_INVOKABLE void toggle(const QString &format, int start, int end);
    Q_INVOKABLE bool active(const QString &format, int start, int end) const;

    // Recomputes the caret's pending format from the character to its left so
    // typed text inherits the formatting of where the caret sits.
    Q_INVOKABLE void setCaret(int position);

private:
    static int bitFor(const QString &format);

    unsigned char flagsAt(int position) const;
    void applyRange(int start, int end, unsigned char bit);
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
};

} // namespace workspace
