#include "agentloop.h"
#include "editorcontext.h"
#include "threadjson.h"
#include <KTextEditor/MainWindow>
#include <KTextEditor/View>
#include <KTextEditor/Document>
#include <QUuid>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QtConcurrent>
#include <QApplication>
#include <QKeyEvent>
#include <KLocalizedString>

QString systemPromptForProfile(AgentProfile profile)
{
    switch (profile) {
    case AgentProfile::Write:
        return i18n("You are a coding assistant with full access to read, edit, and execute. You can modify files freely. Always show what you changed.");
    case AgentProfile::Ask:
        return i18n("You are a coding assistant in read-only mode. Answer questions about the code but do NOT modify any files. You can only read and search.");
    case AgentProfile::Minimal:
        return i18n("You are a brief coding assistant. Give concise answers. Minimize context usage.");
    default:
        return i18n("You are a coding assistant.");
    }
}

AgentProfile stringToProfile(const QString &str)
{
    if (str == "Write") return AgentProfile::Write;
    if (str == "Ask") return AgentProfile::Ask;
    if (str == "Minimal") return AgentProfile::Minimal;
    return AgentProfile::Write;
}

QString profileToString(AgentProfile profile)
{
    switch (profile) {
    case AgentProfile::Write: return "Write";
    case AgentProfile::Ask: return "Ask";
    case AgentProfile::Minimal: return "Minimal";
    default: return "Write";
    }
}

AgentLoop::AgentLoop(LLMProvider *provider, ToolRegistry *registry, QObject *parent)
    : QObject(parent)
    , m_provider(provider)
    , m_registry(registry)
    , m_threadStorage(new ThreadStorage(this))
{
}

AgentLoop::~AgentLoop()
{
}

void AgentLoop::setMainWindow(KTextEditor::MainWindow *mw)
{
    m_mainWindow = mw;
}

void AgentLoop::setProvider(LLMProvider *provider)
{
    m_provider = provider;
}

void AgentLoop::setToolRegistry(ToolRegistry *registry)
{
    m_registry = registry;
}

void AgentLoop::setSystemPrompt(const QString &prompt)
{
    m_systemPrompt = prompt;
}

void AgentLoop::setMaxIterations(int max)
{
    QMutexLocker locker(&m_iterationMutex);
    m_maxIterations = max;
}

int AgentLoop::maxIterations()
{
    QMutexLocker locker(&m_iterationMutex);
    return m_maxIterations;
}

int AgentLoop::currentIteration()
{
    QMutexLocker locker(&m_iterationMutex);
    return m_currentIteration;
}

QString AgentLoop::budgetPromptChunk()
{
    // Snapshot both counters under one lock so the values can never be
    // inconsistent (e.g. current > max) in the text handed to the model.
    int current = 0;
    int max = 0;
    {
        QMutexLocker locker(&m_iterationMutex);
        current = m_currentIteration;
        max = m_maxIterations;
    }

    // The callbacks check the limit before every tool batch, so `current` is
    // the number of completed tool rounds and `remaining` is how many more are
    // actually available.
    const int remaining = qMax(0, max - current);

    QString chunk;
    chunk += QStringLiteral("[Tool Budget]\n");
    chunk += QStringLiteral("Tool-call rounds used this turn: %1\n").arg(current);
    chunk += QStringLiteral("Maximum tool-call rounds allowed: %1\n").arg(max);
    chunk += QStringLiteral("Rounds remaining: %1\n").arg(remaining);

    if (remaining <= 0) {
        chunk += QStringLiteral("WARNING: The budget is exhausted. The next assistant message "
                                "MUST be a final answer with no tool calls.\n");
    } else if (remaining <= 2) {
        chunk += QStringLiteral("WARNING: The budget is almost exhausted. Wrap up now: finish the "
                                "pending work, summarize what was done, and do not start new "
                                "investigations.\n");
    } else if (remaining <= qMax(1, max / 4)) {
        chunk += QStringLiteral("NOTE: You are using the last quarter of the budget. Prioritize "
                                "finishing the task over exploring further.\n");
    }

    chunk += QStringLiteral("Plan your work so it fits in the remaining rounds; if the task cannot "
                            "be completed within them, say so explicitly and report the unfinished "
                            "parts instead of silently running out of rounds.");

    return chunk;
}

