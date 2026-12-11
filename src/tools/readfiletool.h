#ifndef READFILETOOL_H
#define READFILETOOL_H

#include "../toolregistry.h"
#include <KLocalizedString>
#include <QFile>
#include <QFileInfo>
#include <QJsonValue>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>

class ReadFileTool : public AgentTool
{
    Q_OBJECT

private:
    // Whole file is read in one call only while it stays below this size.
    static constexpr qint64 kMaxFileBytes = 5 * 1024 * 1024; // 5 MiB
    // Hard cap on the number of lines returned by a single call. A model that
    // needs more asks for the next window instead of blowing up the context.
    static constexpr int kMaxDefaultLines = 2000;
    // Minified / generated files can be a single enormous line. Clipping keeps
    // one call from consuming the whole context window.
    static constexpr int kMaxLineChars = 8192;

    struct LineArg
    {
        bool present = false;
        bool valid = true;
        int value = 0;
    };

    /**
     * Read an optional line argument. Models frequently send numbers as JSON
     * strings ("start_line": "42"), so both forms are accepted. A present but
     * unparseable value is reported as invalid rather than silently ignored -
     * silently reading the whole file would be the most expensive outcome.
     */
    static LineArg parseLineArg(const QJsonObject &args, const QString &key)
    {
        LineArg arg;
        if (!args.contains(key)) {
            return arg;
        }
        const QJsonValue value = args[key];
        if (value.isNull() || value.isUndefined()) {
            return arg;
        }
        if (value.isString() && value.toString().trimmed().isEmpty()) {
            return arg;
        }
        bool ok = false;
        const int parsed = value.toVariant().toInt(&ok);
        arg.present = true;
        arg.valid = ok;
        arg.value = parsed;
        return arg;
    }

public:
    explicit ReadFileTool(QObject *parent = nullptr) : AgentTool(parent) {}

    QString name() const override { return "read_file"; }

    QString description() const override {
        return QStringLiteral(
            "Read a file, or a specific line range of it. Use this instead of shell "
            "sed -n, head, tail, cat or nl. Pass start_line/end_line (1-based, "
            "inclusive) to read a range; the lines are returned prefixed with their "
            "line numbers so the result can be used directly in an edit. Omit both to "
            "read from the beginning. A single call returns at most %1 lines: when "
            "more remain, 'truncated' is true and 'message' names the line to "
            "continue from.")
            .arg(kMaxDefaultLines);
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;

        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Path of the file to read");
        properties["path"] = pathProp;

        QJsonObject startProp;
        startProp["type"] = "integer";
        startProp["description"] =
            i18n("First line to return (1-based, inclusive). Omit to start at line 1");
        properties["start_line"] = startProp;

        QJsonObject endProp;
        endProp["type"] = "integer";
        endProp["description"] =
            i18n("Last line to return (1-based, inclusive). Omit to read to the end of "
                 "the file, up to a cap of %1 lines per call", kMaxDefaultLines);
        properties["end_line"] = endProp;

        schema["properties"] = properties;
        schema["required"] = QJsonArray{"path"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        const QString path = args["path"].toString().trimmed();
        if (path.isEmpty()) {
            return QJsonObject{
                {"error", i18n("File path cannot be empty")},
                {"success", false}
            };
        }

        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            return QJsonObject{
                {"error", i18n("File does not exist or is not a regular file: %1", path)},
                {"success", false}
            };
        }

        if (info.size() > kMaxFileBytes) {
            return QJsonObject{
                {"error", i18n("File exceeds maximum allowed size (%1 bytes): %2", kMaxFileBytes, path)},
                {"success", false}
            };
        }

        const LineArg start = parseLineArg(args, QStringLiteral("start_line"));
        const LineArg end = parseLineArg(args, QStringLiteral("end_line"));

        if ((start.present && !start.valid) || (end.present && !end.valid)) {
            return QJsonObject{
                {"error", i18n("start_line and end_line must be integers")},
                {"success", false}
            };
        }

        // A range is only numbered when the caller asked for one, so whole-file
        // reads keep returning the raw contents they always did.
        const bool ranged = start.present || end.present;
        const int requestedStart = start.present ? start.value : 1;

        if (requestedStart < 1) {
            return QJsonObject{
                {"error", i18n("start_line must be 1 or greater (got %1)", requestedStart)},
                {"success", false}
            };
        }
        if (end.present && end.value < 1) {
            return QJsonObject{
                {"error", i18n("end_line must be 1 or greater (got %1)", end.value)},
                {"success", false}
            };
        }
        if (start.present && end.present && end.value < start.value) {
            return QJsonObject{
                {"error", i18n("end_line (%1) must not be smaller than start_line (%2)",
                               end.value, start.value)},
                {"success", false}
            };
        }

        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return QJsonObject{
                {"error", i18n("Cannot read file: ") + path},
                {"success", false}
            };
        }

