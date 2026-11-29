#include "native-message-typography.h"

#include <algorithm>
#include <QFontInfo>
#include <QRawFont>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextDocument>

namespace workspace {

#ifdef Q_OS_LINUX
namespace {

constexpr auto ubuntuSans = QLatin1String("Ubuntu Sans");

class UbuntuSansMessageBold final : public QSyntaxHighlighter
{
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

private:
    void highlightBlock(const QString &) override
    {
        const QTextBlock block = currentBlock();
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QFont source = fragment.charFormat().font();
            if (source.weight() != QFont::Bold)
                continue;

            const QFontInfo resolved(source);
            const auto boldStyle = source.italic() ? QLatin1String("Bold Italic") : QLatin1String("Bold");
            if (resolved.family() != ubuntuSans || resolved.styleName() != boldStyle)
                continue;

            // Request the same named face below Qt FreeType's synthetic bold
            // threshold. The extra layout format leaves the document intact.
            QFont namedFace = source;
            namedFace.setStyleName(resolved.styleName());
            namedFace.setWeight(QFont::DemiBold);
            const QRawFont raw = QRawFont::fromFont(namedFace);
            if (raw.familyName() != ubuntuSans || raw.styleName() != boldStyle
                || raw.fontTable("fvar").isEmpty())
                continue;

            // Keep Qt's ordinary bold and font fallback for mixed-font spans.
            const auto codePoints = fragment.text().toUcs4();
            if (std::any_of(codePoints.cbegin(), codePoints.cend(),
                            [&raw](char32_t codePoint) { return !raw.supportsCharacter(codePoint); }))
                continue;

            QTextCharFormat paintFormat;
            paintFormat.setFontStyleName(resolved.styleName());
            paintFormat.setFontWeight(QFont::DemiBold);
            setFormat(fragment.position() - block.position(), fragment.length(), paintFormat);
        }
    }
};

} // namespace
#endif

void NativeMessageTypography::attach(QQuickTextDocument *textDocument) const
{
#ifdef Q_OS_LINUX
    auto *document = textDocument ? textDocument->textDocument() : nullptr;
    if (document && QFontInfo(document->defaultFont()).family() == ubuntuSans
        && !QRawFont::fromFont(document->defaultFont()).fontTable("fvar").isEmpty())
        (new UbuntuSansMessageBold(document))->rehighlight();
#else
    Q_UNUSED(textDocument);
#endif
}

} // namespace workspace
