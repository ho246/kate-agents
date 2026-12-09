#include "agentpanel.h"
#include "literaturepopup.h"
#include "../literaturestore.h"
#include "../agentloop.h"
#include "../toolregistry.h"
#include "../llmprovider.h"
#include "../configmanager.h"
#include "../permissionmanager.h"
#include <KLocalizedString>
#include <KConfigGroup>
#include <KSharedConfig>

#include <QDebug>
#include <QJsonObject>
#include <QTimer>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QPushButton>
#include <QJsonDocument>
#include <QDate>
#include <QRegularExpression>
#include <QMessageBox>

AgentPanel::AgentPanel(AgentLoop *agent, ToolRegistry *registry,
                       LLMProvider *provider, ConfigManager *config,
                       PermissionManager *permissions, QWidget *parent)
    : QWidget(parent)
    , m_agent(agent)
    , m_registry(registry)
    , m_provider(provider)
    , m_config(config)
    , m_permissions(permissions)
    , m_tabs(nullptr)
    , m_inputBar(nullptr)
    , m_chatCounter(0)
    , m_currentThreadId()
{
    setupUi();
    
    connectSignals();

    if (m_permissions) {
        m_permissions->setPermissionUiActive(true);
    }

    
    loadExistingThreads();
}

AgentPanel::~AgentPanel()
{
    if (m_permissions) {
        m_permissions->setPermissionUiActive(false);
    }
}

void AgentPanel::cacheTabs()
{
    m_tabHash.clear();
    for (int i = 0; i < m_tabs->count(); ++i) {
        m_tabHash.insert(m_tabs->tabToolTip(i), i);
    }
}

void AgentPanel::setupUi()
{
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    
    m_tabs = new CloseableTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    
    // Connect middle-click to close tab
    connect(m_tabs, &CloseableTabWidget::middleTabClicked, this, [this](int index) {
        closeChatTab(index);
    });
    
    // Connect tab double-click for renaming
    connect(m_tabs->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this](int index) {
        renameChatTab(index);
    });
    
    createNewChatTab();
    
    QWidget *newChatWidget = new QWidget();
    newChatWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QHBoxLayout *newChatLayout = new QHBoxLayout(newChatWidget);
    newChatLayout->setContentsMargins(4, 2, 4, 2);
    newChatLayout->setSpacing(0);
    
    QPushButton *newChatBtn = new QPushButton("+");
    newChatBtn->setFixedSize(24, 24);
    newChatBtn->setToolTip(i18n("New Chat"));
    newChatBtn->setObjectName("agentNewChatButton");
    connect(newChatBtn, &QPushButton::clicked, this, &AgentPanel::onNewChat);
    newChatLayout->addStretch();
    
    newChatLayout->addWidget(newChatBtn);
    
    mainLayout->addWidget(newChatWidget);
    mainLayout->addWidget(m_tabs, 4);
    
    m_inputBar = new InputBar(this);
    mainLayout->addWidget(m_inputBar, 1);

    if (m_config) {
        m_inputBar->setDoclingEnabled(m_config->useDocling());
    }
    
    if (m_agent) {
        m_inputBar->setAgentLoop(m_agent);
    }
    
    reloadModels();
}

