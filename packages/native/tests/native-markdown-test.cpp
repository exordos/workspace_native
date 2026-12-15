#include "native-markdown.h"
#include "native-notifications.h"
#include "mock-server.h"

#include <QTest>
#include <QElapsedTimer>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextOption>

using namespace workspace;
using namespace workspace::test;

class NativeMarkdownTest final : public QObject {
    Q_OBJECT
private slots:
    void notificationSummariesOnlyReplaceProtectedMarkdown_data()
    {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("expected");
        const auto target = QStringLiteral("urn:secret:v1:%1:%2:YWJj").arg(streamId, messageId);
        const QString ordinary = QStringLiteral("**See** [docs](https://example.test)");
        QTest::newRow("ordinary-markdown") << ordinary << ordinary;
        QTest::newRow("escaped-target") << QString("[label](%1)").arg(QString(target).replace(":", "%3A")) << QString("Encrypted fragment");
        QTest::newRow("image-target") << QString("before ![label](%1) after").arg(target) << QString("before Encrypted fragment after");
        const QString code = QStringLiteral("`[docs](https://example.test)`");
        QTest::newRow("literal-code") << code << code;
        const auto oversized = QString(40001, QLatin1Char('x')) + QStringLiteral(" [label](%1)").arg(target);
        QTest::newRow("oversized") << oversized << QString("Message is too large to display.");
    }

    void notificationSummariesOnlyReplaceProtectedMarkdown()
    {
        QFETCH(QString, source);
        QFETCH(QString, expected);
        NotificationCandidate candidate;
        candidate.owner = "owner"; candidate.messageUuid = messageId;
        candidate.streamUuid = streamId; candidate.streamPrivate = true;
        candidate.content = source;
        NotificationAggregateRegistry registry;
        const auto notification = registry.upsert(candidate, {});
        QVERIFY(notification);
        QCOMPARE(notification->body, expected);
    }

    void messageSpoilersKeepIndependentStateAndOpenInSummaries()
    {
        const QString source = "Before ||one|| and ||two||.\n\n```spoiler Details\n**bold** ||inner||\n```";
        NativeMarkdown renderer;
        const auto closed = renderer.render(source);
        const auto spans = closed.value("spoilers").toList();
        QCOMPARE(spans.size(), 3);
        const auto plain = closed.value("plain").toString();
        QVERIFY(!plain.contains("one"));
        QVERIFY(!plain.contains("two"));
        QVERIFY(!plain.contains("bold"));
        QVERIFY(plain.contains("Details"));
        const auto first = spans.first().toMap();
        QCOMPARE(plain.mid(first.value("start").toInt(), first.value("length").toInt()), first.value("label").toString());
        QVERIFY(renderer.reference(first.value("href").toString()).isEmpty());
        const auto opened = renderer.renderMessage(source, false, {"1", "3"});
        const auto revealed = opened.value("plain").toString();
        QVERIFY(revealed.contains("one"));
        QVERIFY(!revealed.contains("two"));
        QVERIFY(revealed.contains("bold"));
        QVERIFY(!revealed.contains("inner"));
        QVERIFY(renderer.renderMessage(source, false, {"3", "3.1"}).value("plain").toString().contains("inner"));
        const auto preview = renderer.renderPreview(source).value("plain").toString();
        for (const auto &word : {"one", "two", "bold", "inner"}) QVERIFY(preview.contains(word));
        QCOMPARE(renderer.render(source), closed);

        NotificationCandidate candidate;
        candidate.owner = "owner"; candidate.messageUuid = messageId;
        candidate.streamUuid = streamId; candidate.streamPrivate = true;
        candidate.content = source;
        NotificationAggregateRegistry registry;
        const auto notification = registry.upsert(candidate, {});
        QVERIFY(notification);
        QCOMPARE(notification->body, preview);
    }

    void inlineSpoilersRespectEscapesAndReferenceTokenBoundaries()
    {
        NativeMarkdown renderer;
        const QString source = R"(\|\|literal\|\| then ||concealed|| and ||**strong**|| and `\|code`)";
        const auto closed = renderer.render(source);
        const auto text = closed.value("plain").toString();
        QVERIFY2(text.contains("||literal||"), qPrintable(text));
        QVERIFY(!text.contains("concealed"));
        QVERIFY(text.contains("||strong||"));
        QVERIFY(text.contains(QStringLiteral("\\|code")));
        QCOMPARE(closed.value("spoilers").toList().size(), 1);
        QVERIFY(renderer.renderMessage(source, false, {"1"}).value("plain").toString().contains("concealed"));
    }

