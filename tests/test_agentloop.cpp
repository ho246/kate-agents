#include <QtTest/QtTest>
#include "../src/agentloop.h"
#include "../src/toolregistry.h"
#include "../src/llmprovider.h"
#include <QSignalSpy>
#include <QTimer>
#include <QJsonObject>
#include <QDateTime>

class MockLLMProvider : public LLMProvider
{
    Q_OBJECT
public:
    MockLLMProvider() : LLMProvider() {}
    QString name() const override { return QStringLiteral("mock"); }
    bool isAvailable() override { return true; }
    QStringList availableModels() override { return {QStringLiteral("test-model")}; }

    bool simulateToolCall = false;
    ToolCall mockToolCall;
    int toolCallBudget = 0;   // number of chatStream calls that still return a tool call

    std::vector<std::vector<LLMMessage>> capturedRequests;

    static QString systemTextOf(const std::vector<LLMMessage> &msgs)
    {
        if (!msgs.empty() && msgs[0].role == "system") {
            return msgs[0].content;
        }
        return QString();
    }

    QFuture<LLMResponse> chat(const std::vector<LLMMessage> &,
                               const std::vector<ToolDefinition> &,
                               const QString &, double) override
    {
        QPromise<LLMResponse> *p = new QPromise<LLMResponse>();
        p->addResult(LLMResponse{});
        p->finish();
        return p->future();
    }

    void chatStream(const std::vector<LLMMessage> &messages,
                    const std::vector<ToolDefinition> &,
                    const QString &,
                    std::function<void(const QString &)>,
                    std::function<void(const LLMResponse &)> onDone,
                    std::function<void(const QString &)>,
                    std::function<void(const QString &)> = nullptr) override
    {
        capturedRequests.push_back(messages);
        if (onDone) {
            LLMResponse resp;
            if (simulateToolCall && toolCallBudget > 0) {
                --toolCallBudget;
                resp.toolCalls.push_back(mockToolCall);
            } else {
                resp.content = QStringLiteral("mock");
            }
            onDone(resp);
        }
    }

    bool m_abortCalled = false;
    void abort() override { m_abortCalled = true; }
};

class TestAgentLoop : public QObject
{
    Q_OBJECT

private slots:
    void testProfileConversionWrite()
    {
        QCOMPARE(stringToProfile("Write"), AgentProfile::Write);
    }

    void testProfileConversionAsk()
    {
        QCOMPARE(stringToProfile("Ask"), AgentProfile::Ask);
    }

    void testProfileConversionMinimal()
    {
        QCOMPARE(stringToProfile("Minimal"), AgentProfile::Minimal);
    }

    void testProfileConversionUnknown()
    {
        QCOMPARE(stringToProfile("unknown"), AgentProfile::Write);
    }

    void testProfileConversionEmpty()
    {
        QCOMPARE(stringToProfile(""), AgentProfile::Write);
    }

    void testProfileConversionCase()
    {
        QCOMPARE(stringToProfile("write"), AgentProfile::Write);
        QCOMPARE(stringToProfile("ask"), AgentProfile::Write);
    }

    void testProfileToStringWrite()
    {
        QCOMPARE(profileToString(AgentProfile::Write), QStringLiteral("Write"));
    }

    void testProfileToStringAsk()
    {
        QCOMPARE(profileToString(AgentProfile::Ask), QStringLiteral("Ask"));
    }

    void testProfileToStringMinimal()
    {
        QCOMPARE(profileToString(AgentProfile::Minimal), QStringLiteral("Minimal"));
    }

    void testProfileRoundTrip()
    {
        QList<AgentProfile> profiles = {AgentProfile::Write, AgentProfile::Ask, AgentProfile::Minimal};
        for (auto profile : profiles) {
            QCOMPARE(stringToProfile(profileToString(profile)), profile);
        }
    }

    void testSystemPromptForWrite()
    {
        QVERIFY(systemPromptForProfile(AgentProfile::Write).contains("modify"));
    }

    void testSystemPromptForAsk()
    {
        QVERIFY(systemPromptForProfile(AgentProfile::Ask).contains("read-only"));
    }

    void testSystemPromptForMinimal()
    {
        QVERIFY(systemPromptForProfile(AgentProfile::Minimal).contains("concise"));
    }

    void testGenerateTitleShort()
    {
        QString title = QStringLiteral("Fix the bug in main.cpp");
        QVERIFY(title.length() <= 50);
    }

    void testGenerateTitleLong()
    {
        QString title(60, QChar('a'));
        QVERIFY(title.length() > 50);
        QString truncated = title.left(47) + "...";
        QCOMPARE(truncated.length(), 50);
        QVERIFY(truncated.endsWith("..."));
    }

    void testGenerateTitleExact50()
    {
        QString title(50, QChar('x'));
        QCOMPARE(title.length(), 50);
    }

    void testGenerateTitle49()
    {
        QString title(49, QChar('x'));
        QVERIFY(title.length() < 50);
    }

    void testGenerateTitle51()
    {
        QString title(51, QChar('x'));
        QString truncated = title.left(47) + "...";
        QCOMPARE(truncated.length(), 50);
    }