void AgentLoop::appendSystemContext(const QString &heading, const QString &chunk)
{
    if (chunk.isEmpty()) {
        return;
    }

    // Synthesize a system message only when the request has none yet, so that a
    // real profile prompt is never replaced by a context placeholder.
    if (m_currentRequest.empty() || m_currentRequest[0].role != "system") {
        LLMMessage systemMsg;
        systemMsg.role = "system";
        m_currentRequest.insert(m_currentRequest.begin(), systemMsg);
    }

    QString &content = m_currentRequest[0].content;
    if (!content.isEmpty()) {
        content += QStringLiteral("\n\n");
    }
    content += heading + QStringLiteral("\n") + chunk;
}

ConversationThread AgentLoop::buildThread(const QString &id, const QString &title) const
{
    ConversationThread thread;
    thread.id = id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : id;
    thread.createdAt = QDateTime::currentDateTime();
    thread.updatedAt = thread.createdAt;
    thread.title = title;
    thread.isActive = true;

    if (!m_systemPrompt.isEmpty()) {
        LLMMessage systemMsg;
        systemMsg.role = "system";
        systemMsg.content = m_systemPrompt;
        thread.messages.push_back(systemMsg);
    }

    return thread;
}

ConversationThread AgentLoop::createThread(const QString &title)
{
    ConversationThread thread = buildThread(QString(), title);

    {
        QMutexLocker locker(&m_threadsMutex);
        m_threads[thread.id] = thread;
    }

    if (m_threadStorage) {
        m_threadStorage->saveThread(thread);
    }

    emit threadUpdated(thread.id);

    return thread;
}

void AgentLoop::addUserMessage(const QString &threadId, const QString &content, const QString &profile)
{
    if (threadId.isEmpty() || content.isEmpty()) {
        return;
    }

    ConversationThread threadCopy;
    {
        QMutexLocker locker(&m_threadsMutex);

        if (!m_threads.contains(threadId)) {
            m_threads[threadId] = buildThread(threadId);
        }

        ConversationThread &thread = m_threads[threadId];

        LLMMessage userMsg;
        userMsg.role = "user";
        userMsg.content = content;
        userMsg.profile = profile;
        thread.messages.push_back(userMsg);
        thread.updatedAt = QDateTime::currentDateTime();

        threadCopy = thread;
    }

    if (m_threadStorage) {
        m_threadStorage->saveThread(threadCopy);
    }
    emit threadUpdated(threadId);
}

void AgentLoop::executeTurn(const QString &threadId, const QString &model)
{
    if (m_isRunning) {
        return;
    }
    if (threadId.isEmpty()) {
        emit error("Invalid thread ID");
        return;
    }
    
    // Check if provider is set
    if (!m_provider) {
        emit error("No LLM provider set");
        return;
    }
    
    // Check if thread exists
    {
        QMutexLocker locker(&m_threadsMutex);
        if (!m_threads.contains(threadId)) {
            emit error(QString("Thread not found: %1").arg(threadId));
            return;
        }
    }

    m_isRunning = true;
    runningChanged(true);
    m_currentThreadId = threadId;

    // Publish the papers selected for this conversation before the first tool
    // can run. Tools read this from their own worker thread, so it has to happen
    // here rather than lazily inside a tool call.
    if (m_literatureScope) {
        QList<qint64> documentIds;
        {
            QMutexLocker locker(&m_threadsMutex);
            if (m_threads.contains(threadId)) {
                documentIds = m_threads[threadId].literature.documentIds();
            }
        }
        m_literatureScope->setSelectedDocumentIds(documentIds);
    }
    {
        QMutexLocker locker(&m_iterationMutex);
        m_currentIteration = 0;
    }

    // Use provided model, or fall back to thread's model, or use first available
    QString modelToUse = model;
    {
        QMutexLocker locker(&m_threadsMutex);
        if (modelToUse.isEmpty()) {
            modelToUse = m_threads[threadId].currentModel;
        }
    }
    if (modelToUse.isEmpty()) {
        QStringList models = m_provider->availableModels();
        if (!models.isEmpty()) {
            modelToUse = models.first();
        } else {
            emit error("No models available");
            m_isRunning = false;
            emit runningChanged(false);
            return;
        }
    }

    // Start the iterative loop - call LLM for the first time
    // The loop continues iteratively via the onDone callback, not recursion
    callLLMInternal(threadId, modelToUse);
}