    void spoilerEscapesKeepReferenceStyleLinksIntact()
    {
        const auto result = NativeMarkdown().render(R"([a\|b] and ||hidden|| and \|\|literal\|\|

[a\|b]: https://example.com/test)");
        const auto html = result.value("html").toString();
        QVERIFY2(html.contains("href=\"https://example.com/test\""), qPrintable(html));
        QVERIFY(result.value("plain").toString().contains("a|b"));
        QCOMPARE(result.value("spoilers").toList().size(), 1);
    }

    void spoilerCodeAndUnmatchedBarsStayLiteral()
    {
        NativeMarkdown renderer;
        const QString source = "`||literal||` and |||| and unmatched ||\n\n```cpp\n||code||\n```\n\n~~~SpOiLeR\nbody\n~~~";
        const auto result = renderer.render(source);
        const auto plain = result.value("plain").toString();
        for (const auto &text : {"||literal||", "||||", "unmatched ||", "||code||", "Spoiler"})
            QVERIFY2(plain.contains(text), qPrintable(plain));
        QCOMPARE(result.value("spoilers").toList().size(), 1);
        QVERIFY(!plain.contains("body"));
        QVERIFY(renderer.renderPreview(source).value("plain").toString().contains("body"));
    }

    void editAttachmentExtractionUsesParsedMarkdown_data()
    {
        QTest::addColumn<QString>("body"); QTest::addColumn<QString>("editable"); QTest::addColumn<int>("cards");
        const QString file = "[report.txt](<urn:file:" + messageId + "?name=report.txt>)";
        const QString image = "![photo.png](<urn:image:" + returnedId + "?name=photo.png>)";
        const QString other = "[other.txt](<urn:file:" + returnedId + "?name=other.txt>)";
        QTest::newRow("empty") << QString() << QString() << 0;
        QTest::newRow("plain") << QString("Ordinary **text**") << QString("Ordinary **text**") << 0;
        QTest::newRow("leading-and-inline") << file + "\n" + other + "\nBefore " + image + " after"
            << "Before " + image + " after" << 3;
        QTest::newRow("trailing") << "Body\n\n" + file + "\n" + image + "\n\n" << QString("Body") << 2;
        QTest::newRow("only") << file + "\n" + image << QString() << 2;
        QTest::newRow("duplicates") << file + "\nBody " + file << file + "\nBody " + file << 1;
        QTest::newRow("inline-file") << "Body " + file << "Body " + file << 0;
        QTest::newRow("fenced") << "```md\n" + file + "\n" + image + "\n```" << "```md\n" + file + "\n" + image + "\n```" << 0;
        QTest::newRow("unterminated-fence") << "~~~\n" + image << "~~~\n" + image << 0;
        QTest::newRow("code-span") << "`" + image + "`" << "`" + image + "`" << 0;
        QTest::newRow("indented-code") << "    " + image << "    " + image << 0;
        QTest::newRow("escaped") << "\\" + image << "\\" + image << 0;
        QTest::newRow("nested") << "**" + image + "**" << "**" + image + "**" << 0;
        QTest::newRow("blockquote") << "> " + image << "> " + image << 0;
        QTest::newRow("external") << QString("[outside](https://example.com/file.png)") << QString("[outside](https://example.com/file.png)") << 0;
        QTest::newRow("malformed") << QString("![bad](urn:image:invalid)") << QString("![bad](urn:image:invalid)") << 0;
        QTest::newRow("empty-alt") << QString("Before ![](<urn:image:") + returnedId + ">) after"
            << QString("Before ![](<urn:image:") + returnedId + ">) after" << 1;
        QTest::newRow("unicode-and-escaped-label") << QString("[отчёт\\].txt](<urn:file:") + returnedId + "?name=report.txt>)\nТекст"
            << QString("Текст") << 1;
    }
    void editAttachmentExtractionUsesParsedMarkdown()
    {
        QFETCH(QString, body); QFETCH(QString, editable); QFETCH(int, cards);
        const auto result = NativeMarkdown().editContent(body);
        QCOMPARE(result.value("markdown").toString(), editable);
        QCOMPARE(result.value("attachments").toList().size(), cards);
        // Keeping the cards never duplicates references still present inline.
        const auto saved = NativeMarkdown::prependEditAttachments(editable, result.value("attachments").toList());
        const auto repeated = NativeMarkdown::prependEditAttachments(saved, result.value("attachments").toList());
        QCOMPARE(saved, repeated);
    }

    void removingOneRetainedAttachmentKeepsTheAnswerParagraph()
    {
        const QString first = "[first](<urn:file:" + messageId + ">)";
        const QString second = "[second](<urn:file:" + returnedId + ">)";
        const auto result = NativeMarkdown().editContent(first + "\n" + second + "\n\nAnswer");
        QCOMPARE(result.value("markdown").toString(), QString("Answer"));
        auto cards = result.value("attachments").toList();
        QCOMPARE(cards.size(), 2);
        cards.removeLast();
        QCOMPARE(NativeMarkdown::prependEditAttachments("Edited", cards), first + "\n\nEdited");
        QCOMPARE(NativeMarkdown::prependEditAttachments("Edited", {}), QString("Edited"));
    }

    void keepingOnlyATrailingAttachmentPreservesTheAnswerParagraph()
    {
        const QString first = "[first](<urn:file:" + messageId + ">)";
        const QString last = "[last](<urn:file:" + returnedId + ">)";
        const auto result = NativeMarkdown().editContent(first + "\n\nAnswer\n\n" + last);
        QCOMPARE(result.value("markdown").toString(), QString("Answer"));
        auto cards = result.value("attachments").toList();
        QCOMPARE(cards.size(), 2);
        cards.removeFirst();
        QCOMPARE(NativeMarkdown::prependEditAttachments("Edited", cards), last + "\n\nEdited");
    }

    void removingInlineAttachmentLeavesMatchingCodeAndEscapesUntouched()
    {
        const QString image = "![photo](<urn:image:" + messageId + ">)";
        const auto body = "Before " + image + " after\n\n`" + image + "`\n\n```\n" + image + "\n```\n\n\\" + image;
        QCOMPARE(NativeMarkdown().removeEditAttachment(body, image),
            "Before  after\n\n`" + image + "`\n\n```\n" + image + "\n```\n\n\\" + image);
    }

    void referenceStyleEditImagesUseResolvedMarkdown_data()
    {
        QTest::addColumn<QString>("image"); QTest::addColumn<QString>("definition");
        QTest::newRow("full") << QString("![photo][asset]") << QString("asset");
        QTest::newRow("collapsed") << QString("![photo][]") << QString("photo");
        QTest::newRow("shortcut") << QString("![photo]") << QString("photo");
        QTest::newRow("unicode") << QString("![Фото][фото]") << QString("фото");
        QTest::newRow("empty-alt") << QString("![][asset]") << QString("asset");
    }
    void referenceStyleEditImagesUseResolvedMarkdown()
    {
        QFETCH(QString, image); QFETCH(QString, definition);
        const QString urn = "urn:image:" + returnedId + "?name=photo.png";
        const auto suffix = "\n\n[" + definition + "]: " + urn;
        const auto body = "Before " + image + " after\n\n`" + image + "`\n\n\\" + image + suffix;
        NativeMarkdown parser;
        const auto result = parser.editContent(body);
        QCOMPARE(result.value("markdown").toString(), body);
        const auto cards = result.value("attachments").toList();
        QCOMPARE(cards.size(), 1);
        QCOMPARE(cards[0].toMap().value("reference").toString(), urn);
        QCOMPARE(cards[0].toMap().value("markdown").toString(), image);
        QCOMPARE(NativeMarkdown::prependEditAttachments(body, cards), body);
        QCOMPARE(parser.removeEditAttachment(body, image), "Before  after\n\n`" + image + "`\n\n\\" + image + suffix);
        // The pinned extractor leaves reference-style boundary images with the
        // definitions they require, instead of stripping them like direct URNs.
        const auto standalone = image + suffix;
        QCOMPARE(parser.editContent(standalone).value("markdown").toString(), standalone);
        QCOMPARE(parser.editContent(standalone).value("attachments").toList().size(), 1);
        const auto unresolved = "![photo][missing]" + suffix;
        QCOMPARE(parser.editContent(unresolved).value("attachments").toList().size(), 0);
    }

    void duplicatedBoundaryAttachmentKeepsItsRetainedRole()
    {
        const QString file = "[report.txt](<urn:file:" + returnedId + "?name=report.txt>)";
        const auto result = NativeMarkdown().editContent(file + "\nBefore " + file + " after\n\n" + file);
        QCOMPARE(result["attachments"].toList().size(), 1);
        // The leading duplicate stays editable, but the trailing line was
        // extracted. Editing the former must not silently discard the latter.
        const auto cards = NativeMarkdown::updateEditAttachments("Edited text", result["attachments"].toList());
        QCOMPARE(NativeMarkdown::prependEditAttachments("Edited text", cards), file + "\nEdited text");
    }

    void inlineCardsFollowParsedTextAndKeepUnchangedIds()
    {
        const QString first = "![first](<urn:image:" + messageId + "?name=first.png>)";
        const QString second = "![second](<urn:image:" + returnedId + "?name=second.png>)";
        const auto result = NativeMarkdown().editContent("Before " + first + " and " + second + " after");
        auto cards = result["attachments"].toList(); QCOMPARE(cards.size(), 2);
        auto value = cards[0].toMap(); value["id"] = "first-card"; cards[0] = value;
        value = cards[1].toMap(); value["id"] = "second-card"; cards[1] = value;
        auto updated = NativeMarkdown::updateEditAttachments("Changed " + second + " text", cards);
        QCOMPARE(updated.size(), 1); QCOMPARE(updated[0].toMap()["id"].toString(), QString("second-card"));
        QVERIFY(NativeMarkdown::updateEditAttachments("`" + first + "`\n\n\\" + second, cards).isEmpty());
        updated = NativeMarkdown::updateEditAttachments("New " + first + " text", {});
        QCOMPARE(updated.size(), 1); QVERIFY(!updated[0].toMap()["retained"].toBool());
        QCOMPARE(NativeMarkdown::prependEditAttachments("Deleted again", updated), QString("Deleted again"));
    }

    void messageDisplayLimitCountsUnicodeCodePoints_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::addColumn<int>("points");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("ascii-40000") << QString(40000, QLatin1Char('a')) << 40000 << true;
        const char32_t scalar = 0x1f642;
        QTest::newRow("astral-39988-fits-encrypted-wire")
            << QString::fromUcs4(&scalar, 1).repeated(39988) << 39988 << true;
        QTest::newRow("ascii-40001-rejected") << QString(40001, QLatin1Char('a')) << 40001 << false;
    }

