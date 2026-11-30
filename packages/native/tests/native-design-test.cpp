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
};

QTEST_MAIN(NativeDesignTest)
#include "native-design-test.moc"
