#include "native-app.h"
#include "native-draft-service.h"
#include "native-drafts.h"
#include "native-message-dust.h"
#include "support/native-test-harness.h"

#include <QCursor>
#include <QInputMethodEvent>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QUuid>

namespace {

QString rowId(int number)
{
    return QStringLiteral("a42be000-0000-4000-8000-%1").arg(number + 1, 12, 16, QLatin1Char('0'));
}

QJsonObject row(int index, bool own = false)
{
    auto result = message(QStringLiteral("Message %1 in the Native chat.").arg(index), rowId(index));
    result["created_at"] = QDateTime::fromString("2026-01-02T10:00:00Z", Qt::ISODate)
        .addSecs(index).toString(Qt::ISODateWithMs);
    result["author_uuid"] = own ? userId : QStringLiteral("a42be001-0000-4000-8000-000000000001");
    result["is_own"] = own;
    return result;
}

QQuickItem *visualItem(QQuickItem *parent, const QString &name)
{
    if (parent->objectName() == name) return parent;
    for (auto *child : parent->childItems())
        if (auto *found = visualItem(child, name)) return found;
    return nullptr;
}

struct Chat {
    static constexpr int InitialCount = 40;
    static constexpr int Incoming = InitialCount + 1;
    static constexpr int Outgoing = InitialCount + 2;
    QTemporaryDir state;
    NativeDraftService draftStorage{state.filePath("drafts")};
    NativeDrafts drafts{&draftStorage};
    Fixture fixture;
    NativePreferences preferences{state.filePath("settings.ini")};
    QQmlApplicationEngine engine;
    QQuickWindow *window = nullptr;
    QJsonArray history;
    bool rejectDelete = false;

    explicit Chat(int lineCount = 0)
    {
        preferences.setMode("light");
        for (int i = 0; i < InitialCount; ++i) {
            auto message = row(i, i == InitialCount - 1);
            if (lineCount && i == InitialCount - 1) {
                QStringList lines;
                for (int line = 1; line <= lineCount; ++line)
                    lines << QStringLiteral("Line %1 of the message being deleted.").arg(line);
                message["payload"] = QJsonObject{{"kind", "markdown"},
                    {"content", lines.join(QStringLiteral("  \n"))}};
            }
            history.append(message);
        }
        fixture.controller.useDrafts(&drafts);
        fixture.messages = [this](const Request &request) {
            const auto path = request.target.path();
            if (request.method == "POST" && path.endsWith("/messages/")) {
                auto sent = row(Outgoing, true);
                sent["payload"] = request.body.value("payload");
                history.append(sent);
                return Response{sent};
            }
            if (request.method == "DELETE")
                return Response{QJsonObject{}, rejectDelete ? 400 : 200};
            if (path.endsWith(rowId(Outgoing))) return Response{history.last()};
            if (QUrlQuery(request.target).queryItemValue("read") == "false")
                return Response{QJsonArray{}};
            return Response{history};
        };
    }

    bool open()
    {
        if (!state.isValid()) return false;
        loadNativeUi(engine, &fixture.controller, &preferences);
        window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        if (!window) return false;
        window->resize(1100, 780);
        window->requestActivate();
        if (!QTest::qWaitForWindowExposed(window) || !fixture.start()) return false;
        fixture.controller.setRealtimeMode(true);
        const auto settled = QTest::qWaitFor([this] {
            auto *list = item("messageList");
            return list && list->property("openingApplied").toBool()
                && !list->property("positioning").toBool();
        }, 5000);
        if (!settled) {
            auto *list = item("messageList");
            qWarning() << "The history did not open" << fixture.controller.selectedTopic()
                       << fixture.controller.messages().size() << fixture.controller.notice()
                       << (list ? list->property("openingApplied") : QVariant())
                       << (list ? list->property("positioning") : QVariant())
                       << fixture.controller.conversationOpening();
            return false;
        }
        auto *list = item("messageList");
        if (!visibleBubble(InitialCount - 1))
            QMetaObject::invokeMethod(list, "scrollToLatest");
        const auto atEnd = QTest::qWaitFor([this, list] {
            return visibleBubble(InitialCount - 1) && !list->property("positioning").toBool();
        }, 5000);
        if (!atEnd)
            qWarning() << "The newest row did not reach the viewport" << fixture.controller.messages().size()
                       << list->property("count") << list->property("contentY") << list->height();
        return atEnd;
    }