void AgentLoop::callLLMInternal(const QString &threadId, const QString &model)
{
    
    // Build the request from thread messages
    buildRequest(threadId);

    // Call the LLM with streaming
    m_provider->chatStream(
        m_currentRequest,
        m_currentTools,
        model,
        // onChunk - emit each chunk as it arrives
        [this, threadId, hasEmittedResponseStarted = false](const QString &chunk) mutable {
            if (!hasEmittedResponseStarted) {
                hasEmittedResponseStarted = true;
                emit responseStarted();
            }
            emit chunkReceived(threadId, chunk, false);
        },
        // onDone - handle final response
        [this, threadId, model](const LLMResponse &final) {
            // Add assistant message to thread.
            // A tool-calling turn frequently carries no prose at all, so the
            // message must be stored when there is *either* text or tool calls.
            // Gating on content alone drops the tool_calls block, leaving the
            // following tool results orphaned and the request invalid.
            if (!final.content.isEmpty() || !final.toolCalls.empty()) {
                LLMMessage assistantMsg;
                assistantMsg.role = "assistant";
                assistantMsg.content = final.content;
                assistantMsg.thinking = final.thinking;
                assistantMsg.toolCalls = final.toolCalls;
                {
                    QMutexLocker locker(&m_threadsMutex);
                    m_threads[threadId].messages.push_back(assistantMsg);
                }
            }
            // Thinking was already forwarded chunk-by-chunk through the
            // onThinking callback below, so re-emitting the accumulated text
            // here would only duplicate it.
            // Check for tool calls
            if (!final.toolCalls.empty()) {
                // Check the iteration limit. Read the cap under the same lock the
                // counter lives behind, since the UI may lower it mid-turn.
                int limit = 0;
                bool budgetExhausted = false;
                {
                    QMutexLocker locker(&m_iterationMutex);
                    limit = m_maxIterations;
                    budgetExhausted = (m_currentIteration >= limit);
                }

                if (budgetExhausted) {
                    // The assistant message above already carries these tool
                    // calls. Returning without answering them would leave a
                    // tool_calls block with no matching results, which is just
                    // as invalid as an orphaned tool message. Note this must
                    // happen outside m_iterationMutex: addToolResult() takes
                    // m_threadsMutex and buildRequest() locks in the opposite
                    // order.
                    for (const ToolCall &tc : final.toolCalls) {
                        QJsonObject skipped;
                        skipped["error"] = QStringLiteral("tool not executed: iteration budget exhausted");
                        addToolResult(threadId, tc.id, tc.name, skipped);
                    }
                    emit error(QString("Max iterations (%1) reached").arg(limit));
                    m_isRunning = false;
                    emit runningChanged(false);
                    emit turnCompleted(threadId);
                    {
                        QMutexLocker locker(&m_iterationMutex);
                        m_currentIteration = 0; // Reset for next turn
                    }
                    return;
                }

                // Handle tool calls synchronously (no parallel execution - blocking approach)
                handleToolCalls(final.toolCalls, threadId);
                
                // Increment iteration and continue loop iteratively
                int nextIteration = 0;
                {
                    QMutexLocker locker(&m_iterationMutex);
                    m_currentIteration++;
                    nextIteration = m_currentIteration;
                    limit = m_maxIterations;
                }
                if (nextIteration < limit) {
                    // Continue the loop iteratively - call LLM again after tools complete
                    callLLMInternal(threadId, model);
                } else {
                    {
                         QMutexLocker locker(&m_iterationMutex);
                         m_currentIteration = 0;
                    }
                    m_isRunning = false;
                    emit error(QString("Max iterations (%1) reached").arg(limit));
                    emit runningChanged(false);
                    emit turnCompleted(threadId);
                }
            } else {
                // No more tool calls, turn is complete
                {
                    QMutexLocker locker(&m_threadsMutex);
                    if (m_threadStorage && m_threads.contains(threadId)) {
                        m_threadStorage->saveThread(m_threads[threadId]);
                    }
                }
                emit turnCompleted(threadId);
                m_isRunning = false;
                emit runningChanged(false);
                {
                    QMutexLocker locker(&m_iterationMutex);
                    m_currentIteration = 0; // Reset for next turn
                }
            }
        },
        // onError - handle errors
        [this](const QString &errMsg) {
            emit error(QString("LLM streaming error: %1").arg(errMsg));
            m_isRunning = false;
            emit runningChanged(false);
            {
                QMutexLocker locker(&m_iterationMutex);
                m_currentIteration = 0; // Reset for next turn
            }
        },
        // thinking output
        [this, threadId](const QString &thinking) {
            emit thinkingChunk(thinking);
            emit chunkReceived(threadId, thinking, true);
        }
    );
}

