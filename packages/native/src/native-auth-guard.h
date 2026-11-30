#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace workspace {

// Issue #165: native counterpart of the pinned web contract
// (packages/web/src/shared/lib/auth-guard.ts and
// packages/web/src/widgets/layout/layout-auth-guard.hook.ts at the sha pinned
// in docs/NATIVE_DESKTOP_AUTH_IDLE_TIMEOUT.md). Owns the inactivity deadline
// for the live session: a QTimer-driven check against an injectable clock,
// re-armed by user activity, paused while no window is visible/exposed, and an
// injected expiry action wired to the controller's regular sign-out path.
class NativeAuthGuard final : public QObject {
    Q_OBJECT
public:
    explicit NativeAuthGuard(QObject *parent = nullptr, std::function<qint64()> nowMs = {});
    ~NativeAuthGuard() override;

    // auth-idle-timeout.lib.ts:10-26: preset to milliseconds; a disabled or
    // unknown preset returns -1 (the reference maps `never` to null).
    static qint64 timeoutMsForPreset(const QString &preset);
    // resolveAuthIdleTimeout fallback (auth-idle-timeout.lib.ts:40-41): any
    // value outside the preset list resolves to the settings default "3d".
    static QString sanitizePreset(const QString &value);

    void setNowProvider(std::function<qint64()> nowMs);
    // Test/embedder seam for the deadline check cadence; production is 1000 ms.
    void setPollIntervalMs(int milliseconds);
    void setExpiryAction(std::function<void()> action);
    // #1071 item 3: the reference's localStorage seam, the per-owner key
    // `workspace-auth-last-activity-at:<ownerKey>` (layout-auth-guard.
    // hook.ts:30, 45-53). The guard owns the deadline math and the 30000 ms
    // write interval (hook:10, 84-85); the embedder owns storage and supplies
    // the read/write pair the guard uses when arming, on activity, and when
    // the session or window visibility goes down.
    void setLastActivityPersistence(std::function<qint64()> readMs,
                                    std::function<void(qint64)> writeMs);
    // authorizedAtMs of the live session's saved-account row: part of the
    // mount-time baseline max(persistedAt, authorizedAtMs) (hook:31-32).
    // Must be set before setSessionActive(true) to take effect on the arm.
    void setActivitySeedMs(qint64 seedMs);
    // Power-resume re-check (reference onPowerResume(reschedule), hook:101):
    // a deadline that passed while suspended fires now; a live deadline is
    // rescheduled without being extended.
    void recheckDeadline();

    // Mirrors the layout hook effect: a preset change tears the previous
    // deadline down exactly once and re-arms immediately; "never" cancels only.
    void setTimeoutPreset(const QString &preset);
    // The guard is armed only while a live session exists (the reference starts
    // it only for a current instance with ready/degraded user status).
    void setSessionActive(bool active);
    // Explicit counterpart of document.hidden; production tracks top-level
    // window visibility itself and tests embedders drive this directly.
    void setWindowsVisible(bool visible);

    // Reference resetTimer: every activity event re-arms the full timeout.
    void noteActivity();

    bool active() const;
    // auth-guard.ts:217-227 read-only observers; 0 while the guard is inactive.
    qint64 expiresAtMs() const;
    qint64 remainingMs() const;

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void activeChanged();

private:
    bool armed() const;
    void schedule();
    void fire();
    void persistActivity();
    void applyWindowsVisible(bool visible);
    void refreshWindowsVisibility();
    void installEventFilter();
    void removeEventFilter();
    qint64 nowMs() const;

    std::function<qint64()> m_nowMs;
    std::function<void()> m_expiryAction;
    std::function<qint64()> m_readActivityMs;
    std::function<void(qint64)> m_writeActivityMs;
    qint64 m_activitySeedMs = 0;
    qint64 m_persistedActivityMs = 0;
    qint64 m_lastActivityMs = 0;
    QTimer m_checkTimer;
    qint64 m_timeoutMs = 0;
    qint64 m_deadlineMs = 0;
    int m_pollIntervalMs = 1000;
    bool m_sessionActive = false;
    bool m_fired = false;
    bool m_windowsVisible = true;
    bool m_visibilityExplicit = false;
    bool m_filterInstalled = false;
};

} // namespace workspace
