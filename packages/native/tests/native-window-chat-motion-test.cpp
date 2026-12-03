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

#include <algorithm>
#include <functional>
#include <optional>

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
    bool holdSendConfirmation = false;
    std::function<void()> confirmSend;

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
            if (path.endsWith(rowId(Outgoing))) {
                Response response{history.last()};
                if (holdSendConfirmation)
                    response.defer = [this](auto send) { confirmSend = std::move(send); };
                return response;
            }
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
        if (!candidate || !candidate->isVisible()) return false;
        for (auto *parent = candidate; parent && parent != list; parent = parent->parentItem())
            if (parent->opacity() == 0) return false;
        return list->boundingRect().intersects(candidate->mapRectToItem(list, candidate->boundingRect()));
    }

    bool realtime(QJsonObject payload, const QString &kind)
    {
        payload["kind"] = kind;
        return fixture.controller.applyRealtimeEvent({{"project_id", projectId}, {"user_uuid", userId},
            {"uuid", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"payload", payload}});
    }
};

class MotionObserver final : public QObject {
    Q_OBJECT
public:
    std::function<void()> observe;

public slots:
    void sample() { observe(); }
};

}

class ChatMotionWindowTest final : public NativeControllerTestHarness {
    Q_OBJECT
private slots:
    void returnToTopicWithNewMessages_data()
    {
        QTest::addColumn<int>("arrivals");
        QTest::addColumn<int>("previousCount");
        QTest::newRow("near-tail") << 3 << 40;
        QTest::newRow("near-tail-with-older-pages") << 3 << 140;
        QTest::newRow("long-unread-run") << 25 << 140;
    }

    void returnToTopicWithNewMessages()
    {
        QFETCH(int, arrivals);
        QFETCH(int, previousCount);
        Chat chat;
        chat.fixture.extraTopic = true;
        constexpr int destinationStart = 100;
        const int firstUnread = destinationStart + previousCount;
        QJsonArray destination;
        const auto appendDestination = [&](int number, bool read) {
            auto message = row(number);
            message["topic_uuid"] = secondTopicId;
            message["read"] = read;
            if (read && number % 4 == 0) {
                QStringList lines;
                for (int line = 0; line < number % 7 + 2; ++line)
                    lines << QString("Reading position sample %1, line %2").arg(number).arg(line);
                message["payload"] = QJsonObject{{"kind", "markdown"},
                    {"content", lines.join(QStringLiteral("  \n"))}};
            }
            destination.append(message);
            return message;
        };
        for (int i = destinationStart; i < firstUnread; ++i)
            appendDestination(i, true);

        const auto originalMessages = chat.fixture.messages;
        chat.fixture.messages = [&](const Request &request) {
            const auto path = request.target.path();
            const QUrlQuery query(request.target);
            if (query.queryItemValue("topic_uuid") == secondTopicId) {
                if (query.queryItemValue("read") == "false") {
                    for (const auto &value : destination)
                        if (!value.toObject().value("read").toBool()) return Response{QJsonArray{value}};
                    return Response{QJsonArray{}};
                }
                QMap<int, QJsonObject> indexed;
                for (qsizetype i = 0; i < destination.size(); ++i)
                    indexed.insert(destinationStart + i + 1, destination[i].toObject());
                return historyResponse(indexed, request);
            }
            if (path.endsWith("/actions/read_up_to/invoke")) {
                const auto boundary = path.section('/', -4, -4);
                for (qsizetype i = 0; i < destination.size(); ++i) {
                    if (destination[i].toObject().value("uuid").toString() != boundary) continue;
                    for (qsizetype j = 0; j <= i; ++j) {
                        auto row = destination[j].toObject();
                        row["read"] = true;
                        destination[j] = row;
                    }
                    return Response{destination[i].toObject()};
                }
            }
            return originalMessages(request);
        };
        QVERIFY(chat.open());
        auto *list = chat.item("messageList");
        auto *content = list->property("contentItem").value<QQuickItem *>();
        QVERIFY(content);
        const auto openTopic = [&](const QString &id) {
            auto *target = chat.item("topic-" + id);
            if (!target || !target->isVisible()) return false;
            QTest::mouseClick(chat.window, Qt::LeftButton, {},
                target->mapToScene(target->boundingRect().center()).toPoint());
            return QTest::qWaitFor([&] {
                return chat.fixture.controller.selectedTopic() == id
                    && list->property("openingApplied").toBool()
                    && !list->property("positioning").toBool();
            }, 5000);
        };
        QVERIFY(openTopic(secondTopicId));
        QTRY_VERIFY(chat.visibleBubble(firstUnread - 1));
        QVERIFY(openTopic(topicId));
        for (int i = firstUnread; i < firstUnread + arrivals; ++i)
            QVERIFY(chat.realtime(appendDestination(i, false), "message.created"));

        QList<qreal> visibleAnchorPositions;
        bool revealedWithoutAnchor = false;
        qreal smallestTailBottom = list->height();
        const auto observe = connect(chat.window, &QQuickWindow::afterAnimating, list, [&] {
            if (chat.fixture.controller.selectedTopic() != secondTopicId || content->opacity() == 0)
                return;
            auto *anchor = chat.bubble(firstUnread);
            if (!chat.visibleBubble(firstUnread)) {
                revealedWithoutAnchor = true;
                return;
            }
            visibleAnchorPositions.append(anchor->mapToItem(list, QPointF()).y());
            if (arrivals == 3) {
                if (auto *tail = chat.bubble(firstUnread + arrivals - 1))
                    smallestTailBottom = qMin(smallestTailBottom,
                        tail->mapToItem(list, QPointF(0, tail->height())).y());
            }
        });
        const auto stopObserving = qScopeGuard([&] { disconnect(observe); });
        QVERIFY(openTopic(secondTopicId));
        QTRY_VERIFY(chat.visibleBubble(firstUnread));
        // Include the first rendered frame and the automatic read update.
        QTest::qWait(550);
        QVERIFY(!visibleAnchorPositions.isEmpty());
        QVERIFY(!revealedWithoutAnchor);
        QVERIFY2(smallestTailBottom >= list->height() - 34,
            qPrintable(QString("The topic was revealed with %1 px of blank space below its final row")
                .arg(list->height() - smallestTailBottom)));
        const auto [low, high] = std::minmax_element(visibleAnchorPositions.cbegin(), visibleAnchorPositions.cend());
        QVERIFY2(*high - *low <= 2,
            qPrintable(QString("The first unread message moved %1 px after the topic appeared").arg(*high - *low)));
    }