void AgentLoop::abort()
{
    m_isRunning = false;
    emit runningChanged(false);
    
    // Abort the provider's network request if available
    if (m_provider) {
        m_provider->abort();
    }
}

void AgentLoop::setLiteratureSelection(const QString &threadId, const LiteratureSelection &selection)
{
    if (threadId.isEmpty()) {
        return;
    }

    ConversationThread threadCopy;
    {
        QMutexLocker locker(&m_threadsMutex);
        if (!m_threads.contains(threadId)) {
            m_threads[threadId] = buildThread(threadId);
        }

        ConversationThread &thread = m_threads[threadId];
        thread.literature = selection;
        thread.updatedAt = QDateTime::currentDateTime();
        threadCopy = thread;
    }

    // Persist outside the lock: the storage backend writes JSON and must not run
    // while the tool worker thread holds a reference into m_threads.
    if (m_threadStorage) {
        m_threadStorage->saveLiteratureSelection(threadCopy.id, threadCopy.literature);
    }

    emit threadUpdated(threadId);
}

void AgentLoop::saveAllThreads()
{
    if (m_threadStorage) {
        QMutexLocker locker(&m_threadsMutex);
        for (auto it = m_threads.constBegin(); it != m_threads.constEnd(); ++it) {
            const ConversationThread &thread = it.value();
            if (thread.messages.isEmpty()) {
                m_threadStorage->deleteThread(thread.id);
            } else {
                m_threadStorage->saveThread(thread);
            }
        }
    }
}

