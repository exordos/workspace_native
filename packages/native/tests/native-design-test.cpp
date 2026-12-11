#include <QColor>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QTest>
#include <QtMath>

static QString readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString{};
}

static QColor sourceColor(const QString &value)
{
    static const QRegularExpression rgba("^rgba\\(([0-9]+),\\s*([0-9]+),\\s*([0-9]+),\\s*([0-9.]+)\\)$");
    const auto match = rgba.match(value);
    if (!match.hasMatch())
        return QColor(value);
    auto result = QColor(match.captured(1).toInt(), match.captured(2).toInt(), match.captured(3).toInt());
    result.setAlphaF(match.captured(4).toFloat());
    return result;
}

class NativeDesignTest final : public QObject {
    Q_OBJECT
private slots:
    void iconRastersLeaveRoomForFractionalPlacement()
    {
        Q_INIT_RESOURCE(native_icons);
        const QDir resources(":/workspace/icons");
        const auto files = resources.entryList({"*.svg"}, QDir::Files);
        QVERIFY(!files.isEmpty());
        const auto referencePath = QFINDTESTDATA("../../web/src");
        QVERIFY(!referencePath.isEmpty());
        const QDir reference(referencePath);
        const QStringList sourceDirectories{"shared/assets/icons", "features/encrypted-chat-message/assets",
                                           "features/encrypted-chat-info/assets"};
        // The extra viewBox space is 1/26 of each raster dimension. Partial
        // coverage is expected on the outer pixel of small or shallow icons.
        const auto maximumEdgeAlpha = [](int extent) {
            return qCeil(qMax(0.0, 1.0 - extent / 26.0) * 255) + 12;
        };
        for (const auto &name : files) {
            const auto path = resources.filePath(name);
            QString source;
            for (const auto &directory : sourceDirectories) {
                const auto candidate = reference.filePath(directory + '/' + name);
                if (QFile::exists(candidate)) {
                    source = candidate;
                    break;
                }
            }
            QVERIFY2(!source.isEmpty(), qPrintable(name));
            QImageReader native(path), original(source);
            QVERIFY(original.size().isValid());
            QCOMPARE(native.size(), original.size());
            for (const int extent : {16, 24, 36}) {
                QImageReader reader(path);
                const QSize size = native.size().scaled(QSize(extent, extent), Qt::KeepAspectRatio);
                QVERIFY2(size.isValid(), qPrintable(path));
                reader.setScaledSize(size);
                const auto image = reader.read();
                QVERIFY2(!image.isNull(), qPrintable(reader.errorString()));
                QCOMPARE(image.size(), size);
                int horizontalEdgeAlpha = 0;
                int verticalEdgeAlpha = 0;
                int inkAlpha = 0;
                for (int y = 0; y < size.height(); ++y) {
                    for (int x = 0; x < size.width(); ++x) {
                        const int alpha = qAlpha(image.pixel(x, y));
                        if (y == 0 || y == size.height() - 1)
                            horizontalEdgeAlpha = qMax(horizontalEdgeAlpha, alpha);
                        if (x == 0 || x == size.width() - 1)
                            verticalEdgeAlpha = qMax(verticalEdgeAlpha, alpha);
                        inkAlpha = qMax(inkAlpha, alpha);
                    }
                }
                const auto detail = QStringLiteral("%1 at %2x%3 px has edge alpha %4/%5")
                    .arg(name).arg(size.width()).arg(size.height()).arg(horizontalEdgeAlpha).arg(verticalEdgeAlpha);
                QVERIFY2(horizontalEdgeAlpha <= maximumEdgeAlpha(size.height()), qPrintable(detail));
                QVERIFY2(verticalEdgeAlpha <= maximumEdgeAlpha(size.width()), qPrintable(detail));
                QVERIFY2(inkAlpha > 0, qPrintable(path));
            }
        }
    }