    void tailMotion_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<int>("scrollAngle");
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<bool>("reducedMotion");
        QTest::addColumn<bool>("resizeOnConfirmation");
        QTest::addColumn<bool>("echoBeforeConfirmation");
        const QString realtime = "realtime", button = "button", enter = "enter";
        QTest::newRow("peer-at-bottom") << realtime << 0 << true << false << false << false;
        QTest::newRow("send-at-bottom") << button << 0 << true << false << false << false;
        QTest::newRow("enter-at-bottom") << enter << 0 << true << false << false << false;
        QTest::newRow("enter-at-bottom-during-resize") << enter << 0 << true << false << true << false;
        QTest::newRow("enter-at-bottom-echo-first") << enter << 0 << true << false << false << true;
        QTest::newRow("peer-above-bottom") << realtime << 1200 << true << false << false << false;
        QTest::newRow("peer-near-bottom") << realtime << 36 << true << false << false << false;
        QTest::newRow("disabled") << realtime << 0 << false << false << false << false;
        QTest::newRow("system-reduced-motion") << realtime << 0 << true << true << false << false;
    }

    void tailMotion()
    {
        QFETCH(QString, input);
        QFETCH(int, scrollAngle);
        QFETCH(bool, enabled);
        QFETCH(bool, reducedMotion);
        QFETCH(bool, resizeOnConfirmation);
        QFETCH(bool, echoBeforeConfirmation);
        const bool outgoing = input != "realtime";
        Chat chat;
        chat.holdSendConfirmation = echoBeforeConfirmation;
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
        std::optional<qreal> startBelowViewport;
        std::optional<qreal> previousAtStart;
        bool outgoingAppearedBeforeAnimation = false;
        bool capturedBeforeAnimation = false;
        bool rowsOverlapped = false;
        const auto observeFrame = connect(chat.window, &QQuickWindow::afterAnimating, list, [&] {
            if (!outgoing || !chat.visibleBubble(Chat::Outgoing)) return;
            if (!startBelowViewport) outgoingAppearedBeforeAnimation = true;
            if (!chat.visibleBubble(Chat::InitialCount - 1)) return;
            auto *previous = chat.bubble(Chat::InitialCount - 1);
            auto *next = chat.bubble(Chat::Outgoing);
            const auto priorBottom = previous->mapToItem(list, QPointF(0, previous->height())).y();
            rowsOverlapped |= priorBottom > next->mapToItem(list, QPointF()).y() + 0.5;
        });
        const auto stopObserving = qScopeGuard([&] { disconnect(observeFrame); });
        const auto inspectProjection = connect(&chat.fixture.controller, &NativeController::messagesChanged, list, [&] {
            if (!outgoing || capturedBeforeAnimation || startBelowViewport) return;
            const auto rows = chat.fixture.controller.messages();
            if (rows.isEmpty() || rows.last().toMap().value("id").toString() != rowId(Chat::Outgoing)) return;
            capturedBeforeAnimation = true;
            // A frame can be requested while the projection has changed and
            // the queued viewport restoration has yet to run.
            if (!chat.window->grabWindow().isNull() && !startBelowViewport)
                outgoingAppearedBeforeAnimation |= chat.visibleBubble(Chat::Outgoing);
        });
        const auto stopInspecting = qScopeGuard([&] { disconnect(inspectProjection); });
        MotionObserver motionObserver;
        motionObserver.observe = [&] {
            if (!outgoing || startBelowViewport || list->property("tailMotionProgress").toReal() != 0
                || list->property("outgoingMotionId").toString() != rowId(Chat::Outgoing))
                return;
            if (auto *bubble = chat.bubble(Chat::Outgoing))
                startBelowViewport = bubble->mapToItem(list, QPointF()).y() - list->height();
            if (auto *previous = chat.bubble(Chat::InitialCount - 1))
                previousAtStart = previous->mapToItem(list, QPointF()).y();
        };
        QVERIFY(connect(list, SIGNAL(tailMotionProgressChanged()), &motionObserver, SLOT(sample())));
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
            if (input == "enter") {
                QTRY_VERIFY(editor->hasActiveFocus());
                QTest::keyClick(chat.window, Qt::Key_Return);
            } else {
                QTest::mouseClick(chat.window, Qt::LeftButton, {},
                    send->mapToScene(send->boundingRect().center()).toPoint());
            }
            if (echoBeforeConfirmation) {
                QTRY_VERIFY(bool(chat.confirmSend));
                QSignalSpy waitingFrame(chat.window, &QQuickWindow::frameSwapped);
                chat.window->update();
                QTRY_VERIFY(!waitingFrame.isEmpty());
                const auto *preview = chat.item("ordinaryOutgoingMessageBubble");
                QVERIFY(preview);
                QVERIFY2(!preview->isVisible(), "The pending send preview covered the existing history");
                const auto *pulse = chat.item("composerSendPendingPulse");
                QVERIFY(pulse && pulse->isVisible());
                QVERIFY(chat.realtime(chat.history.last().toObject(), "message.created"));
            }
            // The new delegate can exist before the queued viewport pass
            // has assigned the motion to it.
            QTRY_COMPARE(list->property("outgoingMotionId").toString(), rowId(Chat::Outgoing));
            QTRY_VERIFY(chat.visibleBubble(Chat::Outgoing));
            QVERIFY(capturedBeforeAnimation);
            QVERIFY(!outgoingAppearedBeforeAnimation);
            QVERIFY(startBelowViewport);
            QVERIFY2(*startBelowViewport >= -0.5,
                qPrintable(QString("The outgoing bubble started %1 px inside the visible chat").arg(-*startBelowViewport)));
            if (resizeOnConfirmation) QVERIFY(resizedWhileConfirming);
            const auto lift = list->property("outgoingMotionDistance").toReal();
            if (resizeOnConfirmation)
                QVERIFY(lift + list->property("tailMotionDistance").toReal() > 10);
            else {
                QVERIFY(lift > 0);
                QVERIFY(previousAtStart);
                QVERIFY2(qAbs(*previousAtStart - previousTop) <= 1,
                    qPrintable(QString("Existing history jumped %1 px before the animation")
                        .arg(*previousAtStart - previousTop)));
            }
            if (echoBeforeConfirmation) {
                QTRY_COMPARE(list->property("tailMotionProgress").toReal(), 1.0);
                auto confirmSend = std::move(chat.confirmSend);
                confirmSend();
                QTRY_VERIFY(chat.fixture.controller.draft().isEmpty());
                QCOMPARE(chat.fixture.controller.messages().size(), Chat::InitialCount + 1);
            }
        } else {
            auto incoming = row(Chat::Incoming);
            QVERIFY(chat.realtime(incoming, "message.created"));
            QTRY_COMPARE(chat.fixture.controller.messages().size(), Chat::InitialCount + 1);
        }

        if (enabled && !reducedMotion && !scrollAngle) {
            QTRY_VERIFY(moved.size() >= 4);
            QTRY_COMPARE(list->property("tailMotionProgress").toReal(), 1.0);
            QVERIFY(!rowsOverlapped);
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

    void disablingMotionDuringAppendRevealsMessage()
    {
        Chat chat;
        QVERIFY(chat.open());
        auto *list = chat.item("messageList");
        QTRY_VERIFY(list->property("exactTailFollow").toBool());
        bool cancelledStaging = false;
        const auto connection = connect(&chat.fixture.controller, &NativeController::messagesChanged, list, [&] {
            if (list->property("stagedTailStart").toInt() < 0) return;
            cancelledStaging = true;
            chat.preferences.setChatAnimations(false);
        });
        const auto stopObserving = qScopeGuard([&] { disconnect(connection); });
        QVERIFY(chat.realtime(row(Chat::Incoming), "message.created"));
        QVERIFY(cancelledStaging);
        QTRY_VERIFY(chat.visibleBubble(Chat::Incoming));
        QCOMPARE(list->property("stagedTailStart").toInt(), -1);
        QCOMPARE(list->property("tailMotionProgress").toReal(), 1.0);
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
