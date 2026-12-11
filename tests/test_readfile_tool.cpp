#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include "../src/tools/readfiletool.h"

class TestReadFileTool : public QObject
{
    Q_OBJECT

private:
    // Write @p lines as a newline-terminated file and return its path.
    static QString writeLines(const QTemporaryDir &dir, const QStringList &lines)
    {
        const QString path = dir.filePath(QStringLiteral("sample.txt"));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return QString();
        }
        file.write(lines.join(QLatin1Char('\n')).toUtf8());
        file.write("\n");
        file.close();
        return path;
    }

    // Five numbered lines: "line1" .. "line5".
    static QStringList numberedLines()
    {
        QStringList lines;
        for (int i = 1; i <= 5; ++i) {
            lines << QStringLiteral("line%1").arg(i);
        }
        return lines;
    }

private slots:

    void testReadFileToolName()
    {
        ReadFileTool tool;
        QVERIFY(tool.name() == "read_file");
    }

    void testReadFileToolDescription()
    {
        ReadFileTool tool;
        QVERIFY(!tool.description().isEmpty());
    }

    void testReadFileToolParameters()
    {
        ReadFileTool tool;
        QJsonObject schema = tool.parametersSchema();
        QVERIFY(schema.contains("properties"));
        const QJsonObject props = schema["properties"].toObject();
        QVERIFY(props.contains("path"));
        QVERIFY(props.contains("start_line"));
        QVERIFY(props.contains("end_line"));
    }

    void testReadFileToolDoesNotRequirePermission()
    {
        // Reading a sandboxed file is inert; prompting per file only causes
        // click-through fatigue on the questions that do matter.
        ReadFileTool tool;
        QVERIFY(tool.requiresPermission() == false);
    }

    void testReadFileToolExecuteEmptyPath()
    {
        ReadFileTool tool;
        QJsonObject args{{"path", ""}};
        QJsonObject result = tool.execute(args);
        QVERIFY(result["success"] == false);
    }

    void testReadFileToolExecuteNotExists()
    {
        ReadFileTool tool;
        QJsonObject args{{"path", "/nonexistent/file.txt"}};
        QJsonObject result = tool.execute(args);
        QVERIFY(result["success"] == false);
    }

    // No range given: whole file, unnumbered content, as before the change.
    void testWholeFileReadIsUnnumbered()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{{"path", path}});

        QVERIFY(result["success"] == true);
        QCOMPARE(result["content"].toString(), QStringLiteral("line1\nline2\nline3\nline4\nline5"));
        QCOMPARE(result["lines"].toInt(), 5);
        QCOMPARE(result["total_lines"].toInt(), 5);
        QVERIFY(result["truncated"].toBool() == false);
        QVERIFY(!result.contains("message"));
    }

    // Trailing newline must not be counted as an extra empty line.
    void testTrailingNewlineDoesNotInflateLineCount()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, QStringList{QStringLiteral("only")});
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{{"path", path}});

        QVERIFY(result["success"] == true);
        QCOMPARE(result["total_lines"].toInt(), 1);
        QCOMPARE(result["lines"].toInt(), 1);
    }

    // A requested range is numbered, so the output can feed edit_file directly.
    void testRangeReadIsNumbered()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 2}, {"end_line", 4}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["content"].toString(),
                 QStringLiteral("2: line2\n3: line3\n4: line4"));
        QCOMPARE(result["lines"].toInt(), 3);
        QCOMPARE(result["start_line"].toInt(), 2);
        QCOMPARE(result["end_line"].toInt(), 4);
        QCOMPARE(result["total_lines"].toInt(), 5);
        QVERIFY(result["truncated"].toBool() == false);
    }

    // start_line alone reads from there to the end of the file.
    void testStartLineOnlyReadsToEnd()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 4}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["content"].toString(), QStringLiteral("4: line4\n5: line5"));
        QCOMPARE(result["truncated"].toBool(), false);
    }

    // Numbers sent as JSON strings are accepted; "abc" is a hard error rather
    // than a silent whole-file read.
    void testLineArgsAcceptNumericStrings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", "2"}, {"end_line", "3"}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["content"].toString(), QStringLiteral("2: line2\n3: line3"));
    }

    void testNonNumericLineArgIsRejected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", "abc"}
        });

        QVERIFY(result["success"] == false);
        QVERIFY(result.contains("error"));
    }

    void testInvertedRangeIsRejected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 4}, {"end_line", 2}
        });

        QVERIFY(result["success"] == false);
        QVERIFY(result.contains("error"));
    }

    void testZeroStartLineIsRejected()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 0}
        });

        QVERIFY(result["success"] == false);
        QVERIFY(result.contains("error"));
    }

    // Out-of-bounds start must report the real line count so the model can
    // correct itself instead of guessing.
    void testStartLineBeyondEofReportsTotal()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 99}
        });

        QVERIFY(result["success"] == false);
        QVERIFY(result.contains("error"));
        QCOMPARE(result["total_lines"].toInt(), 5);
    }

    // end_line past EOF is not an error: it is clamped and reports no truncation.
    void testEndLineBeyondEofIsClamped()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeLines(dir, numberedLines());
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 3}, {"end_line", 500}
        });

        QVERIFY(result["success"] == true);
        QCOMPARE(result["end_line"].toInt(), 5);
        QCOMPARE(result["content"].toString(), QStringLiteral("3: line3\n4: line4\n5: line5"));
        QVERIFY(result["truncated"].toBool() == false);
    }

    // A file longer than the per-call cap is cut off with an actionable hint.
    void testLongFileIsTruncatedWithHint()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        QStringList lines;
        for (int i = 1; i <= 2100; ++i) {
            lines << QStringLiteral("row%1").arg(i);
        }
        const QString path = writeLines(dir, lines);
        QVERIFY(!path.isEmpty());

        ReadFileTool tool;
        const QJsonObject result = tool.execute(QJsonObject{{"path", path}});

        QVERIFY(result["success"] == true);
        QCOMPARE(result["lines"].toInt(), 2000);
        QCOMPARE(result["total_lines"].toInt(), 2100);
        QVERIFY(result["truncated"].toBool() == true);
        QVERIFY(result["message"].toString().contains(QStringLiteral("2001")));

        // The follow-up call named by the hint returns the remainder and is
        // itself complete, so truncated flips back to false.
        const QJsonObject rest = tool.execute(QJsonObject{
            {"path", path}, {"start_line", 2001}
        });
        QVERIFY(rest["success"] == true);
        QCOMPARE(rest["lines"].toInt(), 100);
        QCOMPARE(rest["truncated"].toBool(), false);
    }
};

QTEST_MAIN(TestReadFileTool)
#include "test_readfile_tool.moc"
