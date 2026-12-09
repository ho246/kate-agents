#include "kateagentplugin.h"
#include "agentloop.h"
#include "llmprovider.h"
#include "openaiprovider.h"
#include "toolregistry.h"
#include "configmanager.h"
#include "permissionmanager.h"
#include "contextMenuHandler.h"
#include "projectsandbox.h"
#include "ui/agentpanel.h"
#include "ui/agentconfigpage.h"
#include "tools/readfiletool.h"
#include "tools/editfiletool.h"
#include "tools/greptool.h"
#include "tools/terminaltool.h"
#include "tools/websearchtool.h"
#include "tools/urlfetchtool.h"
#include "tools/findpathtool.h"
#include "tools/listdirectorytool.h"
#include "tools/createdirectorytool.h"
#include "tools/writefiletool.h"
#include "tools/applydifftool.h"
#include "tools/batchededitstool.h"
#include "codebaseindexer.h"
#include "tools/codebasesearchtool.h"
#include "tools/literaturesearchtool.h"
#include "tools/literatureequationtool.h"
#include "tools/literaturereadtool.h"
#include "literatureselection.h"
#include "customtoolmanager.h"
#include "auditlogger.h"
#include <KActionCollection>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KTextEditor/View>
#include <KTextEditor/MainWindow>
#include <KXMLGUIClient>
#include <KXMLGUIFactory>
#include <KConfigGroup>
#include <KSharedConfig>
#include <QMainWindow>
#include <QDebug>
#include <QTimer>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QObject>
#include <QUrl>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/MainWindow>
#include <KTextEditor/Plugin>
#include <KTextEditor/View>

static QString resolveKateProjectPath(KTextEditor::MainWindow *mainWindow)
{
    if (auto *app = KTextEditor::Editor::instance() ? KTextEditor::Editor::instance()->application() : nullptr) {
    QObject *projectPlugin = app->plugin(QStringLiteral("kateprojectplugin"));
    if (projectPlugin) {
        QObject *activeProject = nullptr;
        QMetaObject::invokeMethod(projectPlugin, "activeProject", Q_RETURN_ARG(QObject *, activeProject));
        if (activeProject) {
            const QString baseDir = activeProject->property("baseDir").toString();
            if (!baseDir.isEmpty() && QDir(baseDir).exists()) {
                return baseDir;
            }
        }
    }
}

    if (mainWindow && mainWindow->activeView() && mainWindow->activeView()->document()) {
        const QUrl url = mainWindow->activeView()->document()->url();
        if (url.isLocalFile()) {
            const QString dirPath = QFileInfo(url.toLocalFile()).absolutePath();
            if (!dirPath.isEmpty()) {
                return dirPath;
            }
        }
    }

    return QDir::currentPath();
}

K_PLUGIN_FACTORY_WITH_JSON(KateAgentPluginFactory, "kateagentplugin.json", registerPlugin<KateAgentPlugin>();)

// AgentGuiClient implementation
AgentGuiClient::AgentGuiClient(KateAgentPlugin *plugin, KTextEditor::MainWindow *mainwindow)
    : QObject()
    , KXMLGUIClient()
    , m_plugin(plugin)
    , m_mainWindow(mainwindow)
{
    setComponentName("kateagent", i18n("Kate Agent"));
    
    m_panel = new AgentPanel(plugin->agentLoop(), plugin->registry(), 
                             plugin->provider(), plugin->config(), 
                             plugin->permissionManager());
    
    auto ac = actionCollection();
    
    auto toggleAction = ac->addAction("kateagent-toggle");
    toggleAction->setText(i18n("Toggle Kate Agent Panel"));
    toggleAction->setIcon(QIcon::fromTheme("preferences-system"));
    ac->setDefaultShortcut(toggleAction, QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_A));
    
    connect(toggleAction, &QAction::triggered, m_plugin, [this]() {
        if (!m_toolView) {
            createToolView();
        }
        
        if (m_toolView->isVisible()) {
            m_mainWindow->hideToolView(m_toolView);
            KConfigGroup group(KSharedConfig::openConfig(), "KateAgent");
            group.writeEntry("PanelVisible", false);
            group.sync();
        } else {
            m_mainWindow->showToolView(m_toolView);
            KConfigGroup group(KSharedConfig::openConfig(), "KateAgent");
            group.writeEntry("PanelVisible", true);
            group.sync();
        }
    });

    m_mainWindow->guiFactory()->addClient(this);

    QTimer::singleShot(0, this, [this]() {
        if (!m_toolView) {
            createToolView();
        }

        KConfigGroup group(KSharedConfig::openConfig(), "KateAgent");
        bool shouldShow = group.readEntry("PanelVisible", false);
        if (shouldShow) {
            m_mainWindow->showToolView(m_toolView);
        }
    });

}