void AgentPanel::connectSignals()
{
    if (!m_inputBar || !m_tabs) {
        // AgentPanel: Cannot connect signals - m_inputBar or m_tabs is null
        return;
    }
    
    connect(m_inputBar, &InputBar::sendMessage, this, &AgentPanel::onSendMessage);
    connect(m_inputBar, &InputBar::stopRequested, this, &AgentPanel::onStopRequested);
    connect(m_inputBar, &InputBar::modelChanged, this, &AgentPanel::onModelChanged);
    connect(m_inputBar, &InputBar::systemPromptChanged, this, &AgentPanel::onSystemPromptChanged);
    connect(m_inputBar, &InputBar::retryRequested, this, &AgentPanel::onRetryRequested);
    connect(m_inputBar, &InputBar::literatureRequested, this, &AgentPanel::onLiteratureRequested);
    connect(m_inputBar, &InputBar::literatureRemoveRequested,
            this, &AgentPanel::onLiteratureRemoveRequested);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &AgentPanel::onTabCloseRequested);
    connect(m_tabs, &QTabWidget::currentChanged, this, &AgentPanel::onCurrentTabChanged);
    connect(m_agent, &AgentLoop::thinkingChunk, this, &AgentPanel::onThinkingChunk);
    
    if (m_agent) {
        connect(m_agent, &AgentLoop::responseStarted, this, &AgentPanel::onResponseStarted);
        connect(m_agent, &AgentLoop::chunkReceived, this, &AgentPanel::onChunkReceived);
        connect(m_agent, &AgentLoop::toolCallStarted, this, &AgentPanel::onToolCallStarted);
        connect(m_agent, &AgentLoop::toolCallCompleted, this, &AgentPanel::onToolCallCompleted);
        connect(m_agent, &AgentLoop::turnCompleted, this, &AgentPanel::onTurnCompleted);
        connect(m_agent, &AgentLoop::error, this, &AgentPanel::onError);
        connect(m_agent, &AgentLoop::runningChanged, this, &AgentPanel::onRunningChanged);
    connect(m_agent, &AgentLoop::threadUpdated, this, &AgentPanel::onThreadUpdated);
    connect(m_agent, &AgentLoop::titleGenerated, this, &AgentPanel::onTitleGenerated);
    connect(m_agent, &AgentLoop::titleGenerationFailed, this, &AgentPanel::onTitleGenerationFailed);  // Fix bug #1
    } else {
        // AgentPanel: m_agent is NULL - cannot connect AgentLoop signals
    }
    
    if (m_permissions) {
        connect(m_permissions, &PermissionManager::permissionRequested, 
                this, &AgentPanel::onPermissionRequested);
    }

    if (m_config) {
        connect(m_config, &ConfigManager::configChanged, this, &AgentPanel::reloadDoclingState);
    }
    
    // Listen for settings changes from config page
    // This ensures the sidebar updates when model is changed in settings
    // Note: We need to connect to plugin's settingsChanged signal
    // This will be set up in the plugin itself
}

// Method to update model from settings
void AgentPanel::updateModelFromSettings()
{
    QString newModel = m_config->getActiveModel();
    
    // Update the input bar model combo
    if (m_inputBar) {
        int idx = m_inputBar->findModel(newModel);
        if (idx >= 0) {
            m_inputBar->setCurrentModelIndex(idx);
        }
    }
}

void AgentPanel::createNewChatTab()
{
    m_chatCounter++;
    QString threadId = QString("chat_%1_%2").arg(QDate::currentDate().toString("yyyyMMdd")).arg(m_chatCounter);
    QString title = generateChatTitle(m_chatCounter);
    
    ThreadView *threadView = new ThreadView(m_tabs);
    int index = m_tabs->addTab(threadView, title);
    m_tabs->setTabToolTip(index, threadId);
    cacheTabs();
    connect(threadView, &ThreadView::deleteMessageRequested, this, &AgentPanel::onDeleteMessage);
    
    m_tabs->setCurrentIndex(index);
    m_currentThreadId = threadId;
    // A new chat starts with an empty scope. Routed through the helper because
    // this also runs from setupUi(), where m_inputBar does not exist yet.
    applyLiteratureSelection(threadId);
    
}

void AgentPanel::closeChatTab(int index)
{
    if (index < 0 || index >= m_tabs->count()) {
        return;
    }
    

    
    // Get the thread ID before removing the tab
    QString threadId = m_tabs->tabToolTip(index);
    
    if (!threadId.isEmpty() && m_agent) {
        m_agent->deleteThread(threadId);
    }
    
    QWidget *widget = m_tabs->widget(index);
    m_tabs->removeTab(index);
    delete widget;
    
    if (m_tabs->count() > 0) {
        int newIndex = qMax(0, index - 1);
        m_tabs->setCurrentIndex(newIndex);
        m_currentThreadId = m_tabs->tabToolTip(newIndex);
        applyLiteratureSelection(m_currentThreadId);
    } else {
        createNewChatTab();
    }
    cacheTabs();
    
}