void AgentLoop::buildRequest(const QString &threadId)
{
    // Token-based context window: ~4 chars per token, target ~256000 tokens (~1mio chars)
    constexpr int maxTokens = 256000;
    constexpr int charsPerToken = 4;
    constexpr int maxChars = maxTokens * charsPerToken;
    constexpr size_t minMessagesToKeep = 10;

    QMutexLocker locker(&m_threadsMutex);
    auto it = m_threads.find(threadId);
    if (it == m_threads.end()) {
        emit error(QString("Thread not found: %1").arg(threadId));
        return;
    }

    ConversationThread &thread = *it;
    size_t totalMessages = thread.messages.size();
    size_t startIndex = 0;

    bool hasSystemPrompt = !thread.messages.empty() && thread.messages[0].role == "system";

    // Calculate total content length and truncate if needed
    int totalChars = 0;
    for (size_t i = static_cast<size_t>(hasSystemPrompt ? 1 : 0); i < totalMessages; ++i) {
        totalChars += thread.messages[i].content.length();
    }

    // If over budget, truncate oldest messages (keeping system prompt)
    size_t systemOffset = hasSystemPrompt ? 1 : 0;
    if (totalChars > maxChars  && totalMessages > systemOffset) {
        int currentChars = totalChars;
        startIndex = systemOffset;
        
        // Remove oldest messages until under budget
        while (startIndex < totalMessages && currentChars > maxChars) {
            currentChars -= thread.messages[startIndex].content.length();
            startIndex++;
        }
        
        // Ensure we keep at least some messages (minimum minMessagesToKeep non-system messages)
        if (totalMessages > minMessagesToKeep) {
            size_t maxAllowedStart = totalMessages - minMessagesToKeep;
            if (startIndex > maxAllowedStart) {
                startIndex = std::max(systemOffset, maxAllowedStart);
            }
        } else {
            startIndex = systemOffset;
        }
    }

    // Truncation must never start in the middle of a tool-call group. A request
    // whose oldest entry is a tool result has no assistant message declaring
    // that tool_call_id, so the server rejects the whole turn.
    while (startIndex < totalMessages && thread.messages[startIndex].role == "tool") {
        ++startIndex;
    }

    m_currentRequest.clear();

    // Always seed the request with the thread's real system prompt FIRST.
    // It must never be subject to the history-truncation index math below,
    // otherwise a short-but-over-budget thread silently loses its profile
    // instructions (e.g. the read-only guard of AgentProfile::Ask).
    if (hasSystemPrompt) {
        m_currentRequest.push_back(thread.messages[0]);
    }

    // Inject EditorContext as system message if file is open and window is valid
    if (m_mainWindow != nullptr) {
        EditorContext ctx;
        ctx.capture(m_mainWindow);
        const QString contextChunk = ctx.toSystemPromptChunk();
        if (!contextChunk.isEmpty()) {
            appendSystemContext(QStringLiteral("# Current Editor Context:"), contextChunk);
        }
    }

    // Declare the papers the user selected in the literature popup. This is a
    // scope declaration, not the paper text: the ids are what a later tool call
    // addresses, and the text itself stays in the store to be queried on demand.
    // Rebuilt for every request, so re-opening the popup mid-conversation takes
    // effect on the next turn without rewriting the stored thread.
    appendSystemContext(QStringLiteral("# Selected Literature:"),
                        thread.literature.toSystemPromptChunk());

    // Inject the tool-call budget so the model can gauge how much room it has
    // left. This is rebuilt on every LLM round-trip, so the numbers stay fresh
    // for each iteration without ever being written into the stored thread.
    appendSystemContext(QStringLiteral("# Iteration Budget:"), budgetPromptChunk());

    for (size_t i = startIndex; i < totalMessages; ++i) {
        // messages[0] is the system prompt, already pushed above; don't duplicate it.
        if (hasSystemPrompt && i == 0) {
            continue;
        }
        m_currentRequest.push_back(thread.messages[i]);
    }

    m_currentTools = m_registry ? m_registry->getToolDefinitions() : std::vector<ToolDefinition>();
}

void AgentLoop::handleToolCalls(const std::vector<ToolCall> &toolCalls, const QString &threadId)
{
    if (toolCalls.empty()) return;
    
    if (!m_registry) {
        emit error("Tool registry not set");
        // Keep the thread consistent: every requested tool call needs a
        // matching result message, even when it could not be executed.
        for (const ToolCall &tc : toolCalls) {
            QJsonObject skipped;
            skipped["error"] = QStringLiteral("tool not executed: no tool registry configured");
            addToolResult(threadId, tc.id, tc.name, skipped);
        }
        return;
    }
    
    // Execute tool calls synchronously (sequential, blocking approach)
    // This simplifies the architecture - no parallel execution, no QtConcurrent
    QVector<QPair<QString, QJsonObject>> indexedResults;
    indexedResults.reserve(toolCalls.size());
    
    for (size_t i = 0; i < toolCalls.size(); ++i) {
        const ToolCall &tc = toolCalls[i];
        const QString toolCallId = tc.id;
        const QString toolName = tc.name;
        const QJsonObject args = tc.arguments;
        
        emit toolCallStarted(toolName, args);
        
        // Execute tool synchronously
        QJsonObject result = m_registry->executeTool(toolName, args);
        indexedResults.append(qMakePair(toolCallId, result));
    }
    
    // Add results to thread.
    // NOTE: do NOT hold m_threadsMutex here - addToolResult() acquires it itself
    // and m_threadsMutex is a plain (non-recursive) QMutex, so locking here would
    // deadlock. addToolResult() also performs its own existence check.
    for (int i = 0; i < indexedResults.size(); ++i) {
        const auto &item = indexedResults[i];
        emit toolCallCompleted(item.first, item.second);
        addToolResult(threadId, item.first, "", item.second);
    }
}
void AgentLoop::addToolResult(const QString &threadId, const QString &toolCallId, const QString &toolName, const QJsonObject &result)
{
    Q_UNUSED(toolName);
    
    // Check if thread exists
    {
        QMutexLocker locker(&m_threadsMutex);
        if (!m_threads.contains(threadId)) {
            emit error(QString("Thread not found: %1").arg(threadId));
            return;
        }
        ConversationThread &thread = m_threads[threadId];

        // Create tool message
        LLMMessage toolMsg;
        toolMsg.role = "tool";
        toolMsg.toolCallId = toolCallId;
        toolMsg.content = result.isEmpty() ? QString() : QJsonDocument(result).toJson(QJsonDocument::Compact);
        thread.messages.push_back(toolMsg);

        // Update timestamp
        thread.updatedAt = QDateTime::currentDateTime();
    }
}

