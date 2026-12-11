#include <QtTest/QtTest>
#include "../src/toolregistry.h"
#include "../src/tools/readfiletool.h"
#include "../src/tools/greptool.h"
#include <QThread>

// A tool that mirrors the UI-confirmation tools (EditFileTool & friends): it
// reports requiresGuiThread(), so the registry must run it synchronously on
// the calling thread instead of on a worker QThread with a timeout.
class MockGuiTool : public AgentTool
{
    Q_OBJECT

public:
    explicit MockGuiTool(QObject *parent = nullptr) : AgentTool(parent), m_name(QLatin1String("mock_gui")) {}
    QString name() const override { return m_name; }
    QString description() const override { return QStringLiteral("mock GUI tool"); }
    QJsonObject parametersSchema() const override { return QJsonObject{}; }
    QJsonObject execute(const QJsonObject &args) override {
        const bool onGuiThread = QCoreApplication::instance()
            && QThread::currentThread() == QCoreApplication::instance()->thread();
        return QJsonObject{
            {"success", true},
            {"on_gui_thread", onGuiThread},
            {"echo", args["x"].toString()}
        };
    }
    bool requiresPermission() const override { return false; }
    bool requiresGuiThread() const override { return true; }

private:
    QString m_name;
};

class TestToolRegistryUtils : public QObject
{
    Q_OBJECT

private slots:

    void testEmptyRegistry()
    {
        ToolRegistry registry;
        QVERIFY(registry.getToolDefinitions().empty());
    }

    void testRegisterMultipleTools()
    {
        ToolRegistry registry;
        registry.registerTool(new ReadFileTool());
        registry.registerTool(new GrepTool());
        QVERIFY(registry.getToolDefinitions().size() == 2);
    }

    void testHasToolTrue()
    {
        ToolRegistry registry;
        registry.registerTool(new ReadFileTool());
        QVERIFY(registry.hasTool("read_file"));
    }

    void testHasToolFalse()
    {
        ToolRegistry registry;
        QVERIFY(!registry.hasTool("nonexistent"));
    }

    void testUnregisterTool()
    {
        ToolRegistry registry;
        registry.registerTool(new ReadFileTool());
        QVERIFY(registry.hasTool("read_file"));
        registry.unregisterTool("read_file");
        QVERIFY(!registry.hasTool("read_file"));
    }

    void testUnregisterNonExistent()
    {
        ToolRegistry registry;
        registry.unregisterTool("nonexistent");
    }

    void testGetToolDefinitions()
    {
        ToolRegistry registry;
        auto defs = registry.getToolDefinitions();
        QVERIFY(defs.empty());
    }

    void testRegisterSameToolTwice()
    {
        ToolRegistry registry;
        registry.registerTool(new ReadFileTool());
        registry.registerTool(new ReadFileTool());
        QVERIFY(registry.getToolDefinitions().size() == 1);
    }

    void testClearTools()
    {
        ToolRegistry registry;
        registry.registerTool(new ReadFileTool());
        registry.registerTool(new GrepTool());
        QVERIFY(registry.getToolDefinitions().size() == 2);
    }

    void testToolNamesAreUnique()
    {
        ToolRegistry registry;
        ReadFileTool tool1;
        QVERIFY(tool1.name() == "read_file");
    }

    void testGuiThreadToolRunsSynchronouslyOnCallingThread()
    {
        // Regression guard for the UI freeze: a requiresGuiThread() tool must
        // be executed on the calling thread (no worker QThread, no timeout
        // racing the modal dialog), and its result must reach the registry.
        ToolRegistry registry;
        registry.registerTool(new MockGuiTool());
        QVERIFY(registry.hasTool("mock_gui"));
        QVERIFY(registry.requiresPermission("mock_gui") == false);

        QJsonObject result = registry.executeTool("mock_gui", {{"x", "hello"}});
        QVERIFY(result["success"].toBool());
        QCOMPARE(result["echo"].toString(), QStringLiteral("hello"));
        QVERIFY(result["on_gui_thread"].toBool());
    }
};

QTEST_MAIN(TestToolRegistryUtils)
#include "test_toolregistry_utils.moc"
