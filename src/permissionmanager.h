#ifndef PERMISSIONMANAGER_H
#define PERMISSIONMANAGER_H

#include <QObject>
#include <QString>
#include <QMap>
#include <QMutex>
#include <QEventLoop>
#include <QJsonObject>

/**
 * Consent policy for a tool.
 *
 * Allow   - run without asking. Intended for explicit per-tool overrides only.
 * Deny    - never run, and never ask.
 * Confirm - ask the user before every single invocation.
 */
enum class PermissionPolicy {
    Allow,
    Deny,
    Confirm
};

class PermissionManager : public QObject
{
    Q_OBJECT

public:
    explicit PermissionManager(QObject *parent = nullptr);
    ~PermissionManager() override;

    void setDefaultPolicy(PermissionPolicy policy);
    PermissionPolicy getDefaultPolicy() const;

    void setToolPolicy(const QString &toolName, PermissionPolicy policy);
    void clearToolPolicy(const QString &toolName);
    PermissionPolicy getToolPolicy(const QString &toolName) const;

    bool requiresConfirmation(const QString &toolName) const;

    /**
     * Returns true if the tool has a standing session approval.
     *
     * Pure query: it never consumes or discards a recorded answer, so it is
     * safe to call repeatedly (logging, UI state, guards, retries).
     *
     * Precedence: a session answer (grant or deny) recorded since the last
     * clearSessionPermissions() wins over the policy; otherwise the tool policy
     * decides, so only an explicit Allow runs unattended.
     *
     * This is NOT the gate the tool executor uses: ToolRegistry calls
     * requestPermission(), which asks the user and returns the verdict for
     * that single invocation. isAllowed() reports standing state only.
     */
    bool isAllowed(const QString &toolName) const;

    /**
     * Blocks the calling thread until the user answers.
     *
     * MUST be called from the GUI thread: the answer is delivered through a
     * direct signal connection, so a non-GUI caller would block its own event
     * loop and never observe the response.
     *
     * Returns immediately for Allow/Deny policies. When @p suppressDialogs is
     * true (no UI is attached that could answer) the request is denied rather
     * than waiting for an answer that can never arrive.
     */
    bool requestPermission(const QString &toolName,
                           const QJsonObject &args = {},
                           bool suppressDialogs = false);

    /**
     * Whether a UI object is currently able to answer permissionRequested().
     * Used to fail closed instead of hanging when no dialog can be shown.
     */
    void setPermissionUiActive(bool active);
    bool permissionUiActive() const;

public slots:
    /** Records the one-shot answer for the tool the manager is waiting on. */
    void grantPermission(const QString &toolName);
    void denyPermission(const QString &toolName);

    /** Answers the pending request with "deny" (e.g. dialog closed via ESC). */
    void cancelPendingRequest();

    void clearSessionPermissions();

signals:
    void permissionRequested(const QString &toolName, const QJsonObject &args);
    void permissionGranted(const QString &toolName);
    void permissionDenied(const QString &toolName);

private:
    /** Policy lookup for callers that already hold m_mutex. */
    PermissionPolicy getToolPolicyLocked(const QString &toolName) const;

    mutable QMutex m_mutex;

    QMap<QString, bool> m_granted;   // standing session approvals, cleared explicitly
    QMap<QString, bool> m_denied;    // standing session denials, cleared explicitly
    QMap<QString, PermissionPolicy> m_policyOverrides;  // key "" == global

    PermissionPolicy m_defaultPolicy = PermissionPolicy::Confirm;
    bool m_permissionUiActive = false;

    QEventLoop *m_waitLoop = nullptr;
    QString m_pendingTool;
    bool m_permissionGranted = false;
};

#endif

