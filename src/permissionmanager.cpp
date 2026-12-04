#include "permissionmanager.h"

#include <QCoreApplication>
#include <QDebug>
#include <QThread>

PermissionManager::PermissionManager(QObject *parent)
    : QObject(parent)
{
}

PermissionManager::~PermissionManager() = default;

void PermissionManager::setDefaultPolicy(PermissionPolicy policy)
{
    QMutexLocker locker(&m_mutex);
    m_defaultPolicy = policy;
}

PermissionPolicy PermissionManager::getDefaultPolicy() const
{
    QMutexLocker locker(&m_mutex);
    return m_defaultPolicy;
}

void PermissionManager::setToolPolicy(const QString &toolName, PermissionPolicy policy)
{
    QMutexLocker locker(&m_mutex);
    m_policyOverrides[toolName] = policy;
}

void PermissionManager::clearToolPolicy(const QString &toolName)
{
    QMutexLocker locker(&m_mutex);
    m_policyOverrides.remove(toolName);
}

// Caller must already hold m_mutex (QMutex here is not recursive).
PermissionPolicy PermissionManager::getToolPolicyLocked(const QString &toolName) const
{
    if (m_policyOverrides.contains(toolName)) {
        return m_policyOverrides.value(toolName);
    }
    if (m_policyOverrides.contains(QString())) {
        return m_policyOverrides.value(QString());
    }
    return m_defaultPolicy;
}

PermissionPolicy PermissionManager::getToolPolicy(const QString &toolName) const
{
    QMutexLocker locker(&m_mutex);
    return getToolPolicyLocked(toolName);
}

bool PermissionManager::requiresConfirmation(const QString &toolName) const
{
    return getToolPolicy(toolName) == PermissionPolicy::Confirm;
}

bool PermissionManager::isAllowed(const QString &toolName) const
{
    // Pure query: read the standing session answer without consuming it.
    // One approval authorises as many checks as the caller wants to make;
    // the one-invocation-per-verdict rule lives in requestPermission(),
    // which is what ToolRegistry actually gates execution on.
    QMutexLocker locker(&m_mutex);

    if (m_denied.contains(toolName)) {
        return false;
    }
    if (m_granted.contains(toolName)) {
        return true;
    }

    // No standing answer: only an explicit Allow override runs unattended,
    // and Confirm/Deny both mean not-without-asking.
    return getToolPolicyLocked(toolName) == PermissionPolicy::Allow;
}

void PermissionManager::setPermissionUiActive(bool active)
{
    QMutexLocker locker(&m_mutex);
    m_permissionUiActive = active;
}

bool PermissionManager::permissionUiActive() const
{
    QMutexLocker locker(&m_mutex);
    return m_permissionUiActive;
}

bool PermissionManager::requestPermission(const QString &toolName,
                                          const QJsonObject &args,
                                          bool suppressDialogs)
{
    const PermissionPolicy policy = getToolPolicy(toolName);

    if (policy == PermissionPolicy::Allow) {
        return true;
    }
    if (policy == PermissionPolicy::Deny) {
        return false;
    }

    if (suppressDialogs || !permissionUiActive()) {
        qWarning() << "PermissionManager: refusing" << toolName
                   << "- no permission UI is available to ask the user.";
        return false;
    }

    if (QCoreApplication::instance()
        && QThread::currentThread() != QCoreApplication::instance()->thread()) {
        qWarning() << "PermissionManager: requestPermission for" << toolName
                   << "called from a non-GUI thread; denying instead of risking a deadlock.";
        return false;
    }

    QEventLoop waitLoop;
    bool answered = false;

    {
        QMutexLocker locker(&m_mutex);
        m_waitLoop = &waitLoop;
        m_pendingTool = toolName;
        m_permissionGranted = false;
    }

    // Direct connections: the dialog is modal and lives on this same thread, so
    // the answer arrives synchronously, often *while* emit is still on the stack.
    QMetaObject::Connection connGranted = connect(
        this, &PermissionManager::permissionGranted, this,
        [this, &answered, &waitLoop]() {
            answered = true;
            if (m_waitLoop == &waitLoop) {
                m_waitLoop->quit();
            }
        }, Qt::DirectConnection);

    QMetaObject::Connection connDenied = connect(
        this, &PermissionManager::permissionDenied, this,
        [this, &answered, &waitLoop]() {
            answered = true;
            if (m_waitLoop == &waitLoop) {
                m_waitLoop->quit();
            }
        }, Qt::DirectConnection);

    emit permissionRequested(toolName, args);

    // Only block if the UI has not already answered. Calling exec() after
    // quit() would hang forever.
    if (!answered) {
        waitLoop.exec();
    }

    disconnect(connGranted);
    disconnect(connDenied);

    bool granted = false;
    {
        QMutexLocker locker(&m_mutex);
        m_waitLoop = nullptr;
        m_pendingTool.clear();
        granted = m_permissionGranted;
        m_permissionGranted = false;
        // The answer is returned to the caller, not banked for later use.
        m_granted.remove(toolName);
        m_denied.remove(toolName);
    }

    return granted;
}

void PermissionManager::grantPermission(const QString &toolName)
{
    {
        QMutexLocker locker(&m_mutex);
        m_denied.remove(toolName);
        m_granted[toolName] = true;
        if (!m_pendingTool.isEmpty() && m_pendingTool == toolName) {
            m_permissionGranted = true;
        }
    }
    emit permissionGranted(toolName);
}

void PermissionManager::denyPermission(const QString &toolName)
{
    {
        QMutexLocker locker(&m_mutex);
        m_granted.remove(toolName);
        m_denied[toolName] = true;
        if (!m_pendingTool.isEmpty() && m_pendingTool == toolName) {
            m_permissionGranted = false;
        }
    }
    emit permissionDenied(toolName);
}

void PermissionManager::cancelPendingRequest()
{
    QString tool;
    {
        QMutexLocker locker(&m_mutex);
        tool = m_pendingTool;
    }
    if (tool.isEmpty()) {
        return;
    }
    denyPermission(tool);
}

void PermissionManager::clearSessionPermissions()
{
    QMutexLocker locker(&m_mutex);
    m_granted.clear();
    m_denied.clear();
}
