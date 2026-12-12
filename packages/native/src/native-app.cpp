#include "native-app.h"
#include "support/support-report.h"
#include <QGuiApplication>
#include "native-updater.h"
#include "native-controller.h"
#include "native-markdown.h"
#include "native-preferences.h"
#include "native-cache-service.h"
#include "native-drafts.h"
#include "avatar-images.h"
#include "masked-icons.h"
#include "chat-background.h"
#include "message-images.h"
#include "native-message-dust.h"
#include "native-message-typography.h"
#include "native-font-features.h"
#include "native-compose-editor.h"
#include <QQuickImageProvider>

#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <qqml.h>
#include <QResource>
#include <QTranslator>
#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QPointer>
#include <memory>

static void initializeNativeResources()
{
    Q_INIT_RESOURCE(native_icons);
    Q_INIT_RESOURCE(native_icons_tinted);
    Q_INIT_RESOURCE(native_sounds);
    Q_INIT_RESOURCE(native_brand);
}

static void initializeLocaleResources()
{
    Q_INIT_RESOURCE(native_translations);
}

namespace workspace {

void shutdownNativeStorage(NativeDrafts &drafts, NativeDraftService &draftStorage,
                           NativeCacheService &cache, QObject *receiver, std::function<void(bool)> done)
{
    if (!receiver) return;
    const QPointer<QObject> recipient(receiver);
    const QPointer<NativeDraftService> store(&draftStorage);
    const QPointer<NativeCacheService> history(&cache);
    const QPointer<NativeDrafts> model(&drafts);
    drafts.pauseRemote(true);
    drafts.flush(receiver, [recipient, store, history, model, done = std::move(done)](bool okay) {
        if (!recipient) return;
        if (!okay || !store || !history) {
            if (model) model->pauseRemote(false);
            if (done) done(false);
            return;
        }
        struct Pending {
            bool finished = false;
            QMetaObject::Connection draft, cache, draftLost, cacheLost;
        };
        const auto pending = std::make_shared<Pending>();
        const auto finish = [pending, recipient, store, history, done] {
            if (!recipient || pending->finished) return;
            const bool lost = !store || !history;
            if (!lost && (!store->stopped() || !history->stopped())) return;
            pending->finished = true;
            QObject::disconnect(pending->draft); QObject::disconnect(pending->cache);
            QObject::disconnect(pending->draftLost); QObject::disconnect(pending->cacheLost);
            if (done) done(!lost);
        };
        pending->draft = QObject::connect(store, &NativeDraftService::shutdownFinished, recipient, finish);
        pending->cache = QObject::connect(history, &NativeCacheService::shutdownFinished, recipient, finish);
        pending->draftLost = QObject::connect(store, &QObject::destroyed, recipient, finish);
        pending->cacheLost = QObject::connect(history, &QObject::destroyed, recipient, finish);
        store->shutdown();
        if (history) history->shutdown();
        finish();
    });
}

void bindNativeChatKeys(NativeChatKeyVault &keys, Session &session, ApiClient &api,
                        NativeController &controller, const QString &deviceName)
{
    struct Opening { QString owner; quint64 attempt = 0; bool pending = false; };
    const auto opening = std::make_shared<Opening>();
    const QPointer<NativeChatKeyVault> store(&keys);
    const QPointer<Session> identity(&session);
    const QPointer<ApiClient> transport(&api);
    const QPointer<NativeController> view(&controller);
    const auto synchronize = [store, identity, transport, view, deviceName, opening](bool retry) {
        if (!store || !view) return;
        const auto owner = identity && transport && identity->ready()
            ? SessionVault::accountId(transport->server(), identity->project(), identity->user()) : QString{};
        if (owner.isEmpty()) {
            if (opening->owner.isEmpty() && !opening->pending && !store->available()) return;
            const auto attempt = ++opening->attempt;
            opening->owner.clear(); opening->pending = false;
            view->setChatKeyStoreOpening(false);
            if (store && opening->attempt == attempt) store->close();
            return;
        }
        if (opening->owner == owner && (!retry || opening->pending
            || (store->available() && store->lease().owner == owner))) return;
        const auto attempt = ++opening->attempt;
        opening->owner = owner; opening->pending = true;
        view->setChatKeyStoreOpening(true);
        if (!store || !identity || !transport || !view || opening->attempt != attempt) return;
        store->open(transport->server(), identity->project(), identity->user(), deviceName,
            [store, view, opening, owner, attempt](NativeChatKeyVault::Failure) {
            if (!store || !view || opening->attempt != attempt || opening->owner != owner) return;
            opening->pending = false;
            view->setChatKeyStoreOpening(false);
        });
    };
    controller.useChatKeys(&keys);
    if (!store || !identity || !transport || !view) return;
    QObject::connect(&session, &Session::authenticated, &keys, [synchronize] { synchronize(false); });
    QObject::connect(&session, &Session::signedOut, &keys, [synchronize] { synchronize(false); });
    QObject::connect(&session, &Session::busyChanged, &keys, [synchronize](bool) { synchronize(false); });
    QObject::connect(&controller, &NativeController::chatKeyStoreOpenRequested, &keys,
                     [synchronize] { synchronize(true); });
    synchronize(false);
}

void bindNativeCachePreferences(NativeCacheService &cache, NativePreferences &preferences)
{
    const auto report = [&cache, &preferences] {
        preferences.reportCacheError(cache.error());
        preferences.reportCacheStatus(cache.maintenanceBusy(), cache.available(),
                                     cache.appliedDiskLimitBytes(), cache.diskUsageBytes());
    };
    QObject::connect(&cache, &NativeCacheService::errorChanged, &preferences, report);
    QObject::connect(&cache, &NativeCacheService::stateChanged, &preferences, report);
    const auto apply = [&cache, &preferences] {
        cache.setDiskLimitBytes(qint64(preferences.cacheLimitGb()) * 1000000000LL);
        preferences.reportCacheError(cache.error());
    };
    apply();
    report();
    QObject::connect(&preferences, &NativePreferences::cacheLimitGbChanged, &cache, apply);
}

void bindNativeLocale(QQmlEngine &engine, NativePreferences *preferences)
{
    initializeLocaleResources();
    auto *translator = new QTranslator(&engine);
    auto *qtTranslator = new QTranslator(&engine);
    const auto apply = [&engine, preferences, translator, qtTranslator] {
        QCoreApplication::removeTranslator(translator);
        QCoreApplication::removeTranslator(qtTranslator);
        const bool russian = preferences->locale() == "ru";
        QLocale::setDefault(QLocale(russian ? "ru_RU" : "en_US"));
        if (russian) {
            const auto translations = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
            // Qt deployment merges module catalogs into qt_ru.qm; a developer
            // SDK can instead provide separate qtbase_ru.qm and dependencies.
            if (qtTranslator->load("qt_ru", translations) || qtTranslator->load("qtbase_ru", translations))
                QCoreApplication::installTranslator(qtTranslator);
            if (translator->load(":/workspace/i18n/workspace_ru.qm"))
                QCoreApplication::installTranslator(translator);
        }
        engine.retranslate();
    };
    QObject::connect(preferences, &NativePreferences::localeChanged, &engine, apply);
    QObject::connect(&engine, &QObject::destroyed, translator, [translator, qtTranslator] {
        QCoreApplication::removeTranslator(translator);
        QCoreApplication::removeTranslator(qtTranslator);
    });
    apply();
}

void loadNativeUi(QQmlApplicationEngine &engine, NativeController *controller, NativePreferences *preferences, AvatarImages *avatars, NativeUpdater *updater, MessageImages *messageImages)
{
    initializeNativeResources();
    static const int dustType = qmlRegisterType<NativeMessageDust>("Workspace.Native", 1, 0, "NativeMessageDust");
    Q_UNUSED(dustType);
    static const int composeEditorType = qmlRegisterType<NativeComposeEditor>("Workspace.Native", 1, 0, "NativeComposeEditor");
    Q_UNUSED(composeEditorType);
    if (!preferences) preferences = new NativePreferences({}, &engine);
    const QPointer<NativeController> controllerGuard(controller);
    const QPointer<NativePreferences> preferencesGuard(preferences);
    controller->usePreferences(preferences);
    if (!controllerGuard || !preferencesGuard) return;
    preferences->setOwner(controller->ownerKey());
    bindNativeLocale(engine, preferences);
    QObject::connect(controller, &NativeController::stateChanged, preferences, [controller, preferences] {
        if (controller->workspaceChanging() && !controller->authenticated()) return;
        preferences->setOwner(controller->ownerKey());
    });
    // Issue #637: chat backgrounds live in the same per-owner local store as
    // preferences; owner switching reloads that owner's stored values (the
    // setOwner no-op guard keeps this off the binding budget when it repeats).
    auto *chatBackground = new ChatBackground(&preferences->settings(), &engine);
    chatBackground->setSession(controller->ownerKey(), controller->authenticated());
    QObject::connect(controller, &NativeController::stateChanged, chatBackground,
                     [controller, chatBackground] {
                         chatBackground->setSession(controller->ownerKey(),
                                                    controller->authenticated());
                     });
    engine.rootContext()->setContextProperty("nativeChatBackground", chatBackground);
    QObject::connect(controller, &NativeController::reactionAdded, preferences,
                     [preferences](const QString &, const QString &emoji, const QString &owner,
                                   const QString &, const QString &) {
        preferences->recordQuickReactionUse(emoji, owner);
    });
    engine.rootContext()->setContextProperty("nativeCallsNavigationEnabled", bool(WORKSPACE_NATIVE_CALLS_NAV));
    engine.rootContext()->setContextProperty("nativeController", controller);
    auto *support = new SupportReport(&engine);
    QObject::connect(controller, &NativeController::supportScopeChanged, support, &SupportReport::cancel);
    engine.rootContext()->setContextProperty("nativeSupportReport", support);
    engine.rootContext()->setContextProperty("nativeDisplayPlatform", QGuiApplication::platformName());
    engine.rootContext()->setContextProperty("nativeMarkdown", new NativeMarkdown(&engine));
    engine.rootContext()->setContextProperty("nativeMessageTypography", new NativeMessageTypography(&engine));
    engine.rootContext()->setContextProperty("nativeFontFeatures", new NativeFontFeatures(&engine));
    engine.rootContext()->setContextProperty("nativePreferences", preferences);
    if (avatars) engine.addImageProvider("avatars", avatars->createImageProvider());
    // Issue #1162: palette-tinted rasters of the white mask icons, for the
    // Qt Quick software adaptation, where layer.effect shaders do not run.
    engine.addImageProvider("masked-icons", new MaskedIconProvider);
    engine.rootContext()->setContextProperty("nativeAvatars", avatars);
    engine.rootContext()->setContextProperty("nativeUpdater", updater);
    if (messageImages) engine.addImageProvider("messageimages", messageImages->createImageProvider());
    engine.rootContext()->setContextProperty("nativeMessageImages", messageImages);
    engine.load(QUrl("qrc:/workspace/qml/Main.qml"));
    if (!engine.rootObjects().isEmpty())
        preferences->hotkeys()->attach(qobject_cast<QWindow *>(engine.rootObjects().first()));
}

}
