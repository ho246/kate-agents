#ifndef AGENTLOOP_H
#define AGENTLOOP_H

#include "llmprovider.h"
#include "toolregistry.h"
#include "threadstorage.h"
#include "auditlogger.h"
#include <QObject>
#include <vector>
#include <QString>
#include <QMap>
#include <functional>
#include <QPointer>
#include <QMutex>
#include <QMetaEnum>

enum class AgentProfile { Write, Ask, Minimal };
QString systemPromptForProfile(AgentProfile profile);
AgentProfile stringToProfile(const QString &str);
QString profileToString(AgentProfile profile);

namespace KTextEditor {
class MainWindow;
}

class AgentLoop : public QObject
{
    Q_OBJECT

public:
    explicit AgentLoop(LLMProvider *provider, ToolRegistry *registry, QObject *parent = nullptr);
    ~AgentLoop() override;

    void setProvider(LLMProvider *provider);
    void setToolRegistry(ToolRegistry *registry);
    void setMainWindow(KTextEditor::MainWindow *mw);
    ConversationThread createThread(const QString &title = QString());
    ConversationThread buildThread(const QString &id, const QString &title = QString()) const;
    void addUserMessage(const QString &threadId, const QString &content, const QString &profile = QString());
    void executeTurn(const QString &threadId, const QString &model = QString());

    void setSystemPrompt(const QString &prompt);

    /**
     * @brief Records which papers the user selected for a conversation.
     *
     * The selection is scope, not content: it is injected into the system prompt
     * as a list of ids and titles on every request (see buildRequest()), and it
     * is persisted with the thread so reopening a chat restores it.
     *
     * Safe to call while idle and between turns; it does not disturb a running
     * turn, whose request has already been built.
     */
    void setLiteratureSelection(const QString &threadId, const LiteratureSelection &selection);

    /**
     * @brief Scope the literature tools resolve against.
     *
     * The tools run on a worker thread and cannot read the thread map, so the
     * agent publishes the scope of the running turn here whenever a turn starts
     * (see executeTurn). Ownership stays with the caller: AgentLoop only writes
     * to it.
     */
    void setLiteratureScope(LiteratureScope *scope) { m_literatureScope = scope; }
    LiteratureScope *literatureScope() const { return m_literatureScope; }
    void setMaxIterations(int max);
    int maxIterations();
    int currentIteration();
    void setAuditLogger(AuditLogger *logger) { if (m_registry) m_registry->setAuditLogger(logger); }

    bool isRunning() const { return m_isRunning.load(); }
    QString currentThreadId() const { return m_currentThreadId; }
    void abort();
    void saveAllThreads();
    void generateTitleFromMessages(const QString &threadId);
    void deleteMessage(const QString &threadId, int index);
    void deleteThread(const QString &threadId);
    
    // Thread access methods - AgentLoop is the single source of truth
    QMap<QString, ConversationThread> &getThreads() { return m_threads; }
    ConversationThread *getCurrentThread();
    void setCurrentThread(const ConversationThread &thread);
    void saveCurrentThread();

    signals:
        void responseStarted();
        void responseChunk(const QString &chunk);
        void thinkingChunk(const QString &thinking);
        void chunkReceived(const QString &threadId, const QString &chunk, bool isThinking);
        void toolCallStarted(const QString &toolName, const QJsonObject &args);
        void toolCallCompleted(const QString &toolName, const QJsonObject &result);
        void turnCompleted(const QString &threadId);
        void error(const QString &error);
        void runningChanged(bool running);
        void threadUpdated(const QString &threadId);
        void titleGenerated(const QString &threadId, const QString &title);
        void titleGenerationFailed(const QString &threadId);  // Fix bug #1: signal when title generation fails

private:
    void buildRequest(const QString &threadId);
    QString budgetPromptChunk();
    void appendSystemContext(const QString &heading, const QString &chunk);
    void handleToolCalls(const std::vector<ToolCall> &toolCalls, const QString &threadId);
    void addToolResult(const QString &threadId, const QString &toolCallId, const QString &toolName, const QJsonObject &result);
    void callLLMInternal(const QString &threadId, const QString &model);
    QString generateTitle(const QString &firstMessage);
    void updateProjectIdFromCurrentFile();
    
    QMutex m_iterationMutex;
    QMutex m_threadsMutex;

    LLMProvider *m_provider = nullptr;
    ToolRegistry *m_registry = nullptr;
    ThreadStorage *m_threadStorage = nullptr;
    KTextEditor::MainWindow *m_mainWindow = nullptr;
    LiteratureScope *m_literatureScope = nullptr;
    QString m_systemPrompt;
    int m_maxIterations = 40;
    int m_currentIteration = 0;
    std::atomic<bool> m_isRunning{false};
    QString m_currentThreadId;
    QMap<QString, ConversationThread> m_threads;
    std::vector<LLMMessage> m_currentRequest;
    std::vector<ToolDefinition> m_currentTools;
};

#endif