QString AgentLoop::generateTitle(const QString &firstMessage)
{
    if (firstMessage.length() > 50) {
        return firstMessage.left(47) + "...";
    }
    return firstMessage;
}
void AgentLoop::generateTitleFromMessages(const QString &threadId)
{
    // Every failure path below must emit titleGenerationFailed. The panel
    // inserts the thread into m_pendingTitleTabs before calling us and only
    // that signal (or titleGenerated) clears it. A silent return would leave
    // the flag set forever, so the tab title would stay on the default
    // "Chat N" for the whole session.
    QString model;
    std::vector<LLMMessage> conversationMessages;
    bool canGenerate = false;

    {
        QMutexLocker locker(&m_threadsMutex);
        if (m_threads.contains(threadId)) {
            model = m_threads[threadId].currentModel;
            if (model.isEmpty()) {
                // Fall back to the first configured model, as executeTurn does.
                const QStringList models = m_provider ? m_provider->availableModels() : QStringList();
                if (!models.isEmpty()) {
                    model = models.first();
                }
            }
            if (!model.isEmpty()) {
                canGenerate = true;
                const ConversationThread &thread = m_threads[threadId];
                for (const auto &msg : thread.messages) {
                    // Only user and assistant turns: tool results are meaningless
                    // without the tool_calls block that produced them, and including
                    // the bare role would make this request invalid too.
                    if (msg.role == "user" || msg.role == "assistant") {
                        LLMMessage copy;
                        copy.role = msg.role;
                        copy.content = msg.content;
                        conversationMessages.push_back(copy);
                    }
                }
            }
        }
    }

    if (!canGenerate || !m_provider) {
        // Clear the pending flag so the next completed turn retries.
        emit titleGenerationFailed(threadId);
        return;
    }

    // Build a minimal request: system instruction + conversation messages (no system prompts)
    std::vector<LLMMessage> messages;
    LLMMessage sysMsg;
    sysMsg.role = "system";
    sysMsg.content = i18n("Generate a concise title (max 20 characters) for this conversation. Return ONLY the title text, no quotes, no punctuation, no explanation.");
    messages.push_back(sysMsg);
    for (LLMMessage &msg : conversationMessages) {
        messages.push_back(std::move(msg));
    }

    std::vector<ToolDefinition> noTools;

    // Use chatStream on the main thread with silent callbacks
    // chat()/chatStream() use QNetworkAccessManager which needs the main thread's event loop
    QPointer<AgentLoop> safeThis(this);
    m_provider->chatStream(
        messages,
        noTools,
        model,
        [](const QString &) {},  // onChunk - discard silently
        [safeThis, threadId](const LLMResponse &final) {  // onDone
            if (safeThis && !final.content.isEmpty()) {
                QString title = final.content.trimmed();
                // Strip common wrapping characters
                title.remove('"').remove('\'').remove('.');
                if (title.length() > 20) {
                    title = title.left(20);
                }
                if (!title.isEmpty()) {
                    emit safeThis->titleGenerated(threadId, title);
                } else {
                    // Fix bug #1: emit failure signal for empty titles to clear pending flag
                    emit safeThis->titleGenerationFailed(threadId);
                }
            } else if (safeThis) {
                // Fix bug #1: emit failure signal when response is empty or safeThis is null
                emit safeThis->titleGenerationFailed(threadId);
            }
        },
        [safeThis, threadId](const QString &) {  // onError - emit failure signal
            // Fix bug #1: emit failure signal on error to clear pending flag
            if (safeThis) {
                emit safeThis->titleGenerationFailed(threadId);
            }
        }
    );
}

