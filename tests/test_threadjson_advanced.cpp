#include <QtTest/QtTest>
#include "../src/threadjson.h"
#include "../src/ithreadstorage.h"
#include <QFile>
#include <QDir>
#include <QTemporaryDir>

class TestThreadJsonAdvanced : public QObject
{
    Q_OBJECT

private:
    QString m_testProjectId;
    IThreadStorage* m_storage;

private slots:
    void initTestCase()
    {
        m_testProjectId = QStringLiteral("test-kate-agent-%1").arg(QDateTime::currentMSecsSinceEpoch());
        ThreadJsonStorage::setCurrentProjectId(m_testProjectId);
        m_storage = &ThreadJsonStorage::instance();
    }

    void cleanup()
    {
        QStringList threads = m_storage->listThreads();
        for (const QString &id : threads) {
            m_storage->deleteThread(id);
        }
    }

    void testGetThreadDir()
    {
        QString dir = ThreadJsonStorage::getThreadDir();
        QVERIFY(!dir.isEmpty());
        QVERIFY(QDir(dir).exists());
    }

    void testGetProjectPrefixSimple()
    {
        QCOMPARE(ThreadJsonStorage::getProjectPrefix("myproject"), QStringLiteral("myproject_"));
    }

    void testGetProjectPrefixWithSpaces()
    {
        QCOMPARE(ThreadJsonStorage::getProjectPrefix("my project"), QStringLiteral("my_project_"));
    }

    void testGetProjectPrefixWithSlashes()
    {
        QCOMPARE(ThreadJsonStorage::getProjectPrefix("my/project"), QStringLiteral("my_project_"));
        QCOMPARE(ThreadJsonStorage::getProjectPrefix("my\\path"), QStringLiteral("my_path_"));
    }

    void testGetProjectPrefixWithSpecialChars()
    {
        QString result = ThreadJsonStorage::getProjectPrefix("proj:name*test?\"<>");
        QCOMPARE(result, QStringLiteral("proj_name_test_____"));
    }

    void testGetProjectPrefixWithPipe()
    {
        QCOMPARE(ThreadJsonStorage::getProjectPrefix("a|b"), QStringLiteral("a_b_"));
    }

    void testGetProjectPrefixEmpty()
    {
        QCOMPARE(ThreadJsonStorage::getProjectPrefix(""), QString());
    }

    void testSetCurrentProjectId()
    {
        QString testId = QStringLiteral("proj-test-%1").arg(QDateTime::currentMSecsSinceEpoch());
        ThreadJsonStorage::setCurrentProjectId(testId);
        QCOMPARE(ThreadJsonStorage::getCurrentProjectId(), testId);
        ThreadJsonStorage::setCurrentProjectId(m_testProjectId);
    }

    void testGetThreadFilePath()
    {
        QString path = ThreadJsonStorage::getThreadFilePath(m_testProjectId);
        QVERIFY(path.contains("threads.json"));
        QVERIFY(path.contains(m_testProjectId));
    }