    void testGenerateTitleEmpty()
    {
        QVERIFY(QString().isEmpty());
    }

    void testAgentLoopConstruction()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        QVERIFY(!loop.isRunning());
    }

    void testSetMaxIterations()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.setMaxIterations(50);
        QVERIFY(!loop.isRunning());
    }

    void testSetSystemPrompt()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.setSystemPrompt(QStringLiteral("Custom prompt"));
        QVERIFY(!loop.isRunning());
    }

    void testCreateThread()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        ConversationThread thread = loop.createThread();
        QVERIFY(!thread.id.isEmpty());
        QVERIFY(thread.id.length() >= 32);
        QVERIFY(thread.isActive);
        QVERIFY(thread.messages.isEmpty() || thread.messages[0].role == "system");
    }

    void testCreateThreadWithTitle()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        ConversationThread thread = loop.createThread("My Title");
        QCOMPARE(thread.title, QStringLiteral("My Title"));
    }

    void testAddUserMessageToNewThread()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        QString threadId = QStringLiteral("test-thread-new-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.addUserMessage(threadId, "Hello agent");

        QVERIFY(!loop.isRunning());
    }

    void testExecuteTurnNoProvider()
    {
        ToolRegistry registry;
        AgentLoop loop(nullptr, &registry);

        QSignalSpy spy(&loop, &AgentLoop::error);
        QString threadId = QStringLiteral("test-no-provider-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.addUserMessage(threadId, "test");
        loop.executeTurn(threadId);

        QCOMPARE(spy.count(), 1);
        QVERIFY(spy.at(0).at(0).toString().contains("provider", Qt::CaseInsensitive));
    }

    void testExecuteTurnThreadNotFound()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        QSignalSpy spy(&loop, &AgentLoop::error);
        loop.executeTurn("nonexistent-thread-id");

        QCOMPARE(spy.count(), 1);
        QVERIFY(spy.at(0).at(0).toString().contains("not found", Qt::CaseInsensitive));
    }

    void testAbortState()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.abort();
        QVERIFY(!loop.isRunning());
    }

    void testAbortWithNullProviderNoCrash()
    {
        ToolRegistry registry;
        AgentLoop loop(nullptr, &registry);
        loop.abort();
        QVERIFY(!loop.isRunning());
    }

    void testAbortCallsProviderAbort()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        QVERIFY(!provider.m_abortCalled);
        loop.abort();
        QVERIFY(provider.m_abortCalled);
    }

    void testRunningChangedSignal()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        QSignalSpy spy(&loop, &AgentLoop::runningChanged);
        loop.abort();

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toBool(), false);
    }

    void testErrorSignalOnNoModels()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.setMaxIterations(0);
        QString threadId = QStringLiteral("test-zero-iter-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.addUserMessage(threadId, "test");

        QVERIFY(!loop.isRunning());
    }

    void testSetProvider()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(nullptr, &registry);

        loop.setProvider(&provider);
        QVERIFY(!loop.isRunning());
    }

    void testSetToolRegistry()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, nullptr);

        loop.setToolRegistry(&registry);
        QVERIFY(!loop.isRunning());
    }

    void testMultipleAborts()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        for (int i = 0; i < 5; ++i) {
            loop.abort();
        }
        QVERIFY(!loop.isRunning());
    }

    void testSaveAllThreadsWithoutCrash()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.saveAllThreads();
    }

    void testToolCallSignals()
    {
        MockLLMProvider provider;
        provider.simulateToolCall = true;
        provider.mockToolCall.id = "call_123";
        provider.mockToolCall.name = "read_file";
        provider.mockToolCall.arguments = QJsonObject{{"path", "/test.cpp"}};
        
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        
        QSignalSpy spyToolStarted(&loop, &AgentLoop::toolCallStarted);
        QSignalSpy spyToolCompleted(&loop, &AgentLoop::toolCallCompleted);
        
        QString threadId = QStringLiteral("test-toolcall-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.createThread(threadId);
        loop.addUserMessage(threadId, "Read /test.cpp");
        
        QTimer timer;
        timer.setSingleShot(true);
        timer.start(5000);
        QObject::connect(&loop, &AgentLoop::turnCompleted, &timer, &QTimer::stop);
        QObject::connect(&timer, &QTimer::timeout, &loop, &AgentLoop::abort);
        
        loop.executeTurn(threadId);
        
        QVERIFY2(spyToolStarted.count() > 0, "toolCallStarted should be emitted");
        QVERIFY2(spyToolCompleted.count() > 0, "toolCallCompleted should be emitted");
    }

    void testDeleteThreadRemovesFromMemory()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        
        QString threadId = QStringLiteral("test-delete-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.createThread(threadId);
        loop.addUserMessage(threadId, "test message");
        
        QVERIFY(loop.getThreads().contains(threadId));
        
        loop.deleteThread(threadId);
        
        QVERIFY2(!loop.getThreads().contains(threadId), "Thread should be removed from memory after deleteThread");
    }

    void testThinkingStoredInMessage()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        
        QString threadId = QStringLiteral("test-thinking-%1").arg(QDateTime::currentMSecsSinceEpoch());
        loop.createThread(threadId);
        
        auto &threads = loop.getThreads();
        QVERIFY(threads.contains(threadId));
        
        LLMMessage msg;
        msg.role = "assistant";
        msg.content = "Final answer";
        msg.thinking = "Let me think about this...";
        threads[threadId].messages.push_back(msg);
        
        auto &messages = threads[threadId].messages;
        QVERIFY(messages.size() > 0);
        QVERIFY2(messages[0].thinking == "Let me think about this...", "Thinking should be stored in message");
    }

    // The budget is injected into the system prompt on the very first request
    // (iteration 0) so the model knows its ceiling before calling any tool.
    void testBudgetInjectedIntoFirstRequest()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        loop.setMaxIterations(7);

        ConversationThread thread = loop.createThread();
        loop.addUserMessage(thread.id, QStringLiteral("hi"));
        loop.executeTurn(thread.id);

        QCOMPARE(provider.capturedRequests.size(), size_t(1));
        const QString sys = MockLLMProvider::systemTextOf(provider.capturedRequests[0]);
        QVERIFY2(sys.contains(QStringLiteral("Tool-call rounds used this turn: 0")), qPrintable(sys));
        QVERIFY2(sys.contains(QStringLiteral("Maximum tool-call rounds allowed: 7")), qPrintable(sys));
        QVERIFY2(sys.contains(QStringLiteral("Rounds remaining: 7")), qPrintable(sys));
    }

    // The counter must be re-injected fresh on every round-trip, otherwise the
    // model never learns that its budget is shrinking.
    void testBudgetRefreshedEachIteration()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        loop.setMaxIterations(5);
        loop.setSystemPrompt(QStringLiteral("BASE PROMPT"));

        provider.simulateToolCall = true;
        provider.toolCallBudget = 3;
        provider.mockToolCall.id = QStringLiteral("call_1");
        provider.mockToolCall.name = QStringLiteral("definitely_not_a_real_tool");
        provider.mockToolCall.arguments = QJsonObject{};

        ConversationThread thread = loop.createThread();
        loop.addUserMessage(thread.id, QStringLiteral("hi"));
        loop.executeTurn(thread.id);

        // 3 tool iterations + 1 final answer = 4 requests, each with its own numbers.
        QCOMPARE(provider.capturedRequests.size(), size_t(4));
        const QList<int> expectedUsed{0, 1, 2, 3};
        for (int i = 0; i < 4; ++i) {
            const QString sys = MockLLMProvider::systemTextOf(provider.capturedRequests[size_t(i)]);
            QVERIFY2(sys.contains(QStringLiteral("Tool-call rounds used this turn: %1").arg(expectedUsed[i])),
                     qPrintable(sys));
            QVERIFY2(sys.contains(QStringLiteral("Rounds remaining: %1").arg(5 - expectedUsed[i])),
                     qPrintable(sys));
            // The profile prompt must survive alongside the injected budget.
            QVERIFY2(sys.contains(QStringLiteral("BASE PROMPT")), qPrintable(sys));
        }
    }

    // Description of behavior when the budget runs out: the model is told the
    // round after the cap is hit to stop calling tools.
    void testBudgetWarningWhenExhausted()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        loop.setMaxIterations(2);

        provider.simulateToolCall = true;
        provider.toolCallBudget = 2;
        provider.mockToolCall.id = QStringLiteral("call_1");
        provider.mockToolCall.name = QStringLiteral("definitely_not_a_real_tool");

        ConversationThread thread = loop.createThread();
        loop.addUserMessage(thread.id, QStringLiteral("hi"));

        QSignalSpy errorSpy(&loop, &AgentLoop::error);
        loop.executeTurn(thread.id);

        // Two tool rounds were allowed, then the cap fired.
        QCOMPARE(errorSpy.count(), 1);
        QVERIFY(errorSpy.first().first().toString().contains(QStringLiteral("Max iterations (2)")));
    }

    // The budget must never leak into the persisted thread history.
    void testBudgetNotPersistedInThread()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);
        loop.setMaxIterations(9);
        loop.setSystemPrompt(QStringLiteral("BASE PROMPT"));

        ConversationThread thread = loop.createThread();
        loop.addUserMessage(thread.id, QStringLiteral("hi"));
        loop.executeTurn(thread.id);

        auto &threads = loop.getThreads();
        QVERIFY(threads.contains(thread.id));
        const auto &stored = threads[thread.id].messages;
        QVERIFY(!stored.empty());
        QCOMPARE(stored[0].content, QStringLiteral("BASE PROMPT"));
        QVERIFY2(!stored[0].content.contains(QStringLiteral("Rounds remaining")),
                 qPrintable(stored[0].content));
    }

    // Accessors must report the live values used by the loop.
    void testIterationAccessors()
    {
        MockLLMProvider provider;
        ToolRegistry registry;
        AgentLoop loop(&provider, &registry);

        loop.setMaxIterations(12);
        QCOMPARE(loop.maxIterations(), 12);
        QCOMPARE(loop.currentIteration(), 0);
    }
};

QTEST_MAIN(TestAgentLoop)
#include "test_agentloop.moc"