void AgentPanel::updateTabTitle(int index, const QString &title)
{
    if (index >= 0 && index < m_tabs->count()) {
        m_tabs->setTabText(index, title);
    }
}

void AgentPanel::renameChatTab(int index)
{
    if (index < 0 || index >= m_tabs->count()) {
        return;
    }
    
    QString currentTitle = m_tabs->tabText(index);
    bool ok = false;
    QString newTitle = QInputDialog::getText(
        this,
        i18n("Rename Chat"),
        i18n("Enter a new name for this chat:"),
        QLineEdit::Normal,
        currentTitle,
        &ok
    );
    
    if (ok && !newTitle.trimmed().isEmpty()) {
        updateTabTitle(index, newTitle.trimmed());
        
        // Update the thread title in storage
        cacheTabs();  // Fix bug #3: update hash after manual rename
        m_hasUnsavedChanges = true;
        saveCurrentThread();
    }
}

void AgentPanel::saveCurrentThread()
{
    int currentIndex = m_tabs->currentIndex();
    if (currentIndex < 0) {
        return;
    }
    
    ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(currentIndex));
    if (!threadView || m_currentThreadId.isEmpty()) {
        return;
    }
    
    // Don't save if thread has no messages (empty chat)
    if (threadView->document()->isEmpty()) {
        return;
    }
    
    if (m_agent) {
        // Use AgentLoop as the single source of truth
        m_agent->saveCurrentThread();
    }
}

void AgentPanel::loadExistingThreads()
{
    // Use AgentLoop as the single source of truth
    QMap<QString, ConversationThread> threads;
    if (m_agent) {
        threads = m_agent->getThreads();
    }
    
    // Track max counter from existing threads
    QRegularExpression counterPattern("chat_\\d+_(\\d+)");
    for (auto it = threads.begin(); it != threads.end(); ++it) {
        // Parse existing thread IDs to find the max counter
        QString id = it.key();
        QRegularExpressionMatch match = counterPattern.match(id);
        if (match.hasCaptured(0)) {
            int counter = match.captured(1).toInt();
            m_chatCounter = qMax(m_chatCounter, counter);
        }
    }
    
    
    if (threads.isEmpty()) {
        return;
    }
    
    // Clear all existing tabs before loading saved threads
    while (m_tabs->count() > 0) {
        QWidget *widget = m_tabs->widget(0);
        m_tabs->removeTab(0);
        delete widget;
    }
    
    for (auto it = threads.begin(); it != threads.end(); ++it) {
        const ConversationThread &thread = it.value();
        
        // Use thread title if available, otherwise generate a default title
        QString title = thread.title;
        if (title.trimmed().isEmpty()) {
            m_chatCounter++;
            title = generateChatTitle(m_chatCounter);
        }
        
        ThreadView *threadView = new ThreadView(m_tabs);
        int index = m_tabs->addTab(threadView, title);
        m_tabs->setTabToolTip(index, thread.id);
        
        connect(threadView, &ThreadView::deleteMessageRequested, this, &AgentPanel::onDeleteMessage);
        
        threadView->loadMessages(thread.messages);
    }
    
    if (m_tabs->count() > 0) {
        m_tabs->setCurrentIndex(0);
        m_currentThreadId = m_tabs->tabToolTip(0);
        applyLiteratureSelection(m_currentThreadId);
    }
    cacheTabs();
}

QString AgentPanel::generateChatTitle(int chatNumber)
{
    return QString("Chat %1").arg(chatNumber);
}

QString AgentPanel::fallbackTitleForThread(const QString &threadId) const
{
    QString firstUserMessage;
    if (m_agent && !threadId.isEmpty()) {
        const auto threads = m_agent->getThreads();
        if (threads.contains(threadId)) {
            for (const auto &msg : threads[threadId].messages) {
                if (msg.role == QLatin1String("user")) {
                    firstUserMessage = msg.content;
                    break;
                }
            }
        }
    }
    if (!firstUserMessage.trimmed().isEmpty()) {
        // Keep the same truncation style as AgentLoop::generateTitle().
        if (firstUserMessage.length() > 50) {
            return firstUserMessage.left(47) + QStringLiteral("...");
        }
        return firstUserMessage;
    }
    return QString();
}

