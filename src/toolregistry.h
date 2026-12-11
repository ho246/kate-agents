#ifndef TOOLREGISTRY_H
#define TOOLREGISTRY_H

#include "llmprovider.h"
#include "permissionmanager.h"
#include "auditlogger.h"
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <QMap>
#include <QTimer>
#include <QThread>
#include <QEventLoop>
#include <QtConcurrent>
#include <QApplication>
#include <QFuture>
#include <vector>

class AgentTool : public QObject
{
    Q_OBJECT

public:
    explicit AgentTool(QObject *parent = nullptr) : QObject(parent) {}
    virtual ~AgentTool() = default;

    virtual QString name() const = 0;
    virtual QString description() const = 0;
    virtual QJsonObject parametersSchema() const = 0;
    virtual QJsonObject execute(const QJsonObject &args) = 0;
    virtual bool requiresPermission() const { return false; }

    /**
     * Whether the tool must run on the GUI (application) thread.
     *
     * Tools that show a modal dialog (diff previews, confirmation boxes) must
     * execute on the GUI thread. ToolRegistry honors this and runs them
     * synchronously on the calling thread instead of on a worker QThread with a
     * timeout. Spawning a worker for such a tool deadlocks: the worker blocks
     * in a Qt::BlockingQueuedConnection waiting for the GUI thread to show the
     * dialog, while the registry timeout can leave the GUI thread blocked in
     * QThread::wait() and unable to service that request - the whole UI, Kate
     * included, freezes.
     */
    virtual bool requiresGuiThread() const { return false; }

    ToolDefinition toToolDefinition() const {
        ToolDefinition def;
        def.type = "function";
        def.function.name = name();
        def.function.description = description();
        def.function.parameters = parametersSchema();
        return def;
    }
};

class ToolRegistry : public QObject
{
    Q_OBJECT

public:
    explicit ToolRegistry(QObject *parent = nullptr);
    ~ToolRegistry() override;

    void registerTool(AgentTool *tool);
    void unregisterTool(const QString &name);
    
    std::vector<ToolDefinition> getToolDefinitions() const;
    QJsonObject executeTool(const QString &name, const QJsonObject &args, int timeoutSeconds = -1);
    bool hasTool(const QString &name) const;
    bool requiresPermission(const QString &name) const;
    
    void setPermissionManager(PermissionManager *manager) { m_permissionManager = manager; }
    void setAuditLogger(AuditLogger *logger) { m_auditLogger = logger; }
    
    void setCurrentThreadId(const QString &threadId) { if (m_auditLogger) m_auditLogger->setThreadId(threadId); }
    void setCurrentProjectId(const QString &projectId) { if (m_auditLogger) m_auditLogger->setProjectId(projectId); }

signals:
    void toolRegistered(const QString &name);
    void toolUnregistered(const QString &name);

private:
    /** Shared post-processing (audit log + hints) for both execution paths. */
    QJsonObject finishExecution(const QString &name, const QJsonObject &args, QJsonObject result);

    QMap<QString, AgentTool*> m_tools;
    PermissionManager *m_permissionManager = nullptr;
    AuditLogger *m_auditLogger = nullptr;
};

#endif