AgentGuiClient::~AgentGuiClient() {
    if (m_mainWindow) {
        m_mainWindow->guiFactory()->removeClient(this);
    }

    if (m_toolView && m_plugin && m_plugin->config()) {
        bool isVisible = m_toolView->isVisible();
        KConfigGroup group(KSharedConfig::openConfig(), "KateAgent");
        group.writeEntry("PanelVisible", isVisible);
        group.sync();
    }
}

QWidget* AgentGuiClient::panel() const { return m_panel; }

void AgentGuiClient::createToolView() {
    m_toolView = m_mainWindow->createToolView(
        m_plugin, 
        "agent_panel", 
        KTextEditor::MainWindow::Right, 
        QIcon::fromTheme("preferences-system"), 
        i18n("Kate Agent")
    );
    m_panel->setParent(m_toolView);
    m_panel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    if (auto *tvLayout = qobject_cast<QBoxLayout*>(m_toolView->layout())) {
        tvLayout->addWidget(m_panel, 1);
    } else if (m_toolView->layout()) {
        m_toolView->layout()->addWidget(m_panel);
    } else {
        QVBoxLayout *layout = new QVBoxLayout(m_toolView);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->addWidget(m_panel, 1);
    }
}

KateAgentPlugin::KateAgentPlugin(QObject *parent, const QVariantList &) : KTextEditor::Plugin(parent)
{
    m_registry = new ToolRegistry(this);
    m_config = new ConfigManager(this);
    m_config->load();
    m_config->save();  // Force save default config so Kate shows config page
    
    // Initialize provider with config
    auto providerCfg = m_config->getProviderConfig(m_config->getActiveProvider());
    m_provider = new OpenAIProvider(providerCfg.baseUrl, providerCfg.apiKey, this);
    
    m_agentLoop = new AgentLoop(m_provider, m_registry, this);
    m_permissions = new PermissionManager(this);
    m_codebaseIndexer = new CodebaseIndexer(this);
    m_rescanTimer = new QTimer(this);
    m_rescanTimer->setSingleShot(true);
    m_rescanTimer->setInterval(1500); // debounce burst saves into one scan
    connect(m_rescanTimer, &QTimer::timeout, this, [this]() {
        if (m_codebaseIndexer) {
            m_codebaseIndexer->startIndexing();
        }
    });
    m_customToolManager = new CustomToolManager(this);
    m_auditLogger = new AuditLogger(this);

    // Shared, thread-safe record of which papers the running conversation is
    // scoped to. The agent writes it when a turn starts; the literature tools
    // read it from their own worker thread.
    m_literatureScope = new LiteratureScope();
    if (m_agentLoop) {
        m_agentLoop->setLiteratureScope(m_literatureScope);
    }
    
    // Wire PermissionManager into ToolRegistry
    m_registry->setPermissionManager(m_permissions);
    
    // Wire audit logger into ToolRegistry
    if (m_auditLogger) {
        m_registry->setAuditLogger(m_auditLogger);
    }
    
    // Initialize context menu handler
    m_contextMenuHandler = new ContextMenuHandler(m_agentLoop, this);
    
    // Load custom tools
    m_customToolManager->loadCustomTools();

    //Initialize Path Sandbox
    m_sandbox = new ProjectSandbox(this);
    
    // Register all tools
    m_registry->registerTool(new ReadFileTool(this));
    m_registry->registerTool(new EditFileTool(this, m_sandbox));
    m_registry->registerTool(new GrepTool(this));
    m_registry->registerTool(new TerminalTool(this, m_sandbox));
    m_registry->registerTool(new WebSearchTool(this));
    m_registry->registerTool(new URLFetchTool(this));
    m_registry->registerTool(new FindPathTool(this, m_sandbox));
    m_registry->registerTool(new ListDirectoryTool(this));
    m_registry->registerTool(new CreateDirectoryTool(this));
    m_registry->registerTool(new WriteFileTool(this, m_sandbox));
    m_registry->registerTool(new ApplyDiffTool(this, m_sandbox));
    m_registry->registerTool(new BatchedEditTool(this, m_sandbox));
    m_registry->registerTool(new CodebaseSearchTool(m_codebaseIndexer, this));

    // Literature access. Registered unconditionally: whether the user has
    // uploaded anything is a question the tools answer, and hiding the tools
    // when the library is empty would make the model believe it has no access
    // to literature at all instead of telling the user to add some.
    m_registry->registerTool(new LiteratureSearchTool(m_literatureScope, this));
    m_registry->registerTool(new LiteratureEquationTool(m_literatureScope, this));
    m_registry->registerTool(new LiteratureReadTool(m_literatureScope, this));
    
    // Register custom tools
    for (const QString &toolName : m_customToolManager->toolNames()) {
        if (AgentTool *customTool = m_customToolManager->tool(toolName)) {
            m_registry->registerTool(customTool);
        }
    }
    
    // Connect custom tool manager signals to re-register tools
    connect(m_customToolManager, &CustomToolManager::toolAdded, this, [this](const QString &name) {
        if (AgentTool *tool = m_customToolManager->tool(name)) {
            m_registry->registerTool(tool);
        }
    });
}

