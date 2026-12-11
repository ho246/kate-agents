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

    /**
     * Blocks the calling thread until the user answers.
     *
     * MUST be called from the GUI thread: the answer is delivered through a
     * direct signal connection, so a non-GUI caller would block its own event
     * loop and never observe the response.
     *
     * Returns immediately for Allow/Deny policies. When no UI is attached that
     * could answer (see setPermissionUiActive()) the request is denied rather
     * than waiting for an answer that can never arrive.
     *
     * This is the single gate for tool execution: ToolRegistry calls it and
     * does no permission reasoning of its own.
     */
    bool requestPermission(const QString &toolName,
                           const QJsonObject &args = {});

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
    QMap<QString, PermissionPolicy> m_policyOverrides;  // strict per-tool overrides

    PermissionPolicy m_defaultPolicy = PermissionPolicy::Confirm;
    bool m_permissionUiActive = false;

    QEventLoop *m_waitLoop = nullptr;
    QString m_pendingTool;
    bool m_permissionGranted = false;
};

#endif

