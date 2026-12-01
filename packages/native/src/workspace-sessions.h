#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>

namespace workspace {

class NativeController;
class NotificationTransport;
class PowerWatcher;
class RealtimeCursorStore;
class Session;
class SessionVault;
struct SavedAccount;

// Owns the authenticated runtimes. The window retains one controller and
// borrows the selected runtime's verified access without owning its renewal.
class WorkspaceSessions final : public QObject {
    Q_OBJECT
public:
    WorkspaceSessions(Session &windowSession, NativeController &window,
                      SessionVault &vault, RealtimeCursorStore &cursors);
    ~WorkspaceSessions() override;

    void start();
    // #1070 reauth ledger seams for the detector (#1071) and the reauth form
    // (#1072): forwarded to the shared vault so siblings never reach into it.
    QString markReauthRequired(const QString &accountId);
    QString restoreReauthorizedSession(const QString &accountId);
    // Test seam (#985): the window harness scripts only the window session,
    // so per-runtime network clients cannot drive a real switch there.
    // Publish the destination feedback that only a workspace manager owns.
    void publishSwitchStateForTest(const QString &accountId, int state, const QString &message);
    // Test seam (#1126): the aged-baseline guard fire that retires a runtime
    // mid-fan-out needs a real visible window; script the retired runtime
    // directly and let present() answer with its refusal contract.
    void retireAndPresentRuntimeForTest(const QString &accountId);
    void setNotificationTransport(NotificationTransport *transport);
    void setPowerWatcher(PowerWatcher *watcher);
    void setWindowFocused(bool focused);
    void clickNotification(const QString &tag);

signals:
    void activationRequested();
    void soundRequested();
    void eventReceived(const QJsonObject &event);

private:
    struct Runtime;
    struct Destination { QString account, message; };

    Runtime *ensure(const QString &id);
    Runtime *ensure(const SavedAccount &account);
    void reconcile();
    void select(const QString &id);
    void takeOver(Runtime &runtime);
    void authenticated(Runtime &runtime);
    void present(Runtime &runtime);
    void rememberSidebar(Runtime &runtime);
    void refreshSidebarOrder(Runtime &runtime, bool updateLocale);
    void updateUnread(const Runtime &runtime);
    void openDestination();
    void markSwitchUnavailable(Runtime &runtime);
    bool isPresented(const Runtime &runtime) const;

    Session &m_windowSession;
    NativeController &m_window;
    SessionVault &m_vault;
    RealtimeCursorStore &m_cursors;
    NotificationTransport *m_transport = nullptr;
    PowerWatcher *m_powerWatcher = nullptr;
    bool m_windowFocused = true;
    QHash<QString, Runtime *> m_runtimes;
    QString m_selected;
    // #985: the destination whose switch feedback is currently shown.
    QString m_switchTarget;
    Destination m_destination;
};

} // namespace workspace