    void testSaveAndLoadRoundTrip()
    {
        QString threadId = QStringLiteral("roundtrip-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> messages;
        messages.append({QStringLiteral("user"), QStringLiteral("Hello"), QString(), QString(), QString()});
        messages.append({QStringLiteral("assistant"), QStringLiteral("Hi there!"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, messages));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 2);
        QCOMPARE(loaded[0].role, QStringLiteral("user"));
        QCOMPARE(loaded[0].content, QStringLiteral("Hello"));
        QCOMPARE(loaded[1].role, QStringLiteral("assistant"));
        QCOMPARE(loaded[1].content, QStringLiteral("Hi there!"));
    }

    void testSaveEmptyMessages()
    {
        QString threadId = QStringLiteral("empty-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> messages;

        QVERIFY(m_storage->saveThread(threadId, messages));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 0);
    }

    void testSaveMessagesWithAllFields()
    {
        QString threadId = QStringLiteral("allfields-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> messages;
        messages.append({QStringLiteral("user"), QStringLiteral("content"), QStringLiteral("Write"), QString(), QString()});
        messages.append({QStringLiteral("tool"), QStringLiteral("result"), QString(), QStringLiteral("call_123"), QString()});

        QVERIFY(m_storage->saveThread(threadId, messages));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 2);
        QCOMPARE(loaded[0].profile, QStringLiteral("Write"));
        QCOMPARE(loaded[1].toolCallId, QStringLiteral("call_123"));
    }

    void testSaveMultipleThreads()
    {
        QString id1 = QStringLiteral("multi1-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString id2 = QStringLiteral("multi2-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(id1, msgs));
        QVERIFY(m_storage->saveThread(id2, msgs));

        QStringList threads = m_storage->listThreads();
        QVERIFY(threads.contains(id1));
        QVERIFY(threads.contains(id2));
    }

    void testLoadNonExistentThread()
    {
        QList<LLMMessage> loaded = m_storage->loadThread("nonexistent-thread-xyz");
        QCOMPARE(loaded.size(), 0);
    }

    void testLoadThreadTitle()
    {
        QString threadId = QStringLiteral("title-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs, QString(), "My Test Title"));
        QCOMPARE(m_storage->loadThreadTitle(threadId), QStringLiteral("My Test Title"));
    }

    void testLoadThreadTitleMissing()
    {
        QString threadId = QStringLiteral("notitle-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs));
        QVERIFY(m_storage->loadThreadTitle(threadId).isEmpty());
    }

    void testDeleteThread()
    {
        QString threadId = QStringLiteral("del-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs));
        QVERIFY(m_storage->deleteThread(threadId));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 0);
    }

    void testDeleteNonExistentThread()
    {
        QVERIFY(!m_storage->deleteThread("nonexistent-del-xyz"));
    }

    void testDeleteThenSave()
    {
        QString threadId = QStringLiteral("delresave-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs1;
        msgs1.append({QStringLiteral("user"), QStringLiteral("first"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs1));

        QVERIFY(m_storage->deleteThread(threadId));

        QList<LLMMessage> msgs2;
        msgs2.append({QStringLiteral("user"), QStringLiteral("second"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs2));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded[0].content, QStringLiteral("second"));
    }

    void testOverwriteThread()
    {
        QString threadId = QStringLiteral("overwrite-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs1;
        msgs1.append({QStringLiteral("user"), QStringLiteral("version1"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs1));

        QList<LLMMessage> msgs2;
        msgs2.append({QStringLiteral("user"), QStringLiteral("version2"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs2));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded[0].content, QStringLiteral("version2"));
    }

    void testMalformedJSONFile()
    {
        QString filePath = ThreadJsonStorage::getThreadFilePath(m_testProjectId);
        QString backupPath = filePath + ".bak";
        if (QFile::exists(filePath)) {
            QFile::rename(filePath, backupPath);
        }

        QFile file(filePath);
        if (file.open(QIODevice::WriteOnly)) {
            file.write("NOT VALID JSON {{{}}}");
            file.close();
        }

        QList<LLMMessage> loaded = m_storage->loadThread("any-thread");
        QCOMPARE(loaded.size(), 0);

        if (QFile::exists(backupPath)) {
            QFile::remove(filePath);
            QFile::rename(backupPath, filePath);
        }
    }

    void testEmptyJSONFile()
    {
        QString filePath = ThreadJsonStorage::getThreadFilePath(m_testProjectId);
        QString backupPath = filePath + ".bak2";
        if (QFile::exists(filePath)) {
            QFile::rename(filePath, backupPath);
        }

        QFile file(filePath);
        if (file.open(QIODevice::WriteOnly)) {
            file.close();
        }

        QList<LLMMessage> loaded = m_storage->loadThread("any-thread");
        QCOMPARE(loaded.size(), 0);

        if (QFile::exists(backupPath)) {
            QFile::remove(filePath);
            QFile::rename(backupPath, filePath);
        }
    }

    void testProjectIsolation()
    {
        QString projA = QStringLiteral("iso-proj-A-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString projB = QStringLiteral("iso-proj-B-%1").arg(QDateTime::currentMSecsSinceEpoch());

        QString threadIdA = QStringLiteral("thread-a-%1").arg(QDateTime::currentMSecsSinceEpoch());

        QList<LLMMessage> msgsA;
        msgsA.append({QStringLiteral("user"), QStringLiteral("project A message"), QString(), QString(), QString()});

        ThreadJsonStorage::setCurrentProjectId(projA);
        QVERIFY(m_storage->saveThread(threadIdA, msgsA));

        ThreadJsonStorage::setCurrentProjectId(projB);
        QStringList threadsB = m_storage->listThreads();
        QVERIFY(!threadsB.contains(threadIdA));

        ThreadJsonStorage::setCurrentProjectId(projA);
        QStringList threadsA = m_storage->listThreads();
        QVERIFY(threadsA.contains(threadIdA));
        m_storage->deleteThread(threadIdA);

        ThreadJsonStorage::setCurrentProjectId(m_testProjectId);
    }

    void testLargeMessageContent()
    {
        QString threadId = QStringLiteral("large-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QString(50000, QChar('x')), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded[0].content.size(), 50000);
    }

    void testUnicodeContent()
    {
        QString threadId = QStringLiteral("unicode-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("こんにちは世界 🌍 Привет"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded[0].content, QStringLiteral("こんにちは世界 🌍 Привет"));
    }

    void testListThreadsForProject()
    {
        QString projId = QStringLiteral("list-proj-%1").arg(QDateTime::currentMSecsSinceEpoch());
        ThreadJsonStorage::setCurrentProjectId(projId);

        QString threadId = QStringLiteral("list-thread-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs));

        QStringList threads = m_storage->listThreadsForProject(projId);
        QVERIFY(threads.contains(threadId));

        m_storage->deleteThread(threadId);
        ThreadJsonStorage::setCurrentProjectId(m_testProjectId);
    }

    void testSaveThreadWithModel()
    {
        QString threadId = QStringLiteral("model-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("test"), QString(), QString(), QString()});

        QVERIFY(m_storage->saveThread(threadId, msgs, "gpt-4"));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 1);
    }

    void testManyMessagesInThread()
    {
        QString threadId = QStringLiteral("many-msgs-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QList<LLMMessage> msgs;
        for (int i = 0; i < 100; ++i) {
            msgs.append({QStringLiteral("user"), QStringLiteral("msg %1").arg(i), QString(), QString(), QString()});
            msgs.append({QStringLiteral("assistant"), QStringLiteral("resp %1").arg(i), QString(), QString(), QString()});
        }

        QVERIFY(m_storage->saveThread(threadId, msgs));

        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 200);
        QCOMPARE(loaded[0].content, QStringLiteral("msg 0"));
        QCOMPARE(loaded[199].content, QStringLiteral("resp 99"));
    }

    void testDeleteThreadCrossProject()
    {
        QString projectA = QStringLiteral("project-a-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString projectB = QStringLiteral("project-b-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString threadId = QStringLiteral("cross-delete-%1").arg(QDateTime::currentMSecsSinceEpoch());

        ThreadJsonStorage::setCurrentProjectId(projectA);
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("cross-project test"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs));

        QStringList threadsInA = m_storage->listThreads();
        QVERIFY(threadsInA.contains(threadId));

        ThreadJsonStorage::setCurrentProjectId(projectB);
        QStringList threadsInB = m_storage->listThreads();
        QVERIFY(!threadsInB.contains(threadId));

        bool deleted = m_storage->deleteThread(threadId);
        QVERIFY2(deleted, "deleteThread should find and delete the thread from project A's file");

        ThreadJsonStorage::setCurrentProjectId(projectA);
        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 0);

        QFile::remove(ThreadJsonStorage::getThreadFilePath(projectA));
        QFile::remove(ThreadJsonStorage::getThreadFilePath(projectB));
    }

    void testDeleteThreadFallbackToAllFiles()
    {
        QString projectA = QStringLiteral("fallback-proj-a-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString projectB = QStringLiteral("fallback-proj-b-%1").arg(QDateTime::currentMSecsSinceEpoch());
        QString threadId = QStringLiteral("fallback-del-%1").arg(QDateTime::currentMSecsSinceEpoch());

        ThreadJsonStorage::setCurrentProjectId(projectA);
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("thread in A"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs));

        ThreadJsonStorage::setCurrentProjectId(projectB);

        QStringList threadsInB = m_storage->listThreads();
        QVERIFY(!threadsInB.contains(threadId));

        bool deleted = m_storage->deleteThread(threadId);
        QVERIFY2(deleted, "deleteThread should find and delete the thread from project A's file via fallback");

        ThreadJsonStorage::setCurrentProjectId(projectA);
        QList<LLMMessage> loaded = m_storage->loadThread(threadId);
        QCOMPARE(loaded.size(), 0);

        QFile::remove(ThreadJsonStorage::getThreadFilePath(projectA));
        QFile::remove(ThreadJsonStorage::getThreadFilePath(projectB));
    }
    /**
     * The literature selection must round-trip through the thread file, and it
     * must not clobber the messages that live in the same record.
     */
    void testLiteratureSelectionRoundTrip()
    {
        const QString threadId = QStringLiteral("lit-roundtrip-%1")
                                     .arg(QDateTime::currentMSecsSinceEpoch());

        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("hello"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs, QStringLiteral("model-x"),
                                      QStringLiteral("Lit Chat")));

        LiteratureSelectionEntry entry;
        entry.documentId = 17;
        entry.title = QStringLiteral("Deep Residual Learning");
        entry.year = 2016;
        entry.itemCount = 388;
        entry.equationCount = 4;

        LiteratureSelection selection;
        selection.append(entry);
        QVERIFY(m_storage->saveThreadSelection(threadId, selection));

        // Messages, model and title must survive a selection-only save.
        QCOMPARE(m_storage->loadThread(threadId).size(), 1);
        QCOMPARE(m_storage->loadThread(threadId).at(0).content, QStringLiteral("hello"));
        QCOMPARE(m_storage->loadThreadTitle(threadId), QStringLiteral("Lit Chat"));

        const LiteratureSelection loaded = m_storage->loadThreadSelection(threadId);
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded.documentIds(), QList<qint64>{17});
        QCOMPARE(loaded.entries().at(0).title, QStringLiteral("Deep Residual Learning"));
        QCOMPARE(loaded.entries().at(0).year, 2016);
        QCOMPARE(loaded.entries().at(0).itemCount, 388);
        QCOMPARE(loaded.entries().at(0).equationCount, 4);

        // Clearing is a real state, not a no-op.
        QVERIFY(m_storage->saveThreadSelection(threadId, LiteratureSelection()));
        QVERIFY(m_storage->loadThreadSelection(threadId).isEmpty());
        QCOMPARE(m_storage->loadThread(threadId).size(), 1);
    }

    /**
     * A scope set before the first message must not create a message-less
     * thread record: that would show up as a phantom empty chat tab on restart.
     */
    void testSelectionBeforeFirstMessageCreatesNoThread()
    {
        const QString threadId = QStringLiteral("lit-early-%1")
                                     .arg(QDateTime::currentMSecsSinceEpoch());

        LiteratureSelectionEntry entry;
        entry.documentId = 3;
        LiteratureSelection selection;
        selection.append(entry);

        QVERIFY(m_storage->saveThreadSelection(threadId, selection));
        QVERIFY2(!m_storage->listThreads().contains(threadId),
                 "an empty thread record must not be created just to hold a scope");

        // Once the conversation starts, the record exists and the scope is
        // written along with it by ThreadStorage::saveThread().
        QList<LLMMessage> msgs;
        msgs.append({QStringLiteral("user"), QStringLiteral("first"), QString(), QString(), QString()});
        QVERIFY(m_storage->saveThread(threadId, msgs));
        QVERIFY(m_storage->listThreads().contains(threadId));
    }
};

QTEST_MAIN(TestThreadJsonAdvanced)
#include "test_threadjson_advanced.moc"
