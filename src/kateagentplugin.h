#ifndef KATEAGENTPLUGIN_H
#define KATEAGENTPLUGIN_H

#include <KTextEditor/Plugin>
#include <KTextEditor/SessionConfigInterface>
#include <KTextEditor/MainWindow>
#include <QObject>
#include <QAction>
#include <QPointer>
#include <KTextEditor/View>
#include <QSet>
#include <QVariantList>

class AgentLoop;
class LLMProvider;
class ToolRegistry;
class ConfigManager;
class PermissionManager;
class AgentPanel;
class ContextMenuHandler;
class CodebaseIndexer;
class CustomToolManager;
class AuditLogger;
class ProjectSandbox;
class LiteratureScope;
class QTimer;

class KateAgentPlugin : public KTextEditor::Plugin
{
    Q_OBJECT
public:
    explicit KateAgentPlugin(QObject *parent, const QVariantList & = QVariantList());
    ~KateAgentPlugin() override;
    QObject *createView(KTextEditor::MainWindow *mw) override;
    
    KTextEditor::ConfigPage *configPage(int number = 0, QWidget *parent = nullptr) override;
    
    int configPages() const override
    {
        return 1;
    }
    
    LLMProvider *provider() const { return m_provider; }
    ToolRegistry *registry() const { return m_registry; }
    AgentLoop *agentLoop() const { return m_agentLoop; }
    ConfigManager *config() const { return m_config; }
    PermissionManager *permissionManager() const { return m_permissions; }
    CodebaseIndexer *codebaseIndexer() const { return m_codebaseIndexer; }
    
    signals:
    void settingsChanged();
    
public slots:
    void savePanelState();

private:
    void refreshProjectPath(KTextEditor::MainWindow *mainWindow);
    // Marks the just-saved document's file dirty and (debounced) starts a
    // background rescan so the index tracks edits made during the session
    // instead of only at project open / first search.
    void onDocumentSaved(KTextEditor::Document *document);
    void scheduleRescan();

    LLMProvider *m_provider = nullptr;
    ToolRegistry *m_registry = nullptr;
    AgentLoop *m_agentLoop = nullptr;
    QPointer<AgentPanel> m_agentPanel;
    ConfigManager *m_config = nullptr;
    PermissionManager *m_permissions = nullptr;
    CodebaseIndexer *m_codebaseIndexer = nullptr;
    // Papers selected per conversation, shared between AgentLoop (writer) and
    // the literature tools (readers on their own worker threads).
    LiteratureScope *m_literatureScope = nullptr;
    CustomToolManager *m_customToolManager = nullptr;
    AuditLogger *m_auditLogger = nullptr;
    ContextMenuHandler *m_contextMenuHandler = nullptr;
    ProjectSandbox *m_sandbox = nullptr;
    // Debounces the rescan triggered by document saves: several saves in a row
    // (e.g. a multi-file commit) should produce one scan, not one per file.
    QTimer *m_rescanTimer = nullptr;
    QSet<KTextEditor::View*> m_installedViews;

    friend class AgentConfigPage;
};

// Forward declaration for AgentGuiClient private method
class AgentGuiClient : public QObject, public KXMLGUIClient
{
    Q_OBJECT
public:
    AgentGuiClient(KateAgentPlugin *plugin, KTextEditor::MainWindow *mainwindow);
    ~AgentGuiClient() override;
    QWidget* panel() const;
    
private:
    void createToolView();
    
    KateAgentPlugin *m_plugin;
    KTextEditor::MainWindow *m_mainWindow;
    AgentPanel *m_panel;
    QWidget *m_toolView = nullptr;
};

#endif