    QQuickItem *item(const QString &name) const { return visualItem(window->contentItem(), name); }
    QQuickItem *bubble(int n) const { return item("message-" + rowId(n)); }

    bool visibleBubble(int n) const
    {
        const auto *candidate = bubble(n);
        auto *list = item("messageList");
        return candidate && candidate->isVisible()
            && list->boundingRect().intersects(candidate->mapRectToItem(list, candidate->boundingRect()));
    }

    bool realtime(QJsonObject payload, const QString &kind)
    {
        payload["kind"] = kind;
        return fixture.controller.applyRealtimeEvent({{"project_id", projectId}, {"user_uuid", userId},
            {"uuid", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"payload", payload}});
    }
};

}

class ChatMotionWindowTest final : public NativeControllerTestHarness {
    Q_OBJECT
private slots:
    void tailMotion_data()
    {
        QTest::addColumn<bool>("outgoing");
        QTest::addColumn<int>("scrollAngle");
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<bool>("reducedMotion");
        QTest::addColumn<bool>("resizeOnConfirmation");
        QTest::newRow("peer-at-bottom") << false << 0 << true << false << false;
        QTest::newRow("send-at-bottom") << true << 0 << true << false << false;
        QTest::newRow("send-at-bottom-during-resize") << true << 0 << true << false << true;
        QTest::newRow("peer-above-bottom") << false << 1200 << true << false << false;
        QTest::newRow("peer-near-bottom") << false << 36 << true << false << false;
        QTest::newRow("disabled") << false << 0 << false << false << false;
        QTest::newRow("system-reduced-motion") << false << 0 << true << true << false;
    }

    void tailMotion()
    {
        QFETCH(bool, outgoing);
        QFETCH(int, scrollAngle);
        QFETCH(bool, enabled);
        QFETCH(bool, reducedMotion);
        QFETCH(bool, resizeOnConfirmation);
        Chat chat;
        chat.preferences.setChatAnimations(enabled);
        if (reducedMotion) chat.preferences.setPrefersReducedMotionOverride(true);
        QVERIFY(chat.open());
        auto *list = chat.item("messageList");
        if (scrollAngle) {
            const auto start = list->property("contentY").toReal();
            const auto center = list->mapToScene(list->boundingRect().center());
            QCursor::setPos(chat.window->mapToGlobal(center.toPoint()));
            QTest::mouseMove(chat.window, center.toPoint());
            QTest::wheelEvent(chat.window, center, QPoint(0, scrollAngle));
            QTRY_VERIFY(list->property("contentY").toReal() < start - 10);
            if (scrollAngle < 120)
                QVERIFY(list->property("contentY").toReal() > start - 80);
        } else {
            QTRY_VERIFY(list->property("exactTailFollow").toBool());
        }

        QSignalSpy moved(list, SIGNAL(tailMotionProgressChanged()));
        QVERIFY(moved.isValid());
        const auto previousTop = chat.bubble(Chat::InitialCount - 1)
            ? chat.bubble(Chat::InitialCount - 1)->mapToItem(list, QPointF()).y() : 0;
        const auto readingY = list->property("contentY").toReal();
        if (outgoing) {
            auto *editor = chat.item("messageComposer");
            QVERIFY(editor);
            editor->forceActiveFocus();
            QInputMethodEvent text;
            text.setCommitString("A message sent from the composer");
            QCoreApplication::sendEvent(editor, &text);
            QTRY_VERIFY(chat.fixture.controller.canSend());
            auto *send = chat.item("sendButton");
            QVERIFY(send && send->isEnabled());
            bool resizedWhileConfirming = false;
            QMetaObject::Connection resize;
            const auto disconnectResize = qScopeGuard([&] { QObject::disconnect(resize); });
            if (resizeOnConfirmation) {
                auto &controller = chat.fixture.controller;
                resize = QObject::connect(&controller, &NativeController::draftChanged, list, [&] {
                    if (resizedWhileConfirming || !controller.draft().isEmpty()) return;
                    // Clearing the draft can resize the composer before
                    // messagesChanged publishes the confirmed row.
                    list->setHeight(list->height() - 24);
                    resizedWhileConfirming = list->property("positioning").toBool();
                });
            }
            QTest::mouseClick(chat.window, Qt::LeftButton, {},
                send->mapToScene(send->boundingRect().center()).toPoint());
            // The new delegate can exist before the queued viewport pass
            // has assigned the motion to it.
            QTRY_COMPARE(list->property("outgoingMotionId").toString(), rowId(Chat::Outgoing));
            QTRY_VERIFY(chat.visibleBubble(Chat::Outgoing));
            if (resizeOnConfirmation) QVERIFY(resizedWhileConfirming);
            const auto lift = list->property("outgoingMotionDistance").toReal();
            if (resizeOnConfirmation)
                QVERIFY(lift + list->property("tailMotionDistance").toReal() > 10);
            else
                QVERIFY(lift > 0);
        } else {
            auto incoming = row(Chat::Incoming);
            QVERIFY(chat.realtime(incoming, "message.created"));
            QTRY_COMPARE(chat.fixture.controller.messages().size(), Chat::InitialCount + 1);
        }

        if (enabled && !reducedMotion && !scrollAngle) {
            QTRY_VERIFY(moved.size() >= 4);
            QTRY_COMPARE(list->property("tailMotionProgress").toReal(), 1.0);
            QVERIFY(list->property("tailMotionDistance").toReal() > 10);
            QVERIFY(chat.bubble(Chat::InitialCount - 1)->mapToItem(list, QPointF()).y() < previousTop - 10);
            QTRY_VERIFY(chat.visibleBubble(outgoing ? Chat::Outgoing : Chat::Incoming));
        } else {
            QTRY_VERIFY(!list->property("positioning").toBool());
            QCOMPARE(moved.size(), 0);
            if (scrollAngle)
                QVERIFY(qAbs(list->property("contentY").toReal() - readingY) <= 1);
        }
    }

