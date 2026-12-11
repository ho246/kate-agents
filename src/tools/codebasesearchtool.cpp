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

/**
 * Returned whenever the index is not yet usable. Deliberately carries no
 * "count" or "results" key: reporting count=0 here is what made the agent
 * conclude that a symbol did not exist while the index was still being built.
 */
static QJsonObject makeIndexingNotice(const CodebaseIndexer *indexer)
{
    QJsonObject result;
    result[QStringLiteral("message")] =
        i18n("Codebase index is still being built. Please try again in a moment. "
             "Do not conclude that the symbol does not exist.");
    result[QStringLiteral("indexing")] = true;
    if (indexer) {
        result[QStringLiteral("indexedFiles")] = indexer->fileCount();
    }
    return makeSuccess(result);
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

    // An in-flight index cannot answer a query: the symbol tables are only
    // published under m_mutex at the very end of the background run. Falling
    // through here would search an empty index and report count=0, which reads
    // as "no such symbol" rather than "not ready yet" - so short-circuit while
    // indexing too, not only on the first, cold call.
    if (m_indexer->isIndexing()) {
        return makeIndexingNotice(m_indexer);
    }

    // "Not ready" is a *scan completed* question, not a "how many symbols did
    // we find" question. Keying off symbolCount()==0 meant a project with no
    // parsable symbols (docs, configs, or simply a parser that found nothing)
    // kicked off a brand new full scan on every single call and never answered.
    // A loaded cache alone also is not enough: it can be days old while the
    // working tree changed, so a rescan is needed whenever the on-disk files no
    // longer match what the cache recorded.
    if (!m_indexer->hasUsableIndex() || m_indexer->needsRescan()) {
        // startIndexing() flips m_isIndexing via compare_exchange_strong before
        // it returns, so the branch above catches any concurrent retry.
        m_indexer->startIndexing();
        return makeIndexingNotice(m_indexer);
    }

    QVector<CodeSnippet> results;

    if (searchType == QLatin1String("symbol")) {
        // Ranking happens inside the indexer, so the limit must be applied
        // there: truncating an unranked list is what hid the real match.
        results = m_indexer->searchSymbols(query, limit);
    } else if (searchType == QLatin1String("content")) {
        results = m_indexer->searchContent(query, limit);
    } else if (searchType == QLatin1String("file")) {
        const QVector<QString> files = m_indexer->listFiles();
        for (const QString &file : files) {
            if (file.contains(query, Qt::CaseInsensitive)) {
                CodeSnippet snippet;
                snippet.filePath = file;
                snippet.lineNumber = 0;
                snippet.symbolType = QStringLiteral("file");
                results.append(snippet);
                if (results.size() >= limit) {
                    break;
                }
            }
        }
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
    result[QStringLiteral("indexedFiles")] = m_indexer->fileCount();
    result[QStringLiteral("indexedSymbols")] = m_indexer->symbolCount();

    if (results.isEmpty()) {
        // A zero-result answer is only trustworthy if the index could have
        // contained the thing at all; say so explicitly instead of leaving the
        // model to infer that the symbol is absent from the project.
        result[QStringLiteral("message")] = (searchType == QLatin1String("symbol"))
            ? i18n("No symbol matched \"%1\". The index only records declaration "
                   "lines, so try searchType=content for usages, strings and comments.", query)
            : i18n("No match for \"%1\" in %2 indexed files.", query, m_indexer->fileCount());
        result[QStringLiteral("truncated")] = false;
    } else {
        result[QStringLiteral("truncated")] = results.size() >= limit;
    }

    return makeSuccess(result);
}

// Read-only lookup over the existing index: it cannot touch the filesystem or
// reach the network beyond re-reading indexed sources.
bool CodebaseSearchTool::requiresPermission() const { return false; }