void AgentPanel::applyThreadTitle(const QString &threadId, const QString &title)
{
    if (threadId.isEmpty() || title.trimmed().isEmpty()) {
        return;
    }

    // Update the tab text.
    int index = m_tabHash.value(threadId, -1);
    if (index >= 0) {
        updateTabTitle(index, title);
        cacheTabs();  // Update hash after setting new title
    }

    // Persist the title on the thread without going through setCurrentThread()'s
    // re-render path: a title change does not alter any message, so re-rendering
    // the whole conversation here would be pure waste.
    if (m_agent) {
        auto threads = m_agent->getThreads();
        if (threads.contains(threadId) && threads[threadId].title != title) {
            threads[threadId].title = title;
            m_agent->setCurrentThread(threads[threadId]);
        }
    }
}

void AgentPanel::onNewChat()
{
    createNewChatTab();
}

void AgentPanel::onTabCloseRequested(int index)
{
    closeChatTab(index);
}

void AgentPanel::onDeleteMessage(int messageId)
{
    if (m_currentThreadId.isEmpty() || !m_agent) {
        return;
    }

    auto threads = m_agent->getThreads();
    if (!threads.contains(m_currentThreadId)) {
        return;
    }

    auto &messages = threads[m_currentThreadId].messages;
    if (messages.isEmpty()) {
        return;
    }

    // Use the provided messageId as the index
    if (messageId < 0 || messageId >= messages.size()) {
        return;
    }

    m_agent->deleteMessage(m_currentThreadId, messageId);

    if (m_tabs->count() > 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->currentWidget());
        if (threadView) {
            // Re-read through the accessor instead of QMap::operator[]: the latter
            // inserts a default-constructed entry when the key is missing, and
            // handing messages out by reference races the tool worker thread.
            auto updated = m_agent->getThreads();
            if (updated.contains(m_currentThreadId)) {
                threadView->loadMessages(updated[m_currentThreadId].messages);
            }
        }
    }
}

void AgentPanel::onCurrentTabChanged(int index)
{
    if (index >= 0 && index < m_tabs->count()) {
        // Save only if we're switching away from a tab with unsaved changes
        if (m_hasUnsavedChanges) {
            saveCurrentThread();
            m_hasUnsavedChanges = false;
        }
        
        m_currentThreadId = m_tabs->tabToolTip(index);
        // Tab switched: the chips and the agent's scope must follow the
        // conversation that is now on screen.
        applyLiteratureSelection(m_currentThreadId);
    }
}

QAction *AgentPanel::createAction()
{
    QAction *action = new QAction(i18n("Kate Agent"), this);
    return action;
}

void AgentPanel::onSendMessage(const QString &message)
{
    // Re-entrancy guard: prevent sending while agent is running
    if (m_agent && m_agent->isRunning()) {
        // Agent is already running, ignoring send request
        return;
    }
    
    if (!m_agent || !m_inputBar || message.trimmed().isEmpty() || m_currentThreadId.isEmpty()) {
        return;
    }
    
    // Ensure the thread has the current model selected in the dropdown
    if (m_provider && m_agent) {
        QString currentModel = m_inputBar->currentModel();
        if (!currentModel.isEmpty()) {
            // Get thread from AgentLoop (single source of truth)
            auto threads = m_agent->getThreads();
            ConversationThread thread;
            if (threads.contains(m_currentThreadId)) {
                thread = threads[m_currentThreadId];
            } else {
                thread.id = m_currentThreadId;
            }
            if (thread.currentModel != currentModel) {
                thread.currentModel = currentModel;
                m_agent->setCurrentThread(thread);
            }
        }
    }
    
    m_hasUnsavedChanges = true;
    
    QString currentProfile = m_inputBar->currentProfile();
    m_agent->addUserMessage(m_currentThreadId, message, currentProfile);
    
    // addUserMessage emits threadUpdated → renderThread → user message is already shown in UI.
    // Set active thread for response streaming and get the current view.
    int currentIdx = m_tabs->currentIndex();
    ThreadView *curView = qobject_cast<ThreadView*>(m_tabs->widget(currentIdx));
    
    m_activeThreadId = m_currentThreadId;
    QString currentModel = m_inputBar->currentModel();
    if (curView && !currentModel.isEmpty()) {
        curView->setStreamingModel(currentModel);
    }
    m_agent->executeTurn(m_currentThreadId, currentModel);  // Pass model explicitly
    
    m_inputBar->clear();
    
}

void AgentPanel::onStopRequested()
{
    if (m_agent) {
        m_agent->abort();
    }
}

void AgentPanel::reloadDoclingState()
{
    if (m_inputBar && m_config) {
        m_inputBar->setDoclingEnabled(m_config->useDocling());
    }
    // A popup left open across a settings change must pick up a corrected
    // endpoint, otherwise it keeps failing with the stale (or empty) URL.
    if (m_literaturePopup && m_config) {
        m_literaturePopup->setDoclingUrl(m_config->doclingUrl());
    }
}

void AgentPanel::onRetryRequested()
{
    if (!m_agent || m_currentThreadId.isEmpty() || m_agent->isRunning())
        return;
    m_agent->executeTurn(m_currentThreadId, m_inputBar->currentModel());
}

void AgentPanel::onLiteratureRequested()
{
    // Re-use an already open popup instead of stacking a second one.
    if (m_literaturePopup) {
        m_literaturePopup->raise();
        m_literaturePopup->activateWindow();
        return;
    }

    // Open the library lazily: the plugin should not touch the user's database
    // until literature is actually used. Moved out of a local unique_ptr because
    // unique_ptr is not copyable, and reset() when opening fails so the reason
    // is logged once instead of on every click.
    if (!m_literatureStore) {
        auto store = std::make_unique<LiteratureStore>();
        if (store->open()) {
            m_literatureStore = std::move(store);
        } else {
            qWarning() << "Literature: cannot open database at"
                       << LiteratureStore::defaultDatabasePath() << ":"
                       << store->lastErrorString();
        }
    }

    auto *popup = new LiteraturePopup(this, m_literatureStore.get());
    // The popup cannot read the settings itself, so hand it the Docling
    // endpoint. Without this the client's base URL stays empty and every
    // upload fails with "no server URL configured".
    popup->setDoclingUrl(m_config ? m_config->doclingUrl() : QString());
    popup->setAttribute(Qt::WA_DeleteOnClose);
    m_literaturePopup = popup;

    // Reopening the popup must show what is already in scope for this chat,
    // otherwise confirming again would silently replace the selection with
    // whatever happens to be ticked this time.
    if (m_agent && !m_currentThreadId.isEmpty()) {
        const auto threads = m_agent->getThreads();
        if (threads.contains(m_currentThreadId)) {
            popup->setSelectedDocumentIds(threads.value(m_currentThreadId).literature.documentIds());
        }
    }

    connect(popup, &LiteraturePopup::literatureAccepted,
            this, &AgentPanel::onLiteratureAccepted);

    popup->open();
}

void AgentPanel::onLiteratureAccepted(const QList<LiteratureSelectionEntry> &entries)
{
    if (m_currentThreadId.isEmpty() || !m_agent) {
        return;
    }

    // The popup reports the full replacement selection, not a delta, because the
    // user may have deselected papers that were previously in scope. Keeping the
    // old ones would grow the scope on every Accept.
    LiteratureSelection selection;
    selection.setEntries(entries);

    m_hasUnsavedChanges = true;
    m_agent->setLiteratureSelection(m_currentThreadId, selection);
    applyLiteratureSelection(m_currentThreadId);
}

void AgentPanel::onLiteratureRemoveRequested(qint64 documentId)
{
    if (m_currentThreadId.isEmpty() || !m_agent) {
        return;
    }

    const auto threads = m_agent->getThreads();
    if (!threads.contains(m_currentThreadId)) {
        return;
    }

    LiteratureSelection selection = threads.value(m_currentThreadId).literature;
    if (!selection.removeDocument(documentId)) {
        return;
    }

    m_hasUnsavedChanges = true;
    m_agent->setLiteratureSelection(m_currentThreadId, selection);
    applyLiteratureSelection(m_currentThreadId);
}

