#ifndef FINDPATHTOOL_H
#define FINDPATHTOOL_H

#include "../toolregistry.h"
#include "../projectsandbox.h"
#include <KLocalizedString>
#include <QProcess>
#include <QJsonArray>
#include <QDir>
#include <QFileInfo>

class FindPathTool : public AgentTool
{
    Q_OBJECT

    ProjectSandbox *m_sandbox = nullptr;

public:
    explicit FindPathTool(QObject *parent = nullptr, ProjectSandbox *sandbox = nullptr) : AgentTool(parent), m_sandbox(sandbox) {}

    QString name() const override { return "find_path"; }
    QString description() const override {
        return QStringLiteral("Find files or directories by name using a glob pattern "
                              "(e.g. *.cpp). Searches recursively from the project root, "
                              "or from 'path' when given. Returns absolute paths; check "
                              "'truncated' before assuming the list is complete.");
     }



    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        
        QJsonObject properties;
        
        QJsonObject patternProp;
        patternProp["type"] = "string";
        patternProp["description"] = i18n("Pattern to search for (glob-style, e.g., *.txt)");
        properties["pattern"] = patternProp;

        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Directory to search in, relative to the project "
                                       "root (default: project root). Must stay inside "
                                       "the project.");
        properties["path"] = pathProp;

        QJsonObject maxDepthProp;
        maxDepthProp["type"] = "integer";
        maxDepthProp["description"] = i18n("Maximum directory depth to descend (default 5, max 20)");
        maxDepthProp["default"] = 5;
        properties["max_depth"] = maxDepthProp;

        QJsonObject typeProp;
        typeProp["type"] = "string";
        typeProp["description"] = i18n("Type to search for: 'file' or 'directory'");
        typeProp["default"] = "file";
        properties["type"] = typeProp;
        
        QJsonObject maxResultsProp;
        maxResultsProp["type"] = "integer";
        maxResultsProp["description"] = i18n("Maximum number of results to return");
        maxResultsProp["default"] = 50;
        properties["max_results"] = maxResultsProp;
        
        schema["properties"] = properties;
        schema["required"] = QJsonArray{"pattern"};
        
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        const QString pattern = args["pattern"].toString().trimmed();
        const QString type = args["type"].toString("file");
        const QString requestedPath = args["path"].toString().trimmed();
        const int maxResults = qBound(1, args["max_results"].toInt(50), 500);
        const int maxDepth = qBound(1, args["max_depth"].toInt(5), 20);
        
        if (pattern.isEmpty() || pattern.startsWith(QLatin1Char('-'))) {
            return QJsonObject{
                {"error", i18n("Invalid search pattern")},
                {"success", false}
            };
        }

        if (type != "file" && type != "directory") {
            return QJsonObject{
                {"error", i18n("Invalid type '%1': must be 'file' or 'directory'", type)},
                {"success", false}
            };
        }

        if (!m_sandbox) {
            return QJsonObject{
                {"error", i18n("find_path is not configured with a project sandbox")},
                {"success", false}
            };
        }

        // Anchor the search to the project root instead of the Kate process CWD,
        // and refuse anything that resolves outside it.
        const QString rootRequest = requestedPath.isEmpty() ? QStringLiteral(".") : requestedPath;
        QString searchDir;
        if (!m_sandbox->resolveExistingPath(rootRequest, &searchDir)) {
            return QJsonObject{
                {"error", i18n("Search path is outside the project directory or does not exist: %1", rootRequest)},
                {"success", false}
            };
        }
        if (!QFileInfo(searchDir).isDir()) {
            return QJsonObject{
                {"error", i18n("Search path is not a directory: %1", rootRequest)},
                {"success", false}
            };
        }


        const QStringList findArgs{
            ".",
            "-maxdepth", QString::number(maxDepth),
            "-type", (type == "directory" ? "d" : "f"),
            "-name", pattern
        };
        
        QProcess process;
        process.setProgram("find");
        process.setArguments(findArgs);
        process.setWorkingDirectory(searchDir);
        process.setProcessChannelMode(QProcess::SeparateChannels);
        
        process.start();
        if (!process.waitForStarted(2000)) {
            return QJsonObject{
                {"error", i18n("Failed to start find command: %1", process.errorString())},
                {"success", false}
            };
        }

        if (!process.waitForFinished(15000)) {
            process.kill();
            process.waitForFinished(1000);
            return QJsonObject{
                {"error", i18n("Find command timed out")},
                {"success", false}
            };
        }

        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
            const QString errText = QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
            return QJsonObject{
                {"error", i18n("Find command failed: %1", errText.isEmpty() ? process.errorString() : errText)},
                {"success", false}
            };
        }
        
        const QString output = QString::fromLocal8Bit(process.readAllStandardOutput());
        const QStringList lines = output.split('\n', Qt::SkipEmptyParts);
        
        // Keep reading one past the cap so an exactly-full result set is
        // reported as complete rather than indistinguishable from a truncated
        // one (same contract as GrepTool).
        QJsonArray results;
        bool truncated = false;
        for (const QString &line : lines) {
            const QString trimmed = line.trimmed();
            if (trimmed.isEmpty()) {
                continue;
            }
            if (results.size() >= maxResults) {
                truncated = true;
                break;
            }
            // find(1) prints paths relative to its start point; make them
            // absolute so they match what grep and read_file return.
            results.append(QDir(searchDir).absoluteFilePath(trimmed));
        }

        QJsonObject out{
            {"success", true},
            {"results", results},
            {"count", results.size()},
            {"pattern", pattern},
            {"type", type},
            {"search_path", searchDir},
            {"truncated", truncated}
        };
        if (truncated) {
            out["limit"] = maxResults;
            out["message"] = i18n("Showing the first %1 matches; more exist. Narrow the "
                                  "pattern, pass a more specific path, or raise max_results.",
                                  maxResults);
        }
        return out;
    }

    // Read-only glob search, confined to the project root by ProjectSandbox.
    // It does shell out to find(1), but with a fixed, non-user-controlled
    // argument vector - there is nothing for the user to approve that the
    // sandbox has not already enforced. Matches GrepTool.
    bool requiresPermission() const override { return false; }
};

#endif