    void messageDisplayLimitCountsUnicodeCodePoints()
    {
        QFETCH(QString, markdown); QFETCH(int, points); QFETCH(bool, accepted);
        QCOMPARE(markdown.toUcs4().size(), points);
        if (points == 39988) {
            QCOMPARE(markdown.size(), 79976);
            // Source envelope: 32-byte salt + UTF-8 text + 16-byte tag.
            // This is exactly the existing 213336-character HTTP wire cap.
            QCOMPARE(4 * ((markdown.toUtf8().size() + 48 + 2) / 3), 213336);
        }
        NativeMarkdown renderer;
        const auto rendered = renderer.render(markdown);
        if (accepted) {
            QVERIFY2(rendered.value("plain").toString() == markdown,
                "Valid codepoint-bounded text must remain visible/copyable, rather than diagnostic text");
            QTextDocument document; document.setHtml(rendered.value("html").toString());
            QVERIFY2(document.toPlainText() == markdown, "The native rich-text document must retain the complete valid text");
        } else {
            QVERIFY(rendered.value("plain").toString() != markdown);
            QVERIFY(rendered.value("plain").toString().size() <= 40000);
            QVERIFY(rendered.value("html").toString().size() <= 40000);
        }
    }

    void softAndHardLineBreaksStayInsideTheirParagraph_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::newRow("soft") << QString("**First line**\nSecond _line_");
        QTest::newRow("hard") << QString("**First line**  \nSecond _line_");
        QTest::newRow("crlf") << QString("**First line**\r\nSecond _line_");
    }
    void softAndHardLineBreaksStayInsideTheirParagraph()
    {
        QFETCH(QString, markdown);
        NativeMarkdown renderer;
        const auto html = renderer.render(markdown).value("html").toString();
        QTextDocument document;
        document.setHtml(html);
        QCOMPARE(document.blockCount(), 1);
        QCOMPARE(document.toPlainText(), QString("First line\nSecond line"));
        QCOMPARE(document.begin().blockFormat().bottomMargin(), 0);
        QVERIFY(html.contains("font-weight:700"));
        QVERIFY(html.contains("font-style:italic"));
    }

    void bubbleParagraphSpacingMatchesExistingDesktop()
    {
        NativeMarkdown renderer;
        QTextDocument document;
        document.setHtml(renderer.render("First paragraph\n\nSecond paragraph").value("html").toString());
        const auto first = document.begin();
        const auto second = first.next();
        QVERIFY(second.isValid());
        QCOMPARE(first.blockFormat().topMargin(), 0);
        QCOMPARE(first.blockFormat().bottomMargin(), 4);
        QCOMPARE(second.blockFormat().topMargin(), 0);
        QCOMPARE(second.blockFormat().bottomMargin(), 0);
    }

    // Issue #110 review r3: the fenced-block collector must copy a block's
    // content exactly as authored (leading blank lines survive) and must keep
    // adjacent fenced blocks as separate copy targets.
    void codeBlockCopyKeepsLeadingBlankLines()
    {
        NativeMarkdown renderer;
        QStringList deviations;
        const auto rendered = renderer.render("Before\n\n```bash\n\necho one\n```\n\nAfter");
        const auto blocks = rendered.value("codeBlocks").toList();
        if (blocks.size() != 1)
            deviations << QStringLiteral("expected one fenced block, got %1").arg(blocks.size());
        else
        {
            const auto text = blocks.first().toMap().value("text").toString();
            if (text != QStringLiteral("\necho one"))
                deviations << QStringLiteral("clipboard text [%1] != [\n\necho one] (displayed with markers)")
                              .arg(QString(text).replace('\n', QStringLiteral("<NL>")));
        }
        for (const auto &deviation : deviations)
            qWarning().noquote() << "codeBlockCopyKeepsLeadingBlankLines:" << deviation;
        QCOMPARE(deviations, QStringList{});
    }

    void adjacentFencedBlocksStaySeparateCopyTargets()
    {
        NativeMarkdown renderer;
        QStringList deviations;
        const auto rendered = renderer.render("```a\nx1\n```\n```b\ny2\n```");
        const auto blocks = rendered.value("codeBlocks").toList();
        if (blocks.size() != 2)
            deviations << QStringLiteral("expected two fenced copy targets, got %1 [%2]")
                          .arg(blocks.size())
                          .arg(QStringList([&]{ QStringList all; for (const auto &b : blocks) all << b.toMap().value("text").toString().replace('\n', QStringLiteral("<NL>")); return all; }()).join(QStringLiteral("; ")));
        else
        {
            const auto first = blocks.at(0).toMap();
            const auto second = blocks.at(1).toMap();
            if (first.value("text").toString() != QStringLiteral("x1"))
                deviations << QStringLiteral("first target text [%1] != [x1]").arg(first.value("text").toString());
            if (second.value("text").toString() != QStringLiteral("y2"))
                deviations << QStringLiteral("second target text [%1] != [y2]").arg(second.value("text").toString());
            const auto firstStart = first.value("start").toInt();
            const auto secondStart = second.value("start").toInt();
            if (firstStart >= secondStart)
                deviations << QStringLiteral("second target start %1 must follow first %2").arg(secondStart).arg(firstStart);
        }
        for (const auto &deviation : deviations)
            qWarning().noquote() << "adjacentFencedBlocksStaySeparateCopyTargets:" << deviation;
        QCOMPARE(deviations, QStringList{});
    }

    void mediaTextPartsCarryTheirOwnCodeBlocks()
    {
        NativeMarkdown renderer;
        QStringList deviations;
        const auto rendered = renderer.render("Before\n\n![shot.png](urn:image:"
            + messageId + "?name=shot.png)\n\n```bash\nsed -i copy-part\n```\n\nAfter");
        const auto parts = rendered.value("parts").toList();
        if (parts.size() != 3)
            deviations << QStringLiteral("expected text/image/text parts, got %1").arg(parts.size());
        else
        {
            if (parts.at(0).toMap().contains("codeBlocks"))
                deviations << QStringLiteral("the leading text part unexpectedly carries code blocks");
            const auto trailing = parts.at(2).toMap();
            const auto blocks = trailing.value("codeBlocks").toList();
            if (blocks.size() != 1)
                deviations << QStringLiteral("the trailing text part carries %1 copy targets, expected 1").arg(blocks.size());
            else
            {
                const auto block = blocks.first().toMap();
                if (block.value("text").toString() != QStringLiteral("sed -i copy-part"))
                    deviations << QStringLiteral("part copy text [%1] != [sed -i copy-part]").arg(block.value("text").toString());
                if (block.value("start").toInt() != 0)
                    deviations << QStringLiteral("part copy start %1 is not 0 (offsets must be part-relative)").arg(block.value("start").toInt());
            }
        }
        for (const auto &deviation : deviations)
            qWarning().noquote() << "mediaTextPartsCarryTheirOwnCodeBlocks:" << deviation;
        QCOMPARE(deviations, QStringList{});
    }

    void lineBreakCorrectionPreservesTaskMarkersAndCodeLines()
    {
        NativeMarkdown renderer;
        const auto rendered = renderer.render("- [x] done\n- [ ] todo\n\n```cpp\nint x=1;\nreturn x;\n```\n\nFinal\nparagraph");
        QTextDocument document;
        document.setHtml(rendered.value("html").toString());
        const auto checked = document.begin(), unchecked = checked.next();
        QVERIFY(checked.textList());
        QVERIFY(unchecked.textList());
        QCOMPARE(checked.blockFormat().marker(), QTextBlockFormat::MarkerType::Checked);
        QCOMPARE(unchecked.blockFormat().marker(), QTextBlockFormat::MarkerType::Unchecked);
        const auto code = unchecked.next();
        // #131: exported code lines must stay breakable inside the bubble;
        // each source line remains its own wrappable block.
        QVERIFY(!code.blockFormat().nonBreakableLines());
        QCOMPARE(code.text(), QString("int x=1;"));
        QCOMPARE(code.next().text(), QString("return x;"));
        QCOMPARE(code.next().next().text(), QString("Final\u2028paragraph"));
        QCOMPARE(rendered.value("plain").toString(), QString("done\ntodo\nint x=1;\nreturn x;\nFinal\nparagraph"));
    }

    void longCodeLinesAndUnbrokenTokensStayInsideTheBubbleWidth()
    {
        // #131 regression: a long monospace exception trace painted past the
        // bubble's right edge. Qt rich text never breaks a non-breakable line
        // (Text.Wrap already maps to the word-boundary-or-anywhere mode), so
        // every rendered block must be breakable and must lay out inside the
        // width the message view provides.
        NativeMarkdown renderer;
        const QString trace = QStringLiteral(
            "Unknown storage exception: LockNotAvailable('canceling statement due to lock timeout') "
            "CONTEXT: process_00_lockwait AAAAAAAAAAAAAAAAA______________________________________LONGTOKEN______________________________________END");
        struct Case { const char *name; QString markdown; };
        const QList<Case> cases{
            {"fenced-trace", QStringLiteral("```text\n") + trace + QStringLiteral("\nCONTEXT: retry deadline exceeded\n```")},
            {"indented-trace", QStringLiteral("    ") + trace},
            {"paragraph-token", QStringLiteral("See ") + trace + QStringLiteral(" above.")},
            {"mixed-prose", QStringLiteral("Startup failed:\n\n```text\n") + trace
                + QStringLiteral("\n```\n\nPlease retry.")}
        };
        const qreal bubbleTextWidth = 320;
        for (const auto &entry : cases) {
            const auto rendered = renderer.render(entry.markdown);
            QVERIFY2(rendered.value("plain").toString().contains("LockNotAvailable"), entry.name);
            QTextDocument document;
            document.setDocumentMargin(0);
            document.setHtml(rendered.value("html").toString());
            for (auto block = document.begin(); block.isValid(); block = block.next())
                QVERIFY2(!block.blockFormat().nonBreakableLines(),
                    QStringLiteral("%1: exported line must stay breakable: %2")
                        .arg(entry.name, block.text()).toUtf8().constData());
            QTextOption option;
            option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            document.setDefaultTextOption(option);
            document.setTextWidth(bubbleTextWidth);
            QVERIFY2(document.size().width() <= bubbleTextWidth + 2.0,
                QStringLiteral("%1: wrapped layout width %2 exceeds %3: %4")
                    .arg(entry.name).arg(document.size().width()).arg(bubbleTextWidth)
                    .arg(rendered.value("html").toString()).toUtf8().constData());
        }
    }

    void secretReferenceLabelsAndEnvelopesNeverEnterRenderedOutput_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::newRow("unknown-version") << "[DO NOT DISPLAY](urn:secret:v99:synthetic-envelope)";
        QTest::newRow("malformed") << "[DO NOT DISPLAY](urn:secret:malformed)";
        QTest::newRow("formatted-label") << "[**DO NOT** DISPLAY](urn:secret:v1:synthetic-envelope)";
        QTest::newRow("image-label") << "![DO NOT DISPLAY](urn:secret:v99:synthetic-envelope)";
        QTest::newRow("bom-prefixed-target") << QString("[DO NOT DISPLAY](<\ufeffurn:secret:v99:synthetic-envelope>)");
    }

    void secretReferenceLabelsAndEnvelopesNeverEnterRenderedOutput()
    {
        QFETCH(QString, markdown);
        NativeMarkdown renderer;
        const auto output = renderer.render(markdown);
        for (const auto &key : {"html", "plain"}) {
            const auto text = output.value(key).toString();
            QVERIFY(!text.contains("DO NOT"));
            QVERIFY(!text.contains("DISPLAY"));
            QVERIFY(!text.contains("synthetic-envelope"));
            QVERIFY(!text.contains("urn:secret:"));
            QCOMPARE(text.count("Encrypted fragment"), 1);
        }
    }

    void preservesWorkspaceSoftLineBreaksAndFrontMatterText()
    {
        NativeMarkdown renderer;
        QCOMPARE(renderer.render("one\ntwo").value("plain").toString(), "one\ntwo");
        QVERIFY(renderer.render("---\ntitle: keep this message\n---\nBody").value("plain").toString().contains("title: keep this message"));
    }

    void githubFormattingIsNativeRichText()
    {
        NativeMarkdown renderer;
        const auto result = renderer.render("**Strong** and _emphasis_ and ~~removed~~\n\n- first\n- second\n\n```cpp\nint x = 1;\n```\n\n| A | B |\n| --- | --- |\n| 1 | 2 |");
        const auto html = result.value("html").toString();
        QVERIFY(html.contains("font-weight:700"));
        QVERIFY2(html.contains("font-style:italic"), qPrintable(html));
        QVERIFY(html.contains("line-through"));
        QVERIFY(html.contains("<ul"));
        // #131: code blocks are exported as wrappable divs carrying the
        // monospace face, never as non-breakable <pre> blocks.
        QVERIFY(!html.contains("<pre"));
        QVERIFY(html.contains("<div"));
        QVERIFY(html.contains("font-family:'monospace'"));
        QVERIFY(html.contains("<table"));
        QVERIFY(result.value("plain").toString().contains("int x = 1;"));
    }

    void rawHtmlAndUnsafeProtocolsCannotExecuteOrReadResources()
    {
        NativeMarkdown renderer;
        const auto html = renderer.render("<script>alert(1)</script>\n<img src='file:///etc/passwd'>\n\n[local](file:///etc/passwd) [script](javascript:alert) [data](data:text/html,evil) [app](ew://evil)\n\n![secret](file:///etc/passwd) ![remote](https://example.invalid/track.png)").value("html").toString();
        QVERIFY(!html.contains("<script"));
        QVERIFY(!html.contains("<img"));
        QVERIFY(!html.contains("href=\"file:"));
        QVERIFY(!html.contains("href=\"javascript:"));
        QVERIFY(!html.contains("href=\"data:"));
        QVERIFY(!html.contains("href=\"ew:"));
        QVERIFY(html.contains("secret"));
        QVERIFY(html.contains("remote"));
        QVERIFY(html.contains("&lt;script&gt;"));
    }

    void typedWorkspaceReferencesKeepExactIdentity()
    {
        NativeMarkdown renderer;
        const auto parsed = renderer.reference("urn:topic:" + streamId + ":" + topicId);
        QCOMPARE(parsed.value("kind").toString(), "topic");
        QCOMPARE(parsed.value("stream").toString(), streamId);
        QCOMPARE(parsed.value("id").toString(), topicId);
        QCOMPARE(renderer.reference("urn:quote:" + messageId + "?text=hello%20world").value("text").toString(), "hello world");
        const auto html = renderer.render("[Alice](urn:user:" + userId + ") ![screenshot](urn:image:" + messageId + "?name=screen.png)").value("html").toString();
        QVERIFY(html.contains("urn:user:" + userId));
        QVERIFY(html.contains("urn:image:" + messageId));
        QVERIFY(!html.contains("<img"));
        QVERIFY(renderer.reference("urn:topic:" + streamId + ":bad").isEmpty());
        QVERIFY(renderer.reference("urn:user:" + userId + "?token=bad").isEmpty());
        QVERIFY(renderer.reference("urn:quote:" + messageId + "?other=x").isEmpty());
        QVERIFY(renderer.reference("urn:user:not-a-uuid").isEmpty());
    }

    void sourceUrlUrnsOnlyAllowCredentialFreeWebLinks()
    {
        NativeMarkdown renderer;
        QCOMPARE(renderer.reference("urn:url:https://example.invalid/path?q=one%20two").value("kind").toString(), "external");
        QVERIFY(renderer.reference("https://user:password@example.invalid").isEmpty());
        QVERIFY(renderer.reference("urn:url:file:///etc/passwd").isEmpty());
        QVERIFY(renderer.reference("urn:url:https://example.invalid/a b").isEmpty());
        QVERIFY(renderer.reference("https://example.invalid\n").isEmpty());
    }

    void standaloneImagePartsPreserveSafeTextAndCaption()
    {
        NativeMarkdown renderer;
        const auto urn = "urn:image:" + messageId + "?name=sample.png&content_type=image%2Fpng&w=96&h=64&size=230";
        const auto output = renderer.render("**Before** image\n\n![sample](" + urn + ")\n\n_After_ image");
        const auto parts = output.value("parts").toList();
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[0].toMap().value("kind").toString(), QString("text"));
        QCOMPARE(parts[0].toMap().value("plain").toString(), QString("Before image"));
        QVERIFY(parts[0].toMap().value("html").toString().contains("font-weight:700"));
        const auto image = parts[1].toMap();
        QCOMPARE(image.value("kind").toString(), QString("image"));
        QCOMPARE(image.value("id").toString(), messageId);
        QCOMPARE(image.value("reference").toString(), urn);
        QCOMPARE(image.value("label").toString(), QString("sample"));
        QCOMPARE(image.value("width").toInt(), 96); QCOMPARE(image.value("height").toInt(), 64);
        QCOMPARE(parts[2].toMap().value("kind").toString(), QString("text"));
        QCOMPARE(parts[2].toMap().value("plain").toString(), QString("After image"));
        QVERIFY(parts[2].toMap().value("html").toString().contains("font-style:italic"));
        for (int i : {0, 2}) {
            QTextDocument document; document.setHtml(parts[i].toMap().value("html").toString());
            QCOMPARE(document.blockCount(), 1);
            QCOMPARE(document.lastBlock().blockFormat().bottomMargin(), qreal(0));
            QVERIFY(!parts[i].toMap().value("html").toString().contains("<img"));
        }
        // Legacy copy/link presentation remains the same safe document.
        QCOMPARE(output.value("plain").toString(), QString("Before image\nsample\nAfter image"));
        QVERIFY(!output.value("html").toString().contains("<img"));
        QVERIFY(output.value("html").toString().contains("urn:image:" + messageId));
        QCOMPARE(renderer.render("**Before** image\n\n![sample](" + urn + ")\n\n_After_ image"), output);
    }

    void webComposerImageLinesRenderWithTheirCaption()
    {
        NativeMarkdown renderer;
        const auto first = "![first](urn:image:" + messageId + ")";
        const auto secondId = QStringLiteral("99999999-9999-4999-8999-999999999994");
        const auto second = "![second](urn:image:" + secondId + ")";
        const auto parts = renderer.render(first + "\n" + second + "\nCaption").value("parts").toList();
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts[0].toMap().value("id").toString(), messageId);
        QCOMPARE(parts[1].toMap().value("id").toString(), secondId);
        QCOMPARE(parts[2].toMap().value("kind").toString(), QString("text"));
        QCOMPARE(parts[2].toMap().value("plain").toString(), QString("Caption"));
    }

    void imageOnlyPartsHaveNoInventedCaptionOrEmptyTextRun()
    {
        NativeMarkdown renderer;
        const auto parts = renderer.render("![filename.png](urn:image:" + messageId + ")").value("parts").toList();
        QCOMPARE(parts.size(), 1);
        QCOMPARE(parts[0].toMap().value("kind").toString(), QString("image"));
        QCOMPARE(parts[0].toMap().value("label").toString(), QString("filename.png"));
        QVERIFY(!parts[0].toMap().contains("html"));
    }

    void nestedMixedAndUntrustedImagesKeepSafeFallback_data()
    {
        QTest::addColumn<QString>("markdown");
        const auto image = "![image](urn:image:" + messageId + ")";
        QTest::newRow("mixed-inline") << QString("before ") + image + " after";
        QTest::newRow("adjacent-composition") << image + " " + image;
        QTest::newRow("quoted") << QString("> ") + image;
        QTest::newRow("list") << QString("- ") + image;
        QTest::newRow("table") << QString("| A |\n|---|\n| ") + image + " |";
        QTest::newRow("code") << QString("```\n") + image + "\n```";
        QTest::newRow("remote") << QString("![remote](https://example.invalid/track.png)");
        QTest::newRow("local") << QString("![local](file:///does-not-exist.png)");
        QTest::newRow("raw-html") << QString("<img src='urn:image:") + messageId + "'>";
        QTest::newRow("malformed") << QString("![bad](urn:image:not-a-uuid)");
    }
    void nestedMixedAndUntrustedImagesKeepSafeFallback()
    {
        QFETCH(QString, markdown);
        NativeMarkdown renderer;
        const auto result = renderer.render(markdown);
        QVERIFY2(result.value("parts").toList().isEmpty(), qPrintable(result.value("html").toString()));
        QVERIFY(!result.value("html").toString().contains("<img"));
    }

    void secretFragmentsCannotLeakThroughNewImageParts()
    {
        NativeMarkdown renderer;
        const auto output = renderer.render("[**HIDDEN LABEL**](urn:secret:v99:synthetic-envelope)\n\n![image](urn:image:" + messageId + ")\n\nAfter");
        QCOMPARE(output.value("parts").toList().size(), 3);
        const auto serialized = QJsonDocument::fromVariant(output).toJson(QJsonDocument::Compact);
        QVERIFY(!serialized.contains("HIDDEN")); QVERIFY(!serialized.contains("LABEL"));
        QVERIFY(!serialized.contains("urn:secret:")); QVERIFY(!serialized.contains("synthetic-envelope"));
        QVERIFY(serialized.contains("Encrypted fragment"));
    }

    void boundedCacheKeepsFormattingConsistent()
    {
        NativeMarkdown renderer;
        const auto first = renderer.render("**first**");
        for (int i = 0; i < 150; ++i)
            renderer.render(QString::number(i));
        QCOMPARE(renderer.render("**first**"), first);
        QVERIFY(renderer.render(QString(50000, 'a')).value("plain").toString().size() <= 40000);
    }

    // Gallery collection must apply the renderer's own size guard: a body
    // that render() refuses as too large must not contribute media
    // references, or hidden references enter the gallery and trigger
    // downloads for content the user can never see (issue #203, exo-review
    // finding B). The guard counts Unicode code points, not UTF-16 units,
    // exactly as the renderer's rejection path does.
    void galleryCollectionRefusesBodiesTheRendererRejects_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::addColumn<bool>("collects");
        const QString image = QStringLiteral("\n\n![sample](urn:image:") + messageId + QStringLiteral(")\n\n");
        QCOMPARE(image.size(), 61);
        QTest::newRow("codepoints-40000-accepted")
            << image + QString(40000 - image.size(), QLatin1Char('a')) << true;
        QTest::newRow("codepoints-40001-rejected")
            << image + QString(40001 - image.size(), QLatin1Char('a')) << false;
        const char32_t scalar = 0x1f642;
        // 61 + 39,000 surrogate pairs + 1,500 BMP chars = 40,561 code points
        // in 79,561 UTF-16 units: the old UTF-16-unit scan bound (80,000)
        // would still have collected this body.
        QTest::newRow("surrogate-pairs-over-codepoint-limit")
            << image + QString::fromUcs4(&scalar, 1).repeated(39000)
               + QString(1500, QLatin1Char('a')) << false;
        // 61 + 39,900 pairs = 39,961 code points in 79,861 UTF-16 units:
        // near the unit bound but code-point legal, so it must be collected.
        QTest::newRow("surrogate-pairs-under-codepoint-limit")
            << image + QString::fromUcs4(&scalar, 1).repeated(39900) << true;
    }
    void galleryCollectionRefusesBodiesTheRendererRejects()
    {
        QFETCH(QString, markdown);
        QFETCH(bool, collects);
        NativeMarkdown renderer;
        // Same guard on both entry points: every rejected row must hit the
        // renderer's own too-large diagnostic (captured from a pure-text
        // body the renderer is known to refuse), and every accepted row
        // must render normally.
        const QString tooLargeText =
            renderer.render(QString(40001, QLatin1Char('a'))).value("plain").toString();
        const auto rendered = renderer.render(markdown);
        if (collects) {
            QVERIFY2(rendered.value("plain").toString() != tooLargeText,
                "Accepted rows must not hit the renderer's too-large path");
        } else {
            QVERIFY2(rendered.value("plain").toString() == tooLargeText,
                "Rejected rows must hit the renderer's too-large path");
        }
        const auto refs = renderer.mediaReferences(markdown);
        if (collects) {
            QCOMPARE(refs.size(), 1);
            QCOMPARE(refs.first().toMap().value("kind").toString(), QStringLiteral("image"));
            QCOMPARE(refs.first().toMap().value("id").toString(), messageId);
        } else {
            QVERIFY2(refs.isEmpty(),
                "References inside a body too large to render must not enter the gallery");
        }
    }

    // Issue #109 review F1 (cid 4639284110): a mention link whose label carries
    // formatting (MD4C emits <a href="urn:user:.."><strong>Na</strong>me</a>)
    // must still gain the mention treatment: urn recorded, "@" prefix, while a
    // silent formatted anchor keeps no prefix.
    void mentionFormatedLabelsGainChipTreatment()
    {
        NativeMarkdown renderer;
        const QString uuid = QStringLiteral("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
        const auto out = renderer.render(
            "Lead [**Na**me](urn:user:" + uuid + ") tail [**Qui**et](urn:user:" + uuid + " \"silent\")");
        const auto html = out.value("html").toString();
        const auto plain = out.value("plain").toString();
        const auto mentions = out.value("mentions").toStringList();
        QStringList problems;
        // Both anchors (the regular and the silent one) are recorded, matching
        // the unformatted-label behavior the renderer already had.
        if (mentions.size() != 2 || mentions.at(0) != QStringLiteral("urn:user:") + uuid
            || mentions.at(1) != QStringLiteral("urn:user:") + uuid)
            problems << QStringLiteral("mentions=%1").arg(mentions.join(","));
        if (!plain.contains("@Name"))
            problems << QStringLiteral("plain=%1").arg(plain);
        if (html.contains("@Quiet") || html.contains(">@Qui"))
            problems << QStringLiteral("silent got prefix: %1").arg(html);
        if (!plain.contains("Quiet"))
            problems << QStringLiteral("silent label missing: %1").arg(plain);
        for (const auto &problem : problems)
            qWarning().noquote() << "F1 witness:" << problem;
        QCOMPARE(problems, QStringList{});
    }

    // Issue #109 review F5 (cid 4639284135): repeated entities inside a
    // mention label made the escaping regex backtrack exponentially
    // (repeated-entity + nested-tag labels produced 2^n failed match paths
    // on the render path). Parsing must stay bounded: the old regex needs
    // multiple minutes for this 27-entity adversarial label, so a generous
    // 1 s ceiling cannot be reached by any linear-time implementation.
    void mentionEscapingParsesWithoutBacktracking()
    {
        NativeMarkdown renderer;
        const QString uuid = QStringLiteral("99999999-8888-4777-9666-555555555555");
        QString label;
        for (int i = 0; i < 20; ++i)
            label += QStringLiteral("& ");
        label += QStringLiteral("**x**");
        QString markdown;
        for (int i = 0; i < 60; ++i)
            markdown += QStringLiteral(" a [") + label + QStringLiteral("](urn:user:") + uuid + QStringLiteral(")");
        QElapsedTimer clock;
        clock.start();
        const auto out = renderer.render(markdown);
        const auto elapsed = clock.elapsed();
        QVERIFY2(elapsed < 250,
            qPrintable(QStringLiteral("render took %1 ms; backtracking regex suspected").arg(elapsed)));
        QCOMPARE(out.value("mentions").toStringList().size(), 60);
    }

    // Issue #109 round-4 review N1 (cid 4640681088): the plainLabel decoder
    // turns escaped angle brackets back into literal characters, so the
    // anchor rewrite must re-escape the label before importing it into the
    // rendered HTML. A label containing literal "<b>" / "&" sequences must
    // keep its visible text and the urn link, while the plain-text label
    // exposed to the view stays decoded (the locator searches plain text).
    void mentionLabelHtmlStaysLiteralText()
    {
        NativeMarkdown renderer;
        const QString uuid = QStringLiteral("8f14e45f-ceea-467f-a9d1-3f8f2c1a9b7d");
        const auto out = renderer.render("Hi [A<b>B</b>&C](urn:user:" + uuid + ")");
        const auto html = out.value("html").toString();
        const auto plain = out.value("plain").toString();
        QStringList problems;
        if (out.value("mentions").toStringList() != QStringList{QStringLiteral("urn:user:") + uuid})
            problems << QStringLiteral("mentions=%1").arg(out.value("mentions").toStringList().join(","));
        // The painted text keeps the literal characters instead of importing
        // the label as markup (a lost "A<b>" read as "@ABC" bolding "B").
        if (!plain.contains(QStringLiteral("@A<b>B</b>&C")))
            problems << QStringLiteral("plain=%1").arg(plain);
        // The exported anchor span carries the escaped label text.
        if (!html.contains(QStringLiteral("A&lt;b&gt;B&lt;/b&gt;&amp;C")))
            problems << QStringLiteral("html=%1").arg(html);
        if (!html.contains(QStringLiteral("urn:user:") + uuid))
            problems << QStringLiteral("link lost: %1").arg(html);
        // The decoded plain label stays intact for the view-side locator.
        const auto labels = out.value("mentionLabels").toStringList();
        if (labels.size() != 1 || labels.first() != QStringLiteral("@A<b>B</b>&C"))
            problems << QStringLiteral("labels=%1").arg(labels.join(","));
        for (const auto &problem : problems)
            qWarning().noquote() << "N1 witness:" << problem;
        QCOMPARE(problems, QStringList{});
    }

    // Issue #109 round-4 review N2 (cid 4640681111): the entity decoder
    // searched the remaining label for a semicolon for every ampersand, so a
    // long label without semicolons rescanned its suffix quadratically on the
    // UI render path. Measured at the renderer's 40000 code point body cap:
    // one 39000-ampersand label cost ~30 ms in that loop alone (render total
    // ~39 ms), while the single-pass decoder adds well under 1 ms to a ~9 ms
    // baseline render.
    // Issue #1075: the wall-clock budget (elapsed < 20 ms) that guarded this
    // contract read 20 ms on a loaded CI runner with the linear decoder intact
    // (solo green x10), exactly the font/host-independent-timing pitfall of
    // issue #16. The timing oracle is replaced by the deterministic
    // scan-steps witness: the entity decoder reads every label character
    // through a counted view (a constant small number of visits per
    // character, ~117k steps here) and any character search a future edit
    // introduces must go through the same counted view - the removed
    // quadratic rescan pattern measures n^2/2 = 7.6e8 steps on this fixture
    // and is witnessed red.
    void mentionLabelEntityDecodeStaysLinear()
    {
        NativeMarkdown renderer;
        const QString uuid = QStringLiteral("7c9e6679-7425-40de-944b-e07fc1f90ae7");
        const QString label(39000, QLatin1Char('&'));
        NativeMarkdown::resetEntityDecoderScanStepsForTest();
        const auto out = renderer.render("[" + label + "](urn:user:" + uuid + ")");
        const auto steps = NativeMarkdown::entityDecoderScanStepsForTest();
        QVERIFY2(steps > 0, "entity decoder reported no scan steps; the witness seam is dead");
        QVERIFY2(steps < 1000000,
            qPrintable(QStringLiteral("entity decoder took %1 scan steps; quadratic semicolon rescan suspected").arg(steps)));
        QCOMPARE(out.value("mentions").toStringList().size(), 1);
    }

    // #1117: grammar builders per sticker.api.ts:7-13,34 (workspace_ui 593a1206).
    void buildStickerMarkdownEmitsCanonicalGrammar()
    {
        const QString uuid = QStringLiteral("7c9e6679-7425-40de-944b-e07fc1f90ae7");
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(uuid),
                 QStringLiteral("![sticker](urn:sticker:%1)").arg(uuid));
        // Surrounding whitespace is trimmed and the accepted id is lowercased.
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(
                     QStringLiteral("  7C9E6679-7425-40DE-944B-E07FC1F90AE7  ")),
                 QStringLiteral("![sticker](urn:sticker:%1)").arg(uuid));
        // Bad or empty ids yield the empty string (the send then no-ops).
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(QString()), QString());
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(QStringLiteral("")), QString());
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(QStringLiteral("not-a-uuid")), QString());
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(
                     QStringLiteral("7c9e6679-7425-40de-944b-e07fc1f90ae")), QString());
        QCOMPARE(NativeMarkdown::buildStickerMarkdown(
                     QStringLiteral("urn:sticker:7c9e6679-7425-40de-944b-e07fc1f90ae7")), QString());
    }

    // #1117: draft guard mirroring containsStickerMarkdown (sticker.api.ts:45-47).
    void containsStickerReferenceMirrorsTheReferenceGuard()
    {
        const QString uuid = QStringLiteral("7c9e6679-7425-40de-944b-e07fc1f90ae7");
        QVERIFY(NativeMarkdown::containsStickerReference(
            QStringLiteral("![sticker](urn:sticker:%1)").arg(uuid)));
        // Any label, optional whitespace after the paren, case-insensitive,
        // ANYWHERE in the body - and the id is intentionally not validated.
        QVERIFY(NativeMarkdown::containsStickerReference(
            QStringLiteral("hello ![x](  urn:STICKER:not-even-an-id) world")));
        QVERIFY(NativeMarkdown::containsStickerReference(
            QStringLiteral("![](urn:sticker:x)")));
        // Non-matches: bare urn mention without markdown, empty id, plain text.
        QVERIFY(!NativeMarkdown::containsStickerReference(
            QStringLiteral("see urn:sticker:no-markdown-here")));
        QVERIFY(!NativeMarkdown::containsStickerReference(
            QStringLiteral("![sticker](urn:sticker:)")));
        QVERIFY(!NativeMarkdown::containsStickerReference(
            QStringLiteral("plain draft text")));
        QVERIFY(!NativeMarkdown::containsStickerReference(QString()));
    }

    // #1118 (docs/NATIVE_DESKTOP_STICKER_MESSAGES.md): the sticker grammar is
    // the reference chain STICKER_MARKDOWN_PATTERN + WORKSPACE_STICKER_URN_
    // PATTERN + isWorkspaceUuid from sticker.api.ts at workspace_ui
    // 593a1206 (parseStickerFromContent -> parseStickerUrn). Whole-content
    // match, case-insensitive on the keyword, urn scheme and id; the id is
    // returned lowercased; anything else - surrounding text, a non-sticker
    // urn, a non-UUID id or a colon-carrying suffix - resolves to empty.
    void stickerReferenceGrammar()
    {
        const QString uuid = QStringLiteral("3f2a1b0c-9d8e-4f70-a1b2-c3d4e5f60718");
        // Positive rows.
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:%1)").arg(uuid)), uuid);
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![Sticker](URN:Sticker:%1)").arg(uuid.toUpper())), uuid);
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("  ![sticker](urn:sticker:%1) \n").arg(uuid)), uuid);
        // Negative rows: partial matches never count as a sticker.
        QCOMPARE(NativeMarkdown::stickerReference(QString()), QString());
        QCOMPARE(NativeMarkdown::stickerReference(QStringLiteral("plain text")), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("look ![sticker](urn:sticker:%1)").arg(uuid)), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:%1) extra").arg(uuid)), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:%1))").arg(uuid)), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("[sticker](urn:sticker:%1)").arg(uuid)), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:stream:%1)").arg(uuid)), QString());
        // Negative rows: the id must be a canonical Workspace UUID.
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:not-a-uuid)")), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:%1:extra)").arg(uuid)), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker:)")), QString());
        QCOMPARE(NativeMarkdown::stickerReference(
            QStringLiteral("![sticker](urn:sticker: 3f2a1b0c-9d8e-4f70-a1b2-c3d4e5f60718)")), QString());
    }

    void neutralEscapeKeepsLongReferenceLabelsIntact()
    {
        // #1596 review round 6 (PR #1600 finding r4914979235): while the private-use
        // character escape ran on the MARKDOWN source before parsing, a reference label
        // carrying a bare U+E110 grew by one code unit per occurrence, and a label already
        // at the parser's label-length limit fell apart into literal text. The escape now
        // runs only at the render-document insertion seam, so the Markdown source must
        // reach md4c with the label length untouched and the reference must resolve.
        NativeMarkdown renderer;
        const QString label = QString(998, QLatin1Char('a')) + QChar(0xE110);
        const QString source = QStringLiteral("[VISIBLE][%1]\n\n[%1]: https://example.com/")
            .arg(label);
        const auto preview = renderer.renderPreview(source, false, true);
        const auto plain = preview.value("plain").toString();
        QCOMPARE(plain, QStringLiteral("VISIBLE"));
        QVERIFY(!plain.contains(QLatin1Char('[')));
    }
};

QTEST_MAIN(NativeMarkdownTest)
#include "native-markdown-test.moc"