        // An explicit end_line is honoured as given (and clamped at EOF below).
        // Otherwise the window is capped, whether or not start_line was passed,
        // so a whole-file read cannot exceed kMaxDefaultLines either.
        const int windowEnd = end.present ? end.value
                                          : requestedStart + kMaxDefaultLines - 1;

        QTextStream in(&file);
        in.setEncoding(QStringConverter::Utf8);

        QStringList collected;
        int lineNum = 0;
        int lastReturned = 0;
        bool clippedLine = false;

        // The whole file is streamed even past the window: the tail still has to
        // be counted to report an accurate total_lines and a correct truncated
        // flag. Only the window's lines are retained in memory.
        while (!in.atEnd()) {
            QString line = in.readLine();
            ++lineNum;
            if (lineNum < requestedStart || lineNum > windowEnd) {
                continue;
            }
            if (line.size() > kMaxLineChars) {
                line.truncate(kMaxLineChars);
                clippedLine = true;
            }
            collected << line;
            lastReturned = lineNum;
        }
        file.close();

        const int totalLines = lineNum;

        if (totalLines > 0 && requestedStart > totalLines) {
            return QJsonObject{
                {"error", i18n("%1 has only %2 lines, but start_line was %3",
                               path, totalLines, requestedStart)},
                {"success", false},
                {"total_lines", totalLines}
            };
        }

        QString content;
        if (ranged) {
            QStringList numbered;
            numbered.reserve(collected.size());
            int number = requestedStart;
            for (const QString &line : collected) {
                numbered << QString::number(number) + QStringLiteral(": ") + line;
                ++number;
            }
            content = numbered.join(QLatin1Char('\n'));
        } else {
            content = collected.join(QLatin1Char('\n'));
        }

        // Truncated means "the cap cut the result short", never "the result
        // happens to be exactly full". An explicit end_line is always honoured,
        // so only an implicit window can truncate; a range that simply stops
        // mid-file is not truncated either.
        const bool truncated = !end.present && lastReturned < totalLines;

        QJsonObject result{
            {"success", true},
            {"content", content},
            {"path", path},
            {"lines", collected.size()},
            {"total_lines", totalLines},
            {"start_line", collected.isEmpty() ? 0 : requestedStart},
            {"end_line", lastReturned},
            {"truncated", truncated}
        };

        QStringList notes;
        if (truncated) {
            result["limit"] = kMaxDefaultLines;
            notes << i18n("Showing lines %1-%2 of %3. Read the next range with start_line: %4.")
                         .arg(requestedStart)
                         .arg(lastReturned)
                         .arg(totalLines)
                         .arg(lastReturned + 1);
        }
        if (clippedLine) {
            result["lines_clipped"] = true;
            notes << i18n("Lines longer than %1 characters were shortened.", kMaxLineChars);
        }
        if (!notes.isEmpty()) {
            result["message"] = notes.join(QLatin1Char(' '));
        }

        return result;
    }

    // Read-only: reading a file inside the sandbox changes nothing, so asking
    // the user once per file only trains them to click through dialogs. Matches
    // GrepTool, which has always been permission-free.
    bool requiresPermission() const override { return false; }
};

#endif