KateAgentPlugin::~KateAgentPlugin()
{
    if (m_agentLoop) {
        if (m_agentLoop->isRunning()) {
            m_agentLoop->abort();
        }
        m_agentLoop->saveAllThreads();
    }
    
    // Save panel visibility state - check actual visibility if toolView exists
    if (m_config) {
        // Note: We can't access m_guiClient here, so we rely on the state being saved
        // whenever visibility changes via toggle action
        m_config->save();
    }

    // The literature tools hold a raw pointer to the scope, and the plugin
    // member is not a QObject. Free it last, after the agent can no longer be
    // running, so no in-flight tool call can dereference a dead scope.
    delete m_literatureScope;
    m_literatureScope = nullptr;
}

QObject *KateAgentPlugin::createView(KTextEditor::MainWindow *mw)
{
    // Set up context menu installation for all views
    connect(mw, &KTextEditor::MainWindow::viewCreated, this, [this](KTextEditor::View *view) {
        if (!view || !m_contextMenuHandler || m_installedViews.contains(view)) {
            return;
        }
        m_installedViews.insert(view);
        m_contextMenuHandler->installContextMenu(view);

        // Track saves so the codebase index follows edits made during the
        // session instead of only refreshing on project open / first search.
        // KTextEditor::Document emits documentUrlChanged on save; connect to
        // that (fires once per save with the persisted URL).
        if (view->document()) {
            connect(view->document(), &KTextEditor::Document::documentUrlChanged,
                    this, [this](KTextEditor::Document *document) {
                if (document && document->url().isLocalFile()) {
                    onDocumentSaved(document);
                }
            });
        }

        // Clean up when view is destroyed
        connect(view, &QObject::destroyed, this, [this, view]() {
            m_installedViews.remove(view);
        });
    });
    
    m_agentLoop->setMainWindow(mw);
    m_sandbox->setMainWindow(mw);

    refreshProjectPath(mw);

    if (mw) {
        connect(mw, &KTextEditor::MainWindow::viewChanged,
                this, [this, mw](KTextEditor::View *) {
            refreshProjectPath(mw);
        });
    }
    
    return new AgentGuiClient(this, mw);
}

KTextEditor::ConfigPage *KateAgentPlugin::configPage(int number, QWidget *parent)
{
    // Kate calls configPage() with different numbers to discover config pages
    // Return nullptr for number != 0, only create page for number == 0
    if (number != 0) {
        return nullptr;
    }
    Q_UNUSED(parent)
    return new AgentConfigPage(parent, this);
}

void KateAgentPlugin::savePanelState()
{
    // This slot can be called to save the current panel state
    // The actual implementation is in AgentGuiClient destructor where m_toolView is accessible
    if (m_config) {
        m_config->save();
    }
}

void KateAgentPlugin::refreshProjectPath(KTextEditor::MainWindow *mainWindow)
{
    if (!m_codebaseIndexer) {
        return;
    }
    const QString path = resolveKateProjectPath(mainWindow);
    if (!path.isEmpty() && path != m_codebaseIndexer->projectPath()) {
        m_codebaseIndexer->setProjectPath(path);
        // Kick off a background scan right away instead of waiting for the
        // first codebase_search call: the scan re-checks every file's mtime
        // against the cache and only re-parses what changed, so this is cheap
        // when the cache is fresh and fixes staleness when it is not.
        m_codebaseIndexer->startIndexing();
    }
}

void KateAgentPlugin::onDocumentSaved(KTextEditor::Document *document)
{
    if (!m_codebaseIndexer || !document) {
        return;
    }
    const QUrl url = document->url();
    if (!url.isLocalFile()) {
        return;
    }
    const QString filePath = url.toLocalFile();
    // Only files the indexer would index matter; markDirty() is a cheap no-op
    // for everything else (the meta map simply has no entry). Dropping the
    // cached meta entry makes the next scan's mtime comparison treat the file
    // as changed even when the size/mtime would otherwise look unchanged.
    m_codebaseIndexer->markDirty(filePath);
    scheduleRescan();
}

void KateAgentPlugin::scheduleRescan()
{
    if (m_codebaseIndexer && !m_codebaseIndexer->isIndexing() && m_rescanTimer) {
        // Debounced: repeated saves restart the timer, so a burst produces one
        // scan after quiescence rather than a scan per saved file.
        m_rescanTimer->start();
    }
}
#include "kateagentplugin.moc"

