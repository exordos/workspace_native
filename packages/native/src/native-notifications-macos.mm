#include "native-notifications.h"
#include "native-platform-shell.h"

#import <UserNotifications/UserNotifications.h>
#import <dispatch/dispatch.h>

#include <QDebug>
#include <QPointer>
#include <QUuid>

@interface WorkspaceNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
@property(nonatomic, copy) void (^clicked)(NSString *);
@end

@implementation WorkspaceNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
       willPresentNotification:(UNNotification *)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))done
{
    // The shared policy already filters focused conversations. Let macOS
    // apply the user's chosen notification style to everything that passed.
    done(UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList);
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
didReceiveNotificationResponse:(UNNotificationResponse *)response
         withCompletionHandler:(void (^)(void))done
{
    if ([response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier] && self.clicked)
        self.clicked(response.notification.request.identifier);
    done();
}
@end

namespace workspace {
namespace {

NSString *platformText(const QString &value)
{
    return [NSString stringWithCharacters:reinterpret_cast<const unichar *>(value.utf16())
                                   length:static_cast<NSUInteger>(value.size())];
}

QString clipped(QString text)
{
    text.truncate(200);
    if (!text.isEmpty() && text.at(text.size() - 1).isHighSurrogate())
        text.chop(1);
    return text;
}

// All mutation is confined to the application's main thread. The OS sees
// only opaque request identifiers, never an owner, project or route identifier.
class MacNotificationTransport final : public QObject, public NotificationTransport {
public:
    MacNotificationTransport(UNUserNotificationCenter *center, std::function<quintptr()> windowId,
                             std::function<void(const QString &)> click)
        : m_center(center), m_windowId(std::move(windowId)), m_click(std::move(click))
    {
        if (!m_center)
            return;
        m_delegate = [WorkspaceNotificationDelegate new];
        const QPointer<MacNotificationTransport> guard(this);
        m_delegate.clicked = ^(NSString *identifier) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (guard)
                    guard->activate(QString::fromNSString(identifier));
            });
        };
        m_center.delegate = m_delegate;
    }

    ~MacNotificationTransport() override
    {
        const auto tags = m_active.keys();
        for (const auto &tag : tags)
            closeByTag(tag);
        if (m_center.delegate == m_delegate)
            m_center.delegate = nil;
    }

    bool show(const QString &tag, const QString &title, const QString &body) override
    {
        const auto heading = clipped(title);
        if (!m_center || tag.isEmpty() || heading.trimmed().isEmpty())
            return false;
        closeByTag(tag);
        Entry entry{QUuid::createUuid().toString(QUuid::WithoutBraces), heading, clipped(body)};
        m_tags.insert(entry.id, tag);
        m_active.insert(tag, entry);

        if (m_authorization == Authorization::Requested) {
            // macOS enforces permissions on each delivery, including changes
            // made later in System Settings without restarting Workspace.
            deliver(tag);
        } else if (m_authorization == Authorization::NotRequested) {
            m_authorization = Authorization::Awaiting;
            const QPointer<MacNotificationTransport> guard(this);
            [m_center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                                    completionHandler:^(BOOL granted, NSError *error) {
                const bool allowed = granted && !error;
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (guard)
                        guard->finishAuthorization(allowed);
                });
            }];
        }
        // A true result means queued, not that macOS has displayed a banner.
        return true;
    }

    void closeByTag(const QString &tag) override
    {
        const auto entry = m_active.take(tag);
        if (entry.id.isEmpty())
            return;
        m_tags.remove(entry.id);
        remove(entry.id);
    }

    void requestAttention() override { setPlatformAttention(m_windowId ? m_windowId() : 0, true); }
    void clearAttention() override { setPlatformAttention(0, false); }

private:
    struct Entry {
        QString id;
        QString title;
        QString body;
    };
    enum class Authorization { NotRequested, Awaiting, Requested };

    void finishAuthorization(bool granted)
    {
        m_authorization = Authorization::Requested;
        const auto tags = m_active.keys();
        for (const auto &tag : tags) {
            if (granted)
                deliver(tag);
            else
                closeByTag(tag);
        }
    }

    void deliver(const QString &tag)
    {
        const auto entry = m_active.value(tag);
        if (entry.id.isEmpty())
            return;
        auto *content = [UNMutableNotificationContent new];
        content.title = platformText(entry.title);
        content.body = platformText(entry.body);
        // Workspace owns sound and the Dock badge; don't play them twice.
        auto *request = [UNNotificationRequest requestWithIdentifier:platformText(entry.id)
                                                             content:content trigger:nil];
        const auto id = entry.id;
        // Pending permission needs a preview; the OS now owns it. Do not retain
        // a second copy of previews for already submitted notifications.
        m_active[tag].title.clear();
        m_active[tag].body.clear();
        const QPointer<MacNotificationTransport> guard(this);
        [m_center addNotificationRequest:request withCompletionHandler:^(NSError *error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!guard)
                    return;
                // A read/sign-out may close this tag while add is still in
                // flight. Remove that exact delivery, never its replacement.
                if (!guard->m_tags.contains(id))
                    guard->remove(id);
                else if (error) {
                    const auto failedTag = guard->m_tags.value(id);
                    guard->closeByTag(failedTag);
                    if (error.code != UNErrorCodeNotificationsNotAllowed)
                        qWarning("macOS notification delivery rejected (%ld)", static_cast<long>(error.code));
                }
            });
        }];
    }

    void remove(const QString &id)
    {
        NSArray<NSString *> *ids = @[platformText(id)];
        [m_center removePendingNotificationRequestsWithIdentifiers:ids];
        [m_center removeDeliveredNotificationsWithIdentifiers:ids];
    }

    void activate(const QString &id)
    {
        const auto tag = m_tags.value(id);
        if (tag.isEmpty())
            return; // Closed or from an earlier process; never guess a route.
        closeByTag(tag);
        if (m_click)
            m_click(tag);
    }

    UNUserNotificationCenter *m_center = nil;
    WorkspaceNotificationDelegate *m_delegate = nil;
    std::function<quintptr()> m_windowId;
    std::function<void(const QString &)> m_click;
    Authorization m_authorization = Authorization::NotRequested;
    QHash<QString, Entry> m_active;
    QHash<QString, QString> m_tags;
};
} // namespace

std::unique_ptr<NotificationTransport> makeMacNotificationTransport(
    std::function<quintptr()> windowId, std::function<void(const QString &tag)> click)
{
    // The system center requires a bundled application. Local unbundled builds
    // can still keep the Dock signal.
    auto *center = [[NSBundle mainBundle] bundleIdentifier]
        ? [UNUserNotificationCenter currentNotificationCenter] : nil;
    return std::make_unique<MacNotificationTransport>(center, std::move(windowId), std::move(click));
}
#ifdef WORKSPACE_NATIVE_MAC_NOTIFICATIONS_TEST
std::unique_ptr<NotificationTransport> makeMacNotificationTransportForTest(
    id center, std::function<quintptr()> windowId, std::function<void(const QString &)> click)
{
    return std::make_unique<MacNotificationTransport>(
        static_cast<UNUserNotificationCenter *>(center), std::move(windowId), std::move(click));
}
#endif
} // namespace workspace
