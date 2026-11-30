#include "codebasesearchtool.h"
#include <QJsonArray>
#include <QtGlobal>
#include <KLocalizedString>

CodebaseSearchTool::CodebaseSearchTool(CodebaseIndexer *indexer, QObject *parent)
    : AgentTool(parent), m_indexer(indexer)
{
}

QString CodebaseSearchTool::name() const
{
    return QStringLiteral("codebase_search");
}

QString CodebaseSearchTool::description() const
{
    return i18n(
        "Search the codebase for symbols, functions, classes, or content. "
        "Use this to understand the project structure, find specific functions, "
        "or discover how certain patterns are implemented. "
        "Returns matching symbols with file paths and line numbers."
    );
}

QJsonObject CodebaseSearchTool::parametersSchema() const
{
    QJsonObject queryObj;
    queryObj["type"] = "string";
    queryObj["description"] = "Search query (symbol name or content to find)";
    
    QJsonArray enumValues;
    enumValues.append("symbol");
    enumValues.append("content");
    enumValues.append("file");
    
    QJsonObject searchTypeObj;
    searchTypeObj["type"] = "string";
    searchTypeObj["enum"] = enumValues;
    searchTypeObj["description"] = "Type of search: symbol (function/class names), content (text in code), or file (list files)";
    searchTypeObj["default"] = "symbol";
    
    QJsonObject limitObj;
    limitObj["type"] = "integer";
    limitObj["description"] = "Maximum number of results to return";
    limitObj["default"] = 20;
    
    QJsonObject properties;
    properties["query"] = queryObj;
    properties["searchType"] = searchTypeObj;
    properties["limit"] = limitObj;
    
    QJsonObject schema;
    schema["type"] = "object";
    schema["properties"] = properties;
    QJsonArray requiredFields;
    requiredFields.append("query");
    schema["required"] = requiredFields;
    
    return schema;
}

static QJsonObject makeError(const QString &error)
{
    QJsonObject obj;
    obj["success"] = false;
    obj["error"] = error;
    return obj;
}

static QJsonObject makeSuccess(const QJsonObject &data)
{
    QJsonObject obj = data;
    obj["success"] = true;
    return obj;
}

QJsonObject CodebaseSearchTool::execute(const QJsonObject &args)
{
    if (!m_indexer) {
        return makeError(i18n("Codebase indexer not available"));
    }
    
    const QString query = args[QStringLiteral("query")].toString().trimmed();
    const QString searchType = args[QStringLiteral("searchType")].toString(QStringLiteral("symbol"));
    const int limit = qBound(1, args[QStringLiteral("limit")].toInt(20), 200);

    if (query.isEmpty()) {
        return makeError(i18n("Search query is required"));
    }

    if (searchType != QLatin1String("symbol")
        && searchType != QLatin1String("content")
        && searchType != QLatin1String("file")) {
        return makeError(i18n("Invalid searchType: %1", searchType));
    }

    if (!m_indexer->isIndexing() && m_indexer->symbolCount() == 0) {
        m_indexer->startIndexing();
        QJsonObject result;
        result[QStringLiteral("message")] = i18n("Starting codebase indexing. Please try again in a moment.");
        result[QStringLiteral("indexing")] = true;
        return makeSuccess(result);
    }

    QVector<CodeSnippet> results;

    if (searchType == QLatin1String("symbol")) {
        results = m_indexer->searchSymbols(query);
    } else if (searchType == QLatin1String("content")) {
        results = m_indexer->searchContent(query);
    } else if (searchType == QLatin1String("file")) {
        const QVector<QString> files = m_indexer->listFiles();
        for (const QString &file : files) {
            if (file.contains(query, Qt::CaseInsensitive)) {
                CodeSnippet snippet;
                snippet.filePath = file;
                snippet.lineNumber = 0;
                results.append(snippet);
            }
        }
    }

    if (results.size() > limit) {
        results.resize(limit);
    }

    QJsonArray jsonResults;
    for (const CodeSnippet &snippet : results) {
        QJsonObject obj;
        obj[QStringLiteral("filePath")] = snippet.filePath;
        obj[QStringLiteral("lineNumber")] = snippet.lineNumber;
        obj[QStringLiteral("content")] = snippet.content;
        obj[QStringLiteral("symbolName")] = snippet.symbolName;
        obj[QStringLiteral("symbolType")] = snippet.symbolType;
        jsonResults.append(obj);
    }

    QJsonObject result;
    result[QStringLiteral("query")] = query;
    result[QStringLiteral("searchType")] = searchType;
    result[QStringLiteral("count")] = results.size();
    result[QStringLiteral("results")] = jsonResults;
    return makeSuccess(result);
}

bool CodebaseSearchTool::requiresPermission() const {return true;}