void AgentPanel::applyLiteratureSelection(const QString &threadId)
{
    LiteratureSelection selection;
    if (m_agent && !threadId.isEmpty()) {
        const auto threads = m_agent->getThreads();
        if (threads.contains(threadId)) {
            selection = threads.value(threadId).literature;
        }
    }

    if (m_inputBar) {
        m_inputBar->setLiteratureSelection(selection);
    }
}

void AgentPanel::onModelChanged(const QString &model)
{
    m_config->setActiveModel(model);
    
    // Also update the current thread's model via AgentLoop
    if (!m_currentThreadId.isEmpty() && m_agent) {
        auto threads = m_agent->getThreads();
        ConversationThread thread;
        if (threads.contains(m_currentThreadId)) {
            thread = threads[m_currentThreadId];
        } else {
            thread.id = m_currentThreadId;
        }
        thread.currentModel = model;
        m_agent->setCurrentThread(thread);
    }
}

void AgentPanel::onSystemPromptChanged(const QString &prompt)
{
    if (m_agent) {
        m_agent->setSystemPrompt(prompt);
    }
}

void AgentPanel::onResponseStarted()
{
    if (m_activeThreadId.isEmpty()) {
        return;
    }
    int index = m_tabHash.value(m_activeThreadId, -1);
    if (index >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
        if (threadView) {
            threadView->resetStreaming();
        }
    }
    m_thinkingPopupShownForTurn = false;
//    if (m_thinkingPopup) {
//    }
}

void AgentPanel::onThinkingChunk(const QString &chunk)
{
    if (chunk.isEmpty()) {
        return;
    }

    if (!m_thinkingPopupShownForTurn) {
        m_thinkingPopupShownForTurn = true;
        if (!m_thinkingPopup) {
            m_thinkingPopup = new ThinkingPopup(m_agent, this);
        }
        m_thinkingPopup->show();
        m_thinkingPopup->raise();
    }

    if (m_thinkingPopup) {
        m_thinkingPopup->appendThinking(chunk);
    }
}

void AgentPanel::onChunkReceived(const QString &threadId, const QString &chunk, bool isThinking)
{
    if (isThinking) {
        return;
    }

    int index = m_tabHash.value(threadId, -1);
    if (index >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
        if (threadView) {
            threadView->showStreamingChunk(chunk);
            m_hasUnsavedChanges = true;
        }
    }
}

void AgentPanel::onToolCallStarted(const QString &toolName, const QJsonObject &args)
{
    if (m_activeThreadId.isEmpty()) {
        return;
    }
    int index = m_tabHash.value(m_activeThreadId, -1);
    if (index >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
        if (threadView) {
            threadView->appendToolCall(toolName, args);
        }
    }
}

void AgentPanel::onToolCallCompleted(const QString &toolName, const QJsonObject &result)
{
    if (m_activeThreadId.isEmpty()) {
        return;
    }
    int index = m_tabHash.value(m_activeThreadId, -1);
    if (index >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
        if (threadView) {
            threadView->appendToolResult(toolName, result);
        }
    }
}

