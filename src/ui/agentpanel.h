#ifndef AGENTPANEL_H
#define AGENTPANEL_H

#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QTabWidget>
#include <QTabBar>
#include <QAction>
#include <QSet>
#include <QHash>
#include <QHash>
#include <QMouseEvent>
#include <QPointer>

#include <memory>

#include "thinkingpopup.h"
#include "threadview.h"
#include "inputbar.h"
#include "literatureselection.h"

class AgentLoop;
class ToolRegistry;
class LLMProvider;
class ConfigManager;
class PermissionManager;
class InputBar;
class ThreadView;
class LiteraturePopup;
class LiteratureStore;
class ConversationThread;

// Custom TabBar to handle middle-click (wheel click) to close tabs
class CloseableTabBar : public QTabBar {
    Q_OBJECT
public:
    explicit CloseableTabBar(QWidget *parent = nullptr) : QTabBar(parent) {}

protected:
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::MiddleButton) {
            int index = tabAt(event->pos());
            if (index >= 0) {
                emit middleTabClicked(index);
            }
        }
        QTabBar::mousePressEvent(event);
    }

signals:
    void middleTabClicked(int index);
};

// Custom TabWidget that uses CloseableTabBar
class CloseableTabWidget : public QTabWidget {
    Q_OBJECT
public:
    explicit CloseableTabWidget(QWidget *parent = nullptr) : QTabWidget(parent) {}
    QSize minimumSizeHint() const override { return QSize(0, 0); }

signals:
    void middleTabClicked(int index);

protected:
    void mousePressEvent(QMouseEvent *event) override {
        // Delegate to tab bar for middle-click handling
        if (event->button() == Qt::MiddleButton) {
            auto *bar = tabBar();
            if (bar) {
                // Map the position to the tab bar's coordinate system
                QPoint barPos = bar->mapFromParent(event->pos());
                int index = bar->tabAt(barPos);
                if (index >= 0) {
                    emit middleTabClicked(index);
                    event->accept();
                    return;
                }
            }
        }
        QTabWidget::mousePressEvent(event);
    }
};

class AgentPanel : public QWidget
{
    Q_OBJECT

public:
    explicit AgentPanel(AgentLoop *agent, ToolRegistry *registry, 
                        LLMProvider *provider, ConfigManager *config,
                        PermissionManager *permissions,
                        QWidget *parent = nullptr);
    ~AgentPanel() override;

    QSize sizeHint() const override { return QSize(0, 0); }
    QSize minimumSizeHint() const override { return QSize(0, 0); }
    QAction *createAction();

public slots:
    void reloadModels();
    void onSendMessage(const QString &message);
    void onStopRequested();
    void onModelChanged(const QString &model);
    void reloadDoclingState();

private slots:
    void onResponseStarted();
    void onChunkReceived(const QString &threadId, const QString &chunk, bool isThinking);
    void onSystemPromptChanged(const QString &prompt);
    void onToolCallStarted(const QString &toolName, const QJsonObject &args);
    void onToolCallCompleted(const QString &toolName, const QJsonObject &result);
    void onTurnCompleted(const QString &threadId);
    void onThreadUpdated(const QString &threadId);
    void onError(const QString &error);
    void onRunningChanged(bool running);
    void onPermissionRequested(const QString &toolName, const QJsonObject &args);
    void onNewChat();
    void onTabCloseRequested(int index);
    void onDeleteMessage(int messageId);
    void onCurrentTabChanged(int index);
    void updateModelFromSettings();
    void renameChatTab(int index);
    void onTitleGenerated(const QString &threadId, const QString &title);
    void onTitleGenerationFailed(const QString &threadId);  // Fix bug #1: handle failed title generation
    void onThinkingChunk(const QString &chunk);
    void onLiteratureRequested();
    void onLiteratureAccepted(const QList<LiteratureSelectionEntry> &entries);
    void onLiteratureRemoveRequested(qint64 documentId);
    void onRetryRequested();

private:
    // Methods
    void setupUi();
    void connectSignals();
    void createNewChatTab();
    void closeChatTab(int index);
    void updateTabTitle(int index, const QString &title);
    void saveCurrentThread();
    void loadExistingThreads();
    QString generateChatTitle(int chatNumber);
    void cacheTabs();
    // Applies a generated title to the tab and persists it on the thread.
    void applyThreadTitle(const QString &threadId, const QString &title);
    // Deterministic title from the first user message (≤50 chars), used when the
    // LLM title request fails so the tab never stays on the default "Chat N".
    QString fallbackTitleForThread(const QString &threadId) const;

    // Pushes the literature scope of the given thread into the input bar chips
    // and into the agent. Called on tab switches and whenever the scope changes,
    // so both always describe the conversation that is actually on screen.
    void applyLiteratureSelection(const QString &threadId);
    
    // Member variables (order must match constructor initialization list)
    AgentLoop *m_agent;
    ToolRegistry *m_registry;
    LLMProvider *m_provider;
    ConfigManager *m_config;
    PermissionManager *m_permissions;
    CloseableTabWidget *m_tabs = nullptr;
    InputBar *m_inputBar;
    int m_chatCounter;
    QString m_activeThreadId;  // Thread currently receiving responses
    QString m_currentThreadId;
    bool m_hasUnsavedChanges = false;  // Track if current thread has unsaved changes
    QSet<QString> m_pendingTitleTabs;  // Tabs awaiting LLM title generation
    QHash<QString, int> m_tabHash;  // threadId → tab index for O(1) lookups
    QPointer<ThinkingPopup> m_thinkingPopup;
    bool m_thinkingPopupShownForTurn = false;
    QPointer<LiteraturePopup> m_literaturePopup;
    // Library the literature popup lists and ingests into. Owned here because
    // the popup only borrows it, and shared by every popup opened from this
    // panel so an import in one is visible in the next.
    std::unique_ptr<LiteratureStore> m_literatureStore;
    // Re-entrancy / coalescing guards for the expensive full re-render path.
    bool m_rendering = false;
    bool m_renderPending = false;
    QSet<QString> m_pendingRenderThreads;
};

#endif
