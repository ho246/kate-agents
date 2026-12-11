#include "toolregistry.h"
#include "tools/terminaltool.h"
#include "toolregistry.h"


namespace {
int getDefaultTimeout(const QString &toolName) {
    if (toolName == "terminal") {
        // Must match the terminal tool's own default (see terminaltool.h):
        // a shorter registry timeout used to cut commands off at 10s even
        // when the agent requested a longer timeout_seconds.
        return 60;
    }
    return 30;
}
} // namespace

struct ToolExecutionContext {
    QJsonObject result;
    bool completed = false;
    bool timedOut = false;
};

QJsonObject ToolRegistry::executeTool(const QString &name, const QJsonObject &args, int timeoutSeconds)
{
    if (!m_tools.contains(name)) {
        QString errorMsg = i18n("Tool not found: %1", name);
        if (m_auditLogger) {
            m_auditLogger->logError("tool_execution", errorMsg);
        }
        return QJsonObject{{"error", errorMsg}, {"success", false}};
    }

    if (m_tools[name]->requiresPermission()) {
        // PermissionManager is the single gate: it owns the policy lookup, the
        // GUI-thread requirement and the "nobody can answer" fallback. With no
        // manager configured there is no policy to consult, so the historical
        // behaviour is kept and the tool runs.
        const bool granted = !m_permissionManager
            || m_permissionManager->requestPermission(name, args);

        if (!granted) {
            if (m_auditLogger) {
                m_auditLogger->logPermissionDecision(name, false);
            }
            return QJsonObject{
                {"error", i18n("Permission denied for tool '%1'.", name)},
                {"success", false},
                {"requires_permission", true}
            };
        }
        if (m_auditLogger) {
            m_auditLogger->logPermissionDecision(name, true);
        }
    }


    if (timeoutSeconds <= 0) {
        timeoutSeconds = getDefaultTimeout(name);
    }

    AgentTool *tool = m_tools[name];

    // UI-confirmation tools must run on the GUI thread. Spawning a worker and
    // racing a timeout against a modal diff preview deadlocks: the worker
    // blocks in a Qt::BlockingQueuedConnection waiting for the GUI thread to
    // run the dialog, and when the timeout fires the GUI thread blocks in
    // QThread::wait() and can never service that request - the whole UI,
    // Kate included, freezes. These tools are fast file operations, so running
    // them synchronously on the calling thread keeps the dialog on the GUI
    // thread and removes the deadlock entirely.
    if (tool->requiresGuiThread()) {
        return finishExecution(name, args, tool->execute(args));
    }

    ToolExecutionContext ctx;
    QTimer timer;
    QEventLoop loop;

    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (!ctx.completed) {
            ctx.timedOut = true;
        }
        loop.quit();
    });

    QThread *workerThread = new QThread();
    QObject worker;
    worker.moveToThread(workerThread);

    QObject::connect(workerThread, &QThread::started, [&]() {
        ctx.result = tool->execute(args);
        ctx.completed = true;
        workerThread->quit();
    });

    QObject::connect(workerThread, &QThread::finished, &loop, &QEventLoop::quit);

    workerThread->start();
    timer.start(timeoutSeconds * 1000);
    loop.exec();
    timer.stop();

    if (!ctx.completed || ctx.timedOut) {
        workerThread->quit();
        workerThread->wait();
        workerThread->deleteLater();
        
        QString errorMsg = i18n("Tool '%1' timed out after %2 seconds. The operation may have been blocked or is taking longer than expected.", name, timeoutSeconds);
        if (m_auditLogger) {
            m_auditLogger->logToolExecution(name, args, false, errorMsg);
        }
        
        return QJsonObject{
            {"error", errorMsg},
            {"success", false},
            {"timed_out", true},
            {"tool", name},
            {"timeout_seconds", timeoutSeconds},
            {"hint", i18n("The tool is still running in the background. Consider retrying with a longer timeout or simplifying the command.")}
        };
    }

    workerThread->wait();
    workerThread->deleteLater();

    return finishExecution(name, args, ctx.result);
}

QJsonObject ToolRegistry::finishExecution(const QString &name, const QJsonObject &args, QJsonObject result)
{
    // Log to audit trail
    if (m_auditLogger) {
        bool success = result["success"].toBool();
        QString error = result.contains("error") ? result["error"].toString() : QString();
        m_auditLogger->logToolExecution(name, args, success, error);
    }
    
    // Add helpful hints based on error type
    if (result.contains("error") && !result["success"].toBool()) {
        QString errorMsg = result["error"].toString();
        
        // Add context-specific hints
        if (errorMsg.contains("Permission")) {
            result["hint"] = i18n("Grant permission in the dialog that appeared, then retry the tool.");
        } else if (errorMsg.contains("timed out")) {
            result["hint"] = i18n("The tool is still running in the background. Consider retrying with a longer timeout or simplifying the command.");
        } else if (errorMsg.contains("not found")) {
            result["hint"] = i18n("Check that the file or command exists and that you have the correct path.");
        } else if (errorMsg.contains("blocked")) {
            result["hint"] = i18n("This command is blocked for security reasons. Try a safer alternative or request permission for specific commands.");
        }
    }
    if (!result.contains("success")) {
        result.insert("success", !result.contains("error"));
    }
    return result;
}

ToolRegistry::ToolRegistry(QObject *parent)
    : QObject(parent)
{
}

ToolRegistry::~ToolRegistry() = default;

void ToolRegistry::registerTool(AgentTool *tool)
{
    if (tool && !tool->name().isEmpty()) {
        // One tool per name: a second registration replaces the first, which is
        // why getToolDefinitions() reports 1 entry (see
        // test_toolregistry_utils::testRegisterSameToolTwice). Notify listeners
        // so permission/UI caches do not keep the stale tool. Note the registry
        // does NOT own tools and deliberately does not delete the replaced one -
        // ownership stays with the caller (the plugin parents them).
        const bool replacing = m_tools.contains(tool->name());

        m_tools[tool->name()] = tool;
        if (replacing) {
            emit toolUnregistered(tool->name());
        }

        emit toolRegistered(tool->name());
    }
}

void ToolRegistry::unregisterTool(const QString &name)
{
    if (m_tools.contains(name)) {
        m_tools.remove(name);
        emit toolUnregistered(name);
    }
}

std::vector<ToolDefinition> ToolRegistry::getToolDefinitions() const
{
    std::vector<ToolDefinition> definitions;
    for (auto *tool : m_tools.values()) {
        definitions.push_back(tool->toToolDefinition());
    }
    return definitions;
}

bool ToolRegistry::hasTool(const QString &name) const
{
    return m_tools.contains(name);
}

bool ToolRegistry::requiresPermission(const QString &name) const
{
    if (m_tools.contains(name)) {
        return m_tools[name]->requiresPermission();
    }
    return false;
}