    void palettesMatchExistingDesktopSource()
    {
        QQmlEngine engine;
        const auto nativePath = QFINDTESTDATA("../qml/NativeTheme.qml");
        QVERIFY(!nativePath.isEmpty());
        QQmlComponent component(&engine, QUrl::fromLocalFile(nativePath));
        QScopedPointer<QObject> theme(component.create());
        QVERIFY2(theme, qPrintable(component.errorString()));
        const auto palettes = theme->property("palettes").value<QJSValue>();
        for (const auto *id : {"orange-warm", "blue-cold", "blue-mist", "emerald-chat"}) {
            const auto sourcePath = QFINDTESTDATA(qPrintable(QString("../../web/src/shared/lib/themes/%1.ts").arg(id)));
            const auto source = readFile(sourcePath);
            QVERIFY2(!source.isEmpty(), id);
            const auto native = palettes.property(QString::fromLatin1(id));
            QVERIFY(native.isObject());
            for (const auto *mode : {"light", "dark"}) {
                const QRegularExpression section(QString::fromLatin1(mode) + ":\\s*\\{([\\s\\S]*?)\\n\\s*\\}");
                const auto match = section.match(source);
                QVERIFY2(match.hasMatch(), mode);
                const QRegularExpression token("(?:\"([^\"]+)\"|([a-zA-Z0-9_-]+))\\s*:\\s*\"([^\"]+)\"");
                auto tokens = token.globalMatch(match.captured(1));
                const auto nativeMode = native.property(QString::fromLatin1(mode));
                int count = 0;
                while (tokens.hasNext()) {
                    const auto entry = tokens.next();
                    const auto key = entry.captured(1).isEmpty() ? entry.captured(2) : entry.captured(1);
                    const auto expected = sourceColor(entry.captured(3));
                    const auto raw = nativeMode.property(key).toVariant();
                    const auto actual = raw.canConvert<QColor>() ? raw.value<QColor>() : QColor(raw.toString());
                    const auto location = QString("%1.%2.%3").arg(id, mode, key);
                    QVERIFY2(expected.isValid() && actual.isValid(), qPrintable(location));
                    QVERIFY2(actual == expected, qPrintable(location + ": " + actual.name(QColor::HexArgb)
                                                           + " != " + expected.name(QColor::HexArgb)));
                    ++count;
                }
                QVERIFY(count >= 44);
                QCOMPARE(nativeMode.toVariant().toMap().size(), count);
            }
        }
    }