    void confirmedVisibleDeletion_data()
    {
        QTest::addColumn<int>("lineCount");
        QTest::newRow("short-message") << 0;
        QTest::newRow("long-message") << 16;
        QTest::newRow("taller-than-two-viewports") << 256;
    }

    void confirmedVisibleDeletion()
    {
        QFETCH(int, lineCount);
        Chat chat(lineCount);
        QVERIFY(chat.open());
        auto *effect = qobject_cast<NativeMessageDust *>(chat.item("messageDust"));
        QVERIFY(effect);
        QSignalSpy visibility(effect, &QQuickItem::visibleChanged);
        QSignalSpy progress(effect, SIGNAL(progressChanged()));
        QSignalSpy deletion(&chat.fixture.controller, &NativeController::messageDeleted);
        QVERIFY(progress.isValid());

        const int last = Chat::InitialCount - 1;
        chat.rejectDelete = true;
        chat.fixture.controller.deleteMessage(rowId(last));
        QTRY_VERIFY(chat.fixture.controller.error().contains(QStringLiteral("Could not delete")));
        QVERIFY(chat.bubble(last));
        QCOMPARE(visibility.size(), 0);

        chat.rejectDelete = false;
        QVERIFY(chat.visibleBubble(last));
        const auto *list = chat.item("messageList");
        const auto *bubble = chat.bubble(last);
        const auto bubbleBounds = bubble->mapRectToItem(list, bubble->boundingRect());
        const auto visibleBounds = bubbleBounds.intersected(list->boundingRect());
        const auto visibleOrigin = list->mapToScene(visibleBounds.topLeft()).toPoint();
        if (lineCount) QVERIFY(bubbleBounds.height() > 240);
        if (lineCount == 256) QVERIFY(bubbleBounds.height() > 2 * list->height());
        const auto original = lineCount == 256 ? chat.window->grabWindow()
            .scaled(chat.window->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : QImage{};
        chat.fixture.controller.deleteMessage(rowId(last));
        QTRY_COMPARE(deletion.size(), 1);
        QTRY_VERIFY(visibility.size() >= 1);
        QTRY_VERIFY(progress.size() >= 4);
        if (lineCount == 256)
            QVERIFY(effect->height() <= list->height() + 240);
        // Inspect the painted overlay mid-effect. A plume contains many
        // separate grains outside the original bubble instead of large tiles.
        QVERIFY(QTest::qWaitFor([effect] {
            return effect->property("progress").toDouble() >= 0.47;
        }, 800));
        QVERIFY(effect->isVisible());
        QImage image(QSizeF(effect->width(), effect->height()).toSize(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        {
            QPainter painter(&image);
            effect->paint(&painter);
        }
        const int padding = qRound((effect->height() - visibleBounds.height()) / 2);
        QVERIFY(padding > 20);
        if (!original.isNull()) {
            // The first dust frame should preserve visible type, even if most
            // of the message lies outside the viewport.
            const auto time = effect->progress();
            effect->setProgress(0);
            QImage snapshot(image.size(), QImage::Format_ARGB32_Premultiplied);
            snapshot.fill(Qt::transparent);
            {
                QPainter painter(&snapshot);
                effect->paint(&painter);
            }
            effect->setProgress(time);
            const auto textureOrigin = QPoint(qRound((effect->width() - visibleBounds.width()) / 2), padding);
            int beforeInk = 0, retainedInk = 0;
            for (int y = 8; y + 8 < qRound(visibleBounds.height()); ++y) {
                for (int x = 10; x + 24 < qRound(visibleBounds.width()); ++x) {
                    if (qGray(original.pixel(visibleOrigin + QPoint(x, y))) >= 100) continue;
                    ++beforeInk;
                    const auto pixel = snapshot.pixel(textureOrigin + QPoint(x, y));
                    if (qAlpha(pixel) > 200 && qGray(pixel) < 140)
                        ++retainedInk;
                }
            }
            QVERIFY(beforeInk > 1000);
            QVERIFY2(retainedInk * 5 >= beforeInk * 2, qPrintable(QStringLiteral("Retained %1 of %2 dark type pixels").arg(retainedInk).arg(beforeInk)));
        }
        int grains = 0;
        for (int y = 0; y + 4 < padding; ++y) {
            for (int x = 1; x + 1 < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) > 12
                    && qAlpha(image.pixel(x - 1, y)) < 12 && qAlpha(image.pixel(x + 1, y)) < 12)
                    ++grains;
            }
        }
        QVERIFY2(grains > 24, qPrintable(QStringLiteral("Only %1 separate grains above the bubble").arg(grains)));
        QTRY_VERIFY(!effect->isVisible());
        QTRY_VERIFY(!chat.bubble(last));

        // A later event for the same UUID has nothing left to animate.
        const auto previousVisibility = visibility.size();
        QVERIFY(chat.realtime(row(last), "message.deleted"));
        QCoreApplication::processEvents();
        QCOMPARE(visibility.size(), previousVisibility);

        const int previous = last - 1;
        QTRY_VERIFY(chat.visibleBubble(previous));
        QVERIFY(chat.realtime(row(previous), "message.deleted"));
        QTRY_VERIFY(visibility.size() > previousVisibility);
        QTRY_VERIFY(!chat.bubble(previous));
        QTRY_VERIFY(!effect->isVisible());

        chat.preferences.setChatAnimations(false);
        const auto afterRealtime = visibility.size();
        const int disabled = previous - 1;
        QTRY_VERIFY(chat.visibleBubble(disabled));
        QVERIFY(chat.realtime(row(disabled), "message.deleted"));
        QTRY_VERIFY(!chat.bubble(disabled));
        QCOMPARE(visibility.size(), afterRealtime);
    }

    void disablingAnimationsCancelsAnInFlightSnapshot()
    {
        Chat chat;
        QVERIFY(chat.open());
        auto *list = chat.item("messageList");
        auto *effect = qobject_cast<NativeMessageDust *>(chat.item("messageDust"));
        QVERIFY(effect);
        QSignalSpy visible(effect, &QQuickItem::visibleChanged);

        const int last = Chat::InitialCount - 1;
        QVERIFY(chat.realtime(row(last), "message.deleted"));
        QVERIFY(list->property("deletionCapturePending").toBool());
        QVERIFY(chat.bubble(last));
        QCOMPARE(chat.fixture.controller.messages().size(), Chat::InitialCount - 1);
        chat.preferences.setChatAnimations(false);
        QVERIFY(!list->property("deletionCapturePending").toBool());
        QTRY_VERIFY(!chat.bubble(last));
        QTest::qWait(150);
        QCOMPARE(visible.size(), 0);

        chat.preferences.setChatAnimations(true);
        QVERIFY(chat.realtime(row(last - 1), "message.deleted"));
        QTRY_VERIFY(visible.size() > 0);
        QTRY_VERIFY(!effect->isVisible());
    }
};

QTEST_MAIN(ChatMotionWindowTest)
#include "native-window-chat-motion-test.moc"