void AgentLoop::updateProjectIdFromCurrentFile()
{
    if (!m_mainWindow) {
        return;
    }
    
    // Get active view
    auto views = m_mainWindow->views();
    if (views.isEmpty()) {
        return;
    }
    
    KTextEditor::View *activeView = m_mainWindow->activeView();
    if (!activeView) {
        activeView = views.first();
    }
    
    // Get document and file path
    KTextEditor::Document *doc = activeView->document();
    if (!doc) {
        return;
    }
    QString filePath = doc->url().toLocalFile();
    
    if (filePath.isEmpty()) {
        return;
    }
    
    // Update project ID based on the file's git repo
    ThreadJsonStorage::setCurrentProjectIdFromFile(filePath);
}

void AgentLoop::deleteMessage(const QString &threadId, int index)
{
    QMutexLocker locker(&m_threadsMutex);
    if (!m_threads.contains(threadId)) {
        return;
    }
    
    auto &messages = m_threads[threadId].messages;
    if (index < 0 || index >= messages.size()) {
        return;
    }

    // Deleting a single message out of a tool-call group would leave either an
    // unanswered tool_calls block or an orphaned tool result, both of which make
    // the next request invalid. Expand the deletion to the whole group.
    int first = index;
    int last = index;

    if (messages[index].role == "tool") {
        int owner = index;
        while (owner >= 0 && messages[owner].role != "assistant") {
            --owner;
        }
        if (owner >= 0 && !messages[owner].toolCalls.empty()) {
            first = owner;
            last = owner;
        }
    }

    if (messages[first].role == "assistant" && !messages[first].toolCalls.empty()) {
        QStringList callIds;
        for (const ToolCall &tc : messages[first].toolCalls) {
            callIds << tc.id;
        }
        while (last + 1 < messages.size()
               && messages[last + 1].role == "tool"
               && callIds.contains(messages[last + 1].toolCallId)) {
            ++last;
        }
    }

    for (int i = last; i >= first; --i) {
        messages.removeAt(i);
    }
    emit threadUpdated(threadId);
}

void AgentLoop::deleteThread(const QString &threadId)
{
    QMutexLocker locker(&m_threadsMutex);
    if (m_threads.contains(threadId)) {
        m_threads.remove(threadId);
        if (m_threadStorage) {
            m_threadStorage->deleteThread(threadId);
        }
    }
}

ConversationThread *AgentLoop::getCurrentThread()
{
    QMutexLocker locker(&m_threadsMutex);
    if (!m_currentThreadId.isEmpty() && m_threads.contains(m_currentThreadId)) {
        return &m_threads[m_currentThreadId];
    }
    return nullptr;
}

void AgentLoop::setCurrentThread(const ConversationThread &thread)
{
    QMutexLocker locker(&m_threadsMutex);
    m_threads[thread.id] = thread;
    if (m_threadStorage) {
        m_threadStorage->saveThread(thread);
    }
    emit threadUpdated(thread.id);
}



void AgentLoop::saveCurrentThread()
{
    QMutexLocker locker(&m_threadsMutex);
    if (!m_currentThreadId.isEmpty() && m_threads.contains(m_currentThreadId)) {
        const ConversationThread &thread = m_threads[m_currentThreadId];
        if (m_threadStorage) {
            m_threadStorage->saveThread(thread);
        }
        emit threadUpdated(m_currentThreadId);
    }
}