void AgentPanel::onTurnCompleted(const QString &threadId)
{
    if (threadId.isEmpty() && m_activeThreadId.isEmpty()) {
        return;
    }

    // The turn that finished may not be the tab the user is looking at: if a
    // tab switch happened while the agent was running, m_currentThreadId points
    // at the newly selected tab and generating a title for it would race with a
    // still-pending run on the old one. Trust the thread id emitted by the
    // agent loop (turnCompleted's payload) instead.
    const QString finishedThreadId = !threadId.isEmpty() ? threadId : m_activeThreadId;

    QString thinking;
    QString content;

    if (m_agent) {
        // Take a copy: getThreads() exposes the live store, which the tool worker
        // thread and the provider callbacks append to while we are on the GUI thread.
        auto threads = m_agent->getThreads();
        if (threads.contains(finishedThreadId)) {
            const auto &messages = threads[finishedThreadId].messages;
            if (!messages.isEmpty()) {
                const auto &lastMsg = messages.last();
                thinking = lastMsg.thinking;
                content = lastMsg.content;
            }
        }
    }
    
    int index = m_tabHash.value(finishedThreadId, -1);
    if (index >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
        if (threadView) {
            threadView->endStreaming();
        }
    }
    
    saveCurrentThread();
    
    // Trigger async LLM title generation if tab still has default title.
    // Only go through the LLM when we have a deterministic fallback ready, so a
    // failed title request can never leave the tab stuck on "Chat N".
    const int titleIndex = m_tabHash.value(finishedThreadId, -1);
    if (m_agent && titleIndex >= 0) {
        const QString title = m_tabs->tabText(titleIndex);
        if (title.startsWith("Chat ") && !m_pendingTitleTabs.contains(finishedThreadId)) {
            const QString fallbackTitle = fallbackTitleForThread(finishedThreadId);
            if (!fallbackTitle.isEmpty()) {
                m_pendingTitleTabs.insert(finishedThreadId);
                m_agent->generateTitleFromMessages(finishedThreadId);
            } else {
                // Defensive: no user message to derive a title from. Apply the
                // fallback directly so the tab never stays on the default.
                applyThreadTitle(finishedThreadId, fallbackTitle);
            }
        }
    }
    if (m_inputBar && (!m_agent || !m_agent->isRunning())) {
        m_inputBar->setRunningState(false);
    }
}

void AgentPanel::onTitleGenerated(const QString &threadId, const QString &title)
{
    m_pendingTitleTabs.remove(threadId);

    // Fix bug #1: If title is empty, still clear the pending flag to allow retry
    if (title.isEmpty()) {
        return;
    }

    int index = m_tabHash.value(threadId, -1);
    if (index >= 0) {
        // Fix bug #3: update hash after tab title change
        updateTabTitle(index, title);
        cacheTabs();  // Update hash after setting new title
    }

    // Persist the title without going through setCurrentThread(): that slot emits
    // threadUpdated, whose handler re-renders the whole conversation, which is a
    // pure waste here because a title change does not alter any message.
    if (m_agent) {
        auto threads = m_agent->getThreads();
        if (threads.contains(threadId) && threads[threadId].title != title) {
            threads[threadId].title = title;
            m_agent->setCurrentThread(threads[threadId]);
        }
    }
}

void AgentPanel::onTitleGenerationFailed(const QString &threadId)
{
    // Fix bug #1: clear the pending title flag when title generation fails
    // This allows retry on subsequent turns if the LLM fails
    m_pendingTitleTabs.remove(threadId);
}

void AgentPanel::onError(const QString &error)
{
    int currentIndex = m_tabs->currentIndex();
    if (currentIndex >= 0) {
        ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(currentIndex));
        if (threadView) {
            threadView->appendHtml(QString("<div class='tool-result error'>%1</div>").arg(i18n("Error: %1").arg(error)));
            threadView->ensureCursorVisible();  // Scroll to show the error
        }
    }
    if (m_inputBar && (!m_agent || !m_agent->isRunning())) {
        // m_inputBar->setRunningState(false);
        m_inputBar->showErrorWithRetry(error);   // instead of setRunningState(false)
    }
}

void AgentPanel::onRunningChanged(bool running)
{
    m_inputBar->setRunningState(running);

    if (!running) {
        // While a turn is in flight the incremental streaming/tool path is the
        // authoritative renderer and onThreadUpdated() suppresses full rebuilds.
        // The requests coalesced during the turn are therefore already on screen;
        // drop them so a stale id cannot force an expensive rebuild later.
        m_pendingRenderThreads.clear();
        m_renderPending = false;
    }
}

