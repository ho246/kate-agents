#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include "../src/tools/greptool.h"

class TestGrepTool : public QObject
{
    Q_OBJECT

private slots:

    void testGrepToolName()
    {
        GrepTool tool;
        QVERIFY(tool.name() == "grep");
    }

    void testGrepToolDescription()
    {
        GrepTool tool;
        QVERIFY(!tool.description().isEmpty());
    }

    void testGrepToolParameters()
    {
        GrepTool tool;
        QJsonObject schema = tool.parametersSchema();
        QVERIFY(schema.contains("properties"));
    }

    // Read-only tool, so it does not prompt for permission (same policy as
    // DiagnosticsTool).
    void testGrepToolRequiresPermission()
    {
        GrepTool tool;
        QVERIFY(tool.requiresPermission() == false);
    }

    // An empty path is not an error: GrepTool falls back to the current
    // directory, as advertised by "default: ." in the parameter schema.
    void testGrepToolExecuteEmptyPathDefaultsToCwd()
    {
        GrepTool tool;
        QJsonObject args{
            {"path", ""},
            {"pattern", "test"},
            {"max_results", 1}  // bound the amount of work
        };
        const QJsonObject result = tool.execute(args);
        QVERIFY(result["success"] == true);
        QVERIFY(!result.contains("error"));
    }

    void testGrepToolExecuteEmptyPattern()
    {
        GrepTool tool;
        // Use an existing path so the only reason to fail is the empty pattern.
        QJsonObject args{{"path", "."}, {"pattern", ""}};
        const QJsonObject result = tool.execute(args);
        QVERIFY(result["success"] == false);
        QVERIFY(result.contains("error"));
    }

    void testGrepToolExecuteNotExists()
    {
        GrepTool tool;
        QJsonObject args{{"path", "/nonexistent/file"}, {"pattern", "test"}};
        QJsonObject result = tool.execute(args);
        QVERIFY(result["success"] == false);
    }

    // Backup snapshots written by EditFileTool / ApplyDiffTool must not show up
    // in search results: they are stale duplicates of files already in the tree.
    void testGrepToolExcludesBackupFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString needle = QStringLiteral("NEEDLE_MARKER");

        auto writeFile = [&dir, &needle](const QString &name) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(needle.toUtf8() + '\n');
            f.close();
        };

        writeFile(QStringLiteral("code.cpp"));
        writeFile(QStringLiteral("code.cpp.bak.20261201-152753"));
        writeFile(QStringLiteral("code.cpp.bak"));

        GrepTool tool;
        QJsonObject args{
            {"path", dir.path()},
            {"pattern", needle},
            {"max_results", 50}
        };
        const QJsonObject result = tool.execute(args);

        QVERIFY(result["success"] == true);
        const QJsonArray results = result["results"].toArray();
        QCOMPARE(results.size(), 1);

        const QString found = results.at(0).toObject()["file"].toString();
        QVERIFY(found.endsWith(QStringLiteral("code.cpp")));
        QVERIFY(!found.contains(QStringLiteral(".bak")));
    }

    // Exactly maxResults matches available: the result set is complete, so the
    // flag must stay false. This is why the tool scans one match past the cap
    // instead of inferring truncation from count == max_results.
    void testGrepToolNotTruncatedWhenExactlyAtLimit()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString needle = QStringLiteral("NEEDLE_MARKER");
        for (int i = 0; i < 3; ++i) {
            QFile f(dir.filePath(QStringLiteral("f%1.txt").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(needle.toUtf8() + '\n');
            f.close();
        }

        GrepTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", dir.path()},
            {"pattern", needle},
            {"max_results", 3}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["count"].toInt(), 3);
        QCOMPARE(result["results"].toArray().size(), 3);
        QVERIFY(result["truncated"].toBool() == false);
        QVERIFY(!result.contains("message"));
    }

    void testGrepToolReportsTruncation()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString needle = QStringLiteral("NEEDLE_MARKER");
        for (int i = 0; i < 3; ++i) {
            QFile f(dir.filePath(QStringLiteral("f%1.txt").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write(needle.toUtf8() + '\n');
            f.close();
        }

        GrepTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", dir.path()},
            {"pattern", needle},
            {"max_results", 2}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["count"].toInt(), 2);
        QCOMPARE(result["results"].toArray().size(), 2);
        QVERIFY(result["truncated"].toBool() == true);
        QCOMPARE(result["limit"].toInt(), 2);
        QVERIFY(!result["message"].toString().isEmpty());
    }
};

QTEST_MAIN(TestGrepTool)
#include "test_grep_tool.moc"