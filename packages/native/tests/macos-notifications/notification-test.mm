#include "native-notifications.h"
#include "native-platform-shell.h"

#import <CoreFoundation/CoreFoundation.h>
#import <UserNotifications/UserNotifications.h>
#import <dispatch/dispatch.h>

#include <QCoreApplication>
#include <QStringList>

@interface RecordingCenter : NSObject
@property(nonatomic, weak) id<UNUserNotificationCenterDelegate> delegate;
@property(nonatomic, copy) void (^permission)(BOOL, NSError *);
@property(nonatomic, copy) void (^added)(NSError *);
@property(nonatomic, strong) NSMutableArray<UNNotificationRequest *> *requests;
@property(nonatomic, strong) NSMutableArray<NSString *> *removed;
@property(nonatomic) UNAuthorizationOptions options;
@end

@implementation RecordingCenter
- (instancetype)init
{
    if ((self = [super init])) {
        _requests = [NSMutableArray new];
        _removed = [NSMutableArray new];
    }
    return self;
}
- (void)requestAuthorizationWithOptions:(UNAuthorizationOptions)options
                      completionHandler:(void (^)(BOOL, NSError *))handler
{
    self.options = options;
    self.permission = handler;
}
- (void)addNotificationRequest:(UNNotificationRequest *)request
         withCompletionHandler:(void (^)(NSError *))handler
{
    [self.requests addObject:request];
    self.added = handler;
}
- (void)removePendingNotificationRequestsWithIdentifiers:(NSArray<NSString *> *)ids
{
    [self.removed addObjectsFromArray:ids];
}
- (void)removeDeliveredNotificationsWithIdentifiers:(NSArray<NSString *> *)ids
{
    [self.removed addObjectsFromArray:ids];
}
@end

// Supply the same selectors the real delegate receives, without sending a
// system banner on the hosted runner or relying on notification permission.
@interface RecordedNotice : NSObject
@property(nonatomic, strong) UNNotificationRequest *request;
@end
@implementation RecordedNotice
@end

@interface RecordedPress : NSObject
@property(nonatomic, strong) RecordedNotice *notification;
@property(nonatomic, copy) NSString *actionIdentifier;
@end
@implementation RecordedPress
@end

namespace workspace {
std::unique_ptr<NotificationTransport> makeMacNotificationTransportForTest(
    id center, std::function<quintptr()> windowId, std::function<void(const QString &)> click);

static quintptr attentionWindow;
static bool attention;
void setPlatformAttention(quintptr window, bool requested)
{
    attentionWindow = window;
    attention = requested;
}
}

static void require(bool condition, const char *description)
{
    if (!condition)
        qFatal("%s", description);
}

static void drainMainQueue()
{
    // This command-line executable has no NSApplication. Pump the native
    // main run loop explicitly instead of assuming Qt's wait services GCD.
    __block bool drained = false;
    dispatch_async(dispatch_get_main_queue(), ^{ drained = true; });
    for (int attempt = 0; attempt < 100 && !drained; ++attempt)
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, false);
    require(drained, "Could not drain the macOS notification callback queue");
}

static void press(RecordingCenter *center, UNNotificationRequest *request, NSString *action)
{
    auto *press = [RecordedPress new];
    press.actionIdentifier = action;
    press.notification = [RecordedNotice new];
    press.notification.request = request;
    __block bool done = false;
    [center.delegate userNotificationCenter:(UNUserNotificationCenter *)center
            didReceiveNotificationResponse:(UNNotificationResponse *)press
                       withCompletionHandler:^{ done = true; }];
    require(done, "The delegate must complete OS actions");
    drainMainQueue();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    @autoreleasepool {
        auto *center = [RecordingCenter new];
        QStringList clicked;
        auto transport = workspace::makeMacNotificationTransportForTest(
            center, [] { return quintptr{42}; }, [&](const QString &tag) { clicked.append(tag); });
        require(!transport->show("blank", "  ", "body") && !center.permission, "Reject empty title");
        transport->requestAttention();
        require(workspace::attention && workspace::attentionWindow == 42, "Keep Dock attention");
        transport->clearAttention();
        require(!workspace::attention, "Clear Dock attention");
        transport->show("closed-owner-tag", "Closed account", "Must not surface");
        transport->show("current-owner-tag", "First", "old preview");
        transport->show("current-owner-tag", "Newest", "новый текст");
        transport->closeByTag("closed-owner-tag");
        require(center.requests.count == 0 && center.options == UNAuthorizationOptionAlert,
                "Wait for alert-only authorization");
        center.permission(YES, nil);
        drainMainQueue();
        require(center.requests.count == 1, "Only the latest live tag may show after permission");
        auto *first = center.requests.lastObject;
        require([first.content.title isEqualToString:@"Newest"]
                && [first.content.body isEqualToString:@"новый текст"] && !first.content.sound,
                "Preserve Unicode preview and keep system delivery silent");
        require(first.content.userInfo.count == 0 && ![first.identifier containsString:@"owner"],
                "Do not give the platform account or route data");
        const auto firstCompletion = center.added;
        transport->show("current-owner-tag", QString(199, QChar('x')) + QString::fromUtf8("🙂"), "next");
        auto *latest = center.requests.lastObject;
        require([center.removed containsObject:first.identifier] && latest.content.title.length == 199,
                "Replacement removes only the old ID and clips without splitting Unicode");
        firstCompletion(nil);
        drainMainQueue();
        require(![center.removed containsObject:latest.identifier], "Late completion must not erase the replacement");
        press(center, first, UNNotificationDefaultActionIdentifier);
        press(center, latest, UNNotificationDismissActionIdentifier);
        require(clicked.isEmpty(), "Replaced notifications and dismissal may not navigate");
        press(center, latest, UNNotificationDefaultActionIdentifier);
        require(clicked == QStringList{"current-owner-tag"}, "Click the active notification exactly once");
        press(center, latest, UNNotificationDefaultActionIdentifier);
        require(clicked.size() == 1, "Consumed click may not replay");

        auto *denied = [RecordingCenter new];
        auto other = workspace::makeMacNotificationTransportForTest(denied, {}, {});
        other->show("tag", "Title", "body");
        denied.permission(NO, nil);
        drainMainQueue();
        require(denied.requests.count == 0, "Authorization denial never posts queued previews");
        return 0;
    }
}