void AgentPanel::onPermissionRequested(const QString &toolName, const QJsonObject &args)
{
    if (toolName.isEmpty() || !m_permissions) {
        return;
    }

    QMessageBox msgBox(this);
    msgBox.setWindowTitle(tr("Tool Permission Required"));

    QPushButton *allowBtn = nullptr;
    QPushButton *alwaysBtn = nullptr;
    QPushButton *denyBtn = nullptr;

    if (toolName == QLatin1String("terminal")) {
        // One-shot by construction: no "Always Allow" button exists for shell
        // commands, and no policy override is ever set from this dialog.
        msgBox.setText(tr("The assistant wants to run a shell command. "
                          "Allow this single command?"));
        allowBtn = msgBox.addButton(tr("Run Once"), QMessageBox::AcceptRole);
        denyBtn = msgBox.addButton(tr("Deny"), QMessageBox::RejectRole);
        msgBox.setDefaultButton(denyBtn);
        msgBox.setInformativeText(
            tr("Working directory: %1\n\nCommand:\n%2")
                .arg(args.value(QStringLiteral("working_directory"))
                         .toString(QStringLiteral(".")),
                     args.value(QStringLiteral("command")).toString()));
    } else {
        msgBox.setText(tr("Tool '%1' wants to be executed. Allow?").arg(toolName));
        allowBtn = msgBox.addButton(tr("Allow (once)"), QMessageBox::AcceptRole);
        alwaysBtn = msgBox.addButton(tr("Always Allow"), QMessageBox::ActionRole);
        denyBtn = msgBox.addButton(tr("Deny"), QMessageBox::RejectRole);

        if (toolName == QLatin1String("url_fetch")) {
            msgBox.setInformativeText(tr("URL: %1\n")
                .arg(args.value(QStringLiteral("url")).toString()));
        } else if (toolName == QLatin1String("web_search")) {
            msgBox.setInformativeText(tr("Query: %1\n")
                .arg(args.value(QStringLiteral("query")).toString()));
        } else if (!args.isEmpty()) {
            msgBox.setDetailedText(
                QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Indented)));
        }
    }

    msgBox.exec();

    QAbstractButton *clicked = msgBox.clickedButton();
    if (allowBtn && clicked == allowBtn) {
        m_permissions->grantPermission(toolName);
    } else if (alwaysBtn && clicked == alwaysBtn) {
        m_permissions->grantPermission(toolName);
        m_permissions->setToolPolicy(toolName, PermissionPolicy::Allow);
    } else {
        // Covers the Deny button and ESC / window close.
        Q_UNUSED(denyBtn);
        m_permissions->cancelPendingRequest();
    }
}


void AgentPanel::reloadModels()
{
    if (m_provider) {
        QStringList models = m_provider->availableModels();
        if (!models.isEmpty()) {
            m_inputBar->setModels(models);
            
            KConfigGroup group(KSharedConfig::openConfig(), "KateAgent");
            QString defaultModel = group.readEntry("Model", QString());
            
            if (!defaultModel.isEmpty() && models.contains(defaultModel)) {
                m_inputBar->setCurrentModel(defaultModel);
            }
        }
    }
}


void AgentPanel::onThreadUpdated(const QString &threadId)
{
    if (!m_agent || threadId.isEmpty()) {
        return;
    }

    // Coalesce bursts of threadUpdated() into a single trailing re-render, and
    // never re-enter a render from inside one (renderThread() can emit signals
    // that come straight back here).
    m_pendingRenderThreads.insert(threadId);
    if (m_rendering) {
        m_renderPending = true;
        return;
    }

    // During a turn the streaming path already paints the assistant text and the
    // tool callbacks append incrementally, so a full rebuild would only duplicate
    // that work (and, before the endStreaming() fix, corrupt the document).
    if (m_agent->isRunning()) {
        return;
    }

    m_rendering = true;
    do {
        m_renderPending = false;
        const QSet<QString> pending = m_pendingRenderThreads;
        m_pendingRenderThreads.clear();

        for (const QString &pendingId : pending) {
            auto threads = m_agent->getThreads();
            if (!threads.contains(pendingId)) {
                continue;
            }
            const ConversationThread thread = threads[pendingId];
            const int index = m_tabHash.value(pendingId, -1);
            if (index < 0) {
                continue;
            }
            ThreadView *threadView = qobject_cast<ThreadView*>(m_tabs->widget(index));
            if (threadView) {
                threadView->renderThread(thread.messages);
            }
        }
    } while (m_renderPending);
    m_rendering = false;
}
