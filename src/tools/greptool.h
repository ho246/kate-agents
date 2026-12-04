#ifndef GREPTOOL_H
#define GREPTOOL_H

#include "../toolregistry.h"
#include <KLocalizedString>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringConverter>
#include <QTextStream>

class GrepTool : public AgentTool
{
    Q_OBJECT

public:
    explicit GrepTool(QObject *parent = nullptr) : AgentTool(parent) {}

    QString name() const override { return "grep"; }
        QString description() const override {
        return QStringLiteral("Search text in files. Returns file path, line number, and the "
                    "matching line for every hit. Use this instead of shell grep. "
                    "Pass a specific path/file when you know it; omit 'include' "
                    "unless you need to filter by extension.");
    }


    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;
        
        QJsonObject patternProp;
        patternProp["type"] = "string";
        patternProp["description"] = i18n("Regex pattern to search for");
        properties["pattern"] = patternProp;
        
        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Directory to search in (default: .)");
        properties["path"] = pathProp;
        
        QJsonObject includeProp;
        includeProp["type"] = "string";
        includeProp["description"] = i18n("Glob pattern for file inclusion");
        properties["include"] = includeProp;
        
        QJsonObject maxResultsProp;
        maxResultsProp["type"] = "integer";
        maxResultsProp["description"] = i18n("Maximum number of results");
        maxResultsProp["default"] = 50;
        properties["max_results"] = maxResultsProp;
        
        schema["properties"] = properties;
        schema["required"] = QJsonArray{"pattern"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        static constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024; // 2 MiB
        static constexpr int kMaxLineChars = 4096;

        const QString pattern = args["pattern"].toString();
        const QString rawPath = args["path"].toString().trimmed();
        const QString searchPath = rawPath.isEmpty() ? QString(".") : rawPath;
        const QString rawInclude = args["include"].toString().trimmed();
        const QString include = rawInclude.isEmpty() ? QString("*") : rawInclude;
        const int maxResults = qBound(1, args["max_results"].toInt(50), 500);

        if (pattern.isEmpty() || pattern.size() > 512) {
            return QJsonObject{
                {"error", i18n("Invalid or overly long regex pattern")},
                {"success", false}
            };
        }

        const QRegularExpression regex(pattern);
        if (!regex.isValid()) {
            return QJsonObject{
                {"error", i18n("Invalid regex pattern: %1", regex.errorString())},
                {"success", false}
            };
        }

        const QFileInfo rootInfo(searchPath);
        // A single file is a legitimate search target: the description tells the
        // model to "pass a specific path/file when you know it". Only reject
        // paths that do not exist or that are neither file nor directory.
        const bool singleFile = rootInfo.isFile();
        if (!rootInfo.exists()) {
            return QJsonObject{
                {"error", i18n("Path does not exist: %1", searchPath)},
                {"success", false}
            };
        }
        if (!singleFile && !rootInfo.isDir()) {
            return QJsonObject{
                {"error", i18n("Path is neither a file nor a directory: %1", searchPath)},
                {"success", false}
            };
        }

        // relativeFilePath() needs the containing directory when we are given a file.
        const QDir rootDir(singleFile ? rootInfo.absolutePath() : rootInfo.absoluteFilePath());        QJsonArray results;
        int count = 0;

        const QStringList excludeDirs = {
            ".git", ".hg", ".svn", ".venv", "venv", "node_modules", "dist", "build", "bin", "__pycache__"
        };

        // Collect candidates first so the scan loop below stays unchanged: one
        // file when a file was given, otherwise the recursive directory walk.
        QStringList candidates;
        if (singleFile) {
            candidates << rootInfo.absoluteFilePath();
        } else {
            QDirIterator it(rootDir.absolutePath(),
                            QStringList() << include,
                            QDir::Files | QDir::Readable,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                candidates << it.next();
            }
        }
        // Set when a match is found beyond maxResults, i.e. the result set below
        // is definitely incomplete. Scanning one match past the cap (rather
        // than assuming "count == maxResults means truncated") means an exactly
        // full result set reports truncated=false, which callers can trust.
        bool truncated = false;

        for (const QString &candidatePath : candidates) {
            const QFileInfo fileInfo(candidatePath);
            if (fileInfo.size() > kMaxFileBytes) {
                continue;
            }

            // Skip backup snapshots written by the edit/apply_diff tools.
            if (isBackupFileName(fileInfo.fileName())) {
                continue;
            }

            const QString absolutePath = fileInfo.absoluteFilePath();
            const QString relPath = rootDir.relativeFilePath(absolutePath);
            bool skipFile = false;
            const QStringList parts = relPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
            // Check parent directory segments within searchPath (exclude the filename itself)
            for (int i = 0; i < parts.size() - 1; ++i) {
                if (excludeDirs.contains(parts.at(i))) {
                    skipFile = true;
                    break;
                }
            }
            if (skipFile) {
                continue;
            }

            QFile file(absolutePath);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }

            QTextStream in(&file);
            in.setEncoding(QStringConverter::Utf8);
            int lineNum = 0;
            while (!in.atEnd()) {
                lineNum++;
                QString line = in.readLine(kMaxLineChars);
                if (line.contains(QChar::Null)) {
                    break; // Skip binary-like files
                }
                const QRegularExpressionMatch match = regex.match(line);
                if (!match.hasMatch()) {
                    continue;
                }
                if (count >= maxResults) {
                    // Found one more hit than we were allowed to return.
                    truncated = true;
                    break;
                }
                results.append(QJsonObject{
                    {"file", absolutePath},
                    {"line", lineNum},
                    {"content", line},
                    {"match", match.captured(0)}
                });
                count++;
            }
            file.close();

            if (truncated) {
                break;
            }
        }

        QJsonObject result{
            {"success", true},
            {"results", results},
            {"count", count},
            {"truncated", truncated}
        };
        if (truncated) {
            result["limit"] = maxResults;
            result["message"] = i18n(
                "Showing the first %1 matches; more matches exist. "
                "Narrow the pattern, pass a more specific path, or raise max_results.",
                maxResults);
        }
        return result;
    }

    // Read-only: this tool matches text in files but never writes or executes
    // anything. Like DiagnosticsTool it therefore does not prompt; every
    // invocation is still recorded by the AuditLogger.
    bool requiresPermission() const override { return false; }

private:
    /**
     * Detect backup snapshots written by EditFileTool / ApplyDiffTool, which
     * save a sibling copy named "<original>.bak.<timestamp>" before writing.
     * Those are stale duplicates of files that are already in the tree, so
     * searching them returns the same match twice under a misleading path and
     * consumes the max_results budget. Bare "*.bak" files are skipped too.
     */
    static bool isBackupFileName(const QString &fileName)
    {
        static const QRegularExpression backupRe(
            QStringLiteral("\\.bak(?:\\..*)?$"));
        return backupRe.match(fileName).hasMatch();
    }
};

#endif