    void dividerTopicLinksMeetWcagContrastOnHistoryBackground()
    {
        const auto mainPath = QFINDTESTDATA("../qml/Main.qml");
        QVERIFY(!mainPath.isEmpty());
        const auto source = readFile(mainPath);
        QVERIFY(!source.isEmpty());
        const auto themePath = QFINDTESTDATA("../qml/NativeTheme.qml");
        QVERIFY(!themePath.isEmpty());
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(themePath));
        QScopedPointer<QObject> theme(component.create());
        QVERIFY2(theme, qPrintable(component.errorString()));
        const auto palettes = theme->property("palettes").value<QJSValue>();
        // WCAG 2.2 relative luminance contrast ratio.
        const auto contrastRatio = [](const QColor &foreground, const QColor &background) {
            const auto luminance = [](const QColor &color) {
                const auto channel = [](int value) {
                    const double scaled = value / 255.0;
                    return scaled <= 0.03928 ? scaled / 12.92 : qPow((scaled + 0.055) / 1.055, 2.4);
                };
                return 0.2126 * channel(color.red()) + 0.7152 * channel(color.green())
                     + 0.0722 * channel(color.blue());
            };
            const double first = luminance(foreground);
            const double second = luminance(background);
            return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
        };
        // The aggregate-history message divider and the service-row divider each
        // render a 12 px interactive topic label over the history surface (`bg`).
        // The resting (non-hover) color token must clear the WCAG AA threshold
        // in every palette and mode: the muted foreground only reached 2.42:1 in
        // Blue Cold light and 3.69:1 in dark (issue #1192).
        struct Variant { const char *anchor; const char *endMarker; };
        const Variant variants[] = {
            { "id: topicDivider", "onClicked: root.controller.selectTopic(messageRow" },
            { "id: serviceTopicDivider", "onClicked: root.controller.selectTopic(viewRow" },
        };
        static const QRegularExpression directColor("root\\.colors\\[\"([a-z-]+)\"\\]");
        static const QRegularExpression restingTernary("\\? \"[a-z-]+\" : \"([a-z-]+)\"\\]");
        for (const auto &variant : variants) {
            const QString anchor = QLatin1String(variant.anchor);
            const auto start = source.indexOf(anchor);
            QVERIFY2(start >= 0, qPrintable(anchor));
            const auto end = source.indexOf(QLatin1String(variant.endMarker), start);
            QVERIFY2(end > start, qPrintable(anchor));
            const auto block = source.mid(start, end - start);
            const auto label = block.indexOf("font.pixelSize: 12");
            QVERIFY2(label >= 0, qPrintable(anchor));
            const auto colorAt = block.indexOf("color: root.colors[", label);
            QVERIFY2(colorAt >= 0, qPrintable(anchor));
            const auto expression = block.mid(colorAt, 160);
            QString token;
            const auto ternary = restingTernary.match(expression);
            if (ternary.hasMatch())
                token = ternary.captured(1); // the non-hover resting branch
            else
                token = directColor.match(expression).captured(1);
            QVERIFY2(!token.isEmpty(), qPrintable(anchor + " label color not found"));
            for (const auto *id : { "orange-warm", "blue-cold", "blue-mist", "emerald-chat" }) {
                for (const auto *mode : { "light", "dark" }) {
                    const auto palette = palettes.property(QLatin1String(id)).property(QLatin1String(mode));
                    const QColor foreground(palette.property(token).toString());
                    const QColor background(palette.property(QStringLiteral("bg")).toString());
                    const auto location = QStringLiteral("%1 %2.%3 label %4 on bg")
                                              .arg(anchor, QLatin1String(id), QLatin1String(mode), token);
                    QVERIFY2(foreground.isValid() && background.isValid(), qPrintable(location));
                    const auto ratio = contrastRatio(foreground, background);
                    QVERIFY2(ratio >= 4.5, qPrintable(location
                        + QStringLiteral(" = %1:1 below 4.5:1").arg(ratio, 0, 'f', 2)));
                }
            }
        }
    }

    void dividerTopicLinksKeepReadableOnChatWallpapers()
    {
        // #1495 finding 1: the WCAG rest colour is paint-safe on the solid
        // history surface but not over a chat background image - on dark
        // artwork the bare text-primary label fell to ~1.22:1. Whenever a
        // background image is active each divider label must sit on an opaque
        // palette surface chip (padding included), so the label keeps its
        // WCAG AA ratio against that chip in every palette and mode.
        const auto mainPath = QFINDTESTDATA("../qml/Main.qml");
        QVERIFY(!mainPath.isEmpty());
        const auto source = readFile(mainPath);
        QVERIFY(!source.isEmpty());
        const auto themePath = QFINDTESTDATA("../qml/NativeTheme.qml");
        QVERIFY(!themePath.isEmpty());
        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(themePath));
        QScopedPointer<QObject> theme(component.create());
        QVERIFY2(theme, qPrintable(component.errorString()));
        const auto palettes = theme->property("palettes").value<QJSValue>();
        const auto contrastRatio = [](const QColor &foreground, const QColor &background) {
            const auto luminance = [](const QColor &color) {
                const auto channel = [](int value) {
                    const double scaled = value / 255.0;
                    return scaled <= 0.03928 ? scaled / 12.92 : qPow((scaled + 0.055) / 1.055, 2.4);
                };
                return 0.2126 * channel(color.red()) + 0.7152 * channel(color.green())
                     + 0.0722 * channel(color.blue());
            };
            const double first = luminance(foreground);
            const double second = luminance(background);
            return (qMax(first, second) + 0.05) / (qMin(first, second) + 0.05);
        };
        struct Variant { const char *anchor; const char *endMarker; };
        const Variant variants[] = {
            { "id: topicDivider", "onClicked: root.controller.selectTopic(messageRow" },
            { "id: serviceTopicDivider", "onClicked: root.controller.selectTopic(viewRow" },
        };
        static const QRegularExpression chipColor(
            "color: root\\.chatBackgroundUrl\\.length > 0 \\? root\\.colors\\[\"([a-z-]+)\"\\] : \"transparent\"");
        static const QRegularExpression chipPadding(
            "horizontalPadding: root\\.chatBackgroundUrl\\.length > 0");
        for (const auto &variant : variants) {
            const QString anchor = QLatin1String(variant.anchor);
            const auto start = source.indexOf(anchor);
            QVERIFY2(start >= 0, qPrintable(anchor));
            const auto end = source.indexOf(QLatin1String(variant.endMarker), start);
            QVERIFY2(end > start, qPrintable(anchor));
            const auto block = source.mid(start, end - start);
            const auto chip = chipColor.match(block);
            QVERIFY2(chip.hasMatch(), qPrintable(anchor + " has no gated surface chip"));
            QVERIFY2(chipPadding.match(block).hasMatch(),
                     qPrintable(anchor + " chip lacks gated horizontal padding"));
            const QString surfaceToken = chip.captured(1);
            QVERIFY2(block.contains("color: root.colors[\"text-primary\"]"),
                     qPrintable(anchor + " label rest colour changed"));
            for (const auto *id : { "orange-warm", "blue-cold", "blue-mist", "emerald-chat" }) {
                for (const auto *mode : { "light", "dark" }) {
                    const auto palette = palettes.property(QLatin1String(id)).property(QLatin1String(mode));
                    const QColor foreground = sourceColor(palette.property(QStringLiteral("text-primary")).toString());
                    const QColor surface = sourceColor(palette.property(surfaceToken).toString());
                    const auto location = QStringLiteral("%1 %2.%3 label on chip %4")
                                              .arg(anchor, QLatin1String(id), QLatin1String(mode), surfaceToken);
                    QVERIFY2(foreground.isValid() && surface.isValid(), qPrintable(location));
                    QVERIFY2(surface.alpha() == 255, qPrintable(location + " surface is not opaque"));
                    const auto ratio = contrastRatio(foreground, surface);
                    QVERIFY2(ratio >= 4.5, qPrintable(location
                        + QStringLiteral(" = %1:1 below 4.5:1").arg(ratio, 0, 'f', 2)));
                }
            }
        }
    }
};

QTEST_MAIN(NativeDesignTest)
#include "native-design-test.moc"
