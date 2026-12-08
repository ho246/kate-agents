#include "literaturesearchtool.h"
#include "literaturetoolutils.h"

#include "../literaturestore.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>

using namespace LiteratureToolUtils;

namespace {

// Per-hit snippet budget. The store already trims to context_chars, but a
// pathological item (a whole table in one "text") would still blow up the
// result, so the tool enforces its own ceiling as well.
constexpr int kMaxSnippetChars = 1200;

// Hard ceiling on the whole response. A model that asks for 50 hits with long
// snippets can otherwise consume a large part of the context window in a single
// call, and the iteration budget cannot help with that.
constexpr int kMaxTotalChars = 24000;

QString clampSnippet(const QString &snippet)
{
    if (snippet.size() <= kMaxSnippetChars) {
        return snippet;
    }
    return snippet.left(kMaxSnippetChars) + QStringLiteral("\u2026");
}

} // namespace

LiteratureSearchTool::LiteratureSearchTool(const LiteratureScope *scope, QObject *parent)
    : AgentTool(parent)
    , m_scope(scope)
{
}

QString LiteratureSearchTool::name() const
{
    return QStringLiteral("literature_search");
}

QString LiteratureSearchTool::description() const
{
    return i18n(
        "Full-text search over the papers the user uploaded to the literature library. "
        "Returns matching passages with the paper, page, label and the ids needed to "
        "cite them (doc_id, item_id). Use it to find where a topic, method or claim is "
        "discussed before reading further; use literature_equation when you are looking "
        "for a specific numbered formula. By default only the papers selected for this "
        "conversation are searched, so a result can never come from a paper the user "
        "did not pick unless you pass scope=\"library\".");
}

QJsonObject LiteratureSearchTool::parametersSchema() const
{
    QJsonObject query;
    query[QStringLiteral("type")] = QStringLiteral("string");
    query[QStringLiteral("description")] =
        i18n("Search terms. Plain words, not a query language: every term must occur "
             "in the passage. Punctuation and quotes are stripped automatically.");

    QJsonObject docId;
    docId[QStringLiteral("type")] = QStringLiteral("integer");
    docId[QStringLiteral("description")] =
        i18n("Restrict the search to one paper, using the doc_id shown in the selected "
             "literature list or returned by an earlier search.");

    QJsonObject limit;
    limit[QStringLiteral("type")] = QStringLiteral("integer");
    limit[QStringLiteral("default")] = 10;
    limit[QStringLiteral("description")] =
        i18n("Maximum number of passages to return (1-30).");

    QJsonObject contextChars;
    contextChars[QStringLiteral("type")] = QStringLiteral("integer");
    contextChars[QStringLiteral("default")] = 240;
    contextChars[QStringLiteral("description")] =
        i18n("Approximate characters of surrounding text per snippet (64-1200). "
             "Raise it when the default window cuts a sentence off.");

    QJsonObject properties;
    properties[QStringLiteral("query")] = query;
    properties[QStringLiteral("doc_id")] = docId;
    properties[QStringLiteral("limit")] = limit;
    properties[QStringLiteral("context_chars")] = contextChars;
    properties[QStringLiteral("scope")] = scopeParameterSchema();

    QJsonArray required;
    required.append(QStringLiteral("query"));

    QJsonObject schema;
    schema[QStringLiteral("type")] = QStringLiteral("object");
    schema[QStringLiteral("properties")] = properties;
    schema[QStringLiteral("required")] = required;
    return schema;
}

QJsonObject LiteratureSearchTool::formatHit(const LiteratureSearchHit &hit)
{
    QJsonObject object = documentRef(hit.docId, hit.docTitle);
    object[QStringLiteral("item_id")] = hit.itemId;
    if (hit.page > 0) {
        object[QStringLiteral("page")] = hit.page;
    }
    if (!hit.label.isEmpty()) {
        object[QStringLiteral("label")] = hit.label;
    }
    // The bounding box lets the UI (or a future "open this passage" action) jump
    // to the exact place on the page instead of only to the page.
    if (hit.bboxRight > hit.bboxLeft && hit.bboxBottom > hit.bboxTop) {
        object[QStringLiteral("bbox")] = QJsonArray{hit.bboxLeft, hit.bboxTop,
                                                    hit.bboxRight, hit.bboxBottom};
    }
    object[QStringLiteral("snippet")] = clampSnippet(hit.snippet);
    return object;
}

QJsonObject LiteratureSearchTool::execute(const QJsonObject &args)
{
    const QString query = args.value(QStringLiteral("query")).toString().trimmed();
    if (query.isEmpty()) {
        return errorResult(i18n("A search query is required."));
    }

    // The store's FTS escaping is designed for user input, so cap the length
    // here rather than letting a pasted document through.
    if (query.size() > 512) {
        return errorResult(i18n("The search query is too long (maximum 512 characters)."));
    }

    bool scopeOk = false;
    const ScopeChoice choice = scopeFromArgs(args, &scopeOk);
    if (!scopeOk) {
        return errorResult(i18n("Invalid scope: %1. Use \"selection\" or \"library\".",
                                args.value(QStringLiteral("scope")).toString()));
    }

    const int limit = qBound(1, args.value(QStringLiteral("limit")).toInt(10), 30);
    const int contextChars =
        qBound(64, args.value(QStringLiteral("context_chars")).toInt(240), kMaxSnippetChars);

    QList<qint64> docIds;
    QString error;
    if (!resolveDocumentIds(args.value(QStringLiteral("doc_id")).toInteger(0), choice,
                            m_scope, &docIds, &error)) {
        return errorResult(error);
    }

    QString storeError;
    auto store = openStore(&storeError);
    if (!store) {
        return errorResult(storeError);
    }

    // Ask for one more than requested so "truncated" is a fact rather than a
    // guess: a full result set that happens to equal the limit must not claim
    // there are more matches.
    //
    // A selection is queried one document at a time. search() can filter by a
    // single doc_id or not at all, never by "one of these ids", and a single
    // library-wide query ranks globally: a strongly matching paper outside the
    // selection can fill every row and push in-scope matches past the cut-off,
    // so the tool would report "no matches" for a paper that does match.
    // Querying per document and merging by rank keeps the limit exact.
    QVector<LiteratureSearchHit> hits;
    QString searchError;

    if (docIds.isEmpty()) {
        // Whole library (scope=library): no doc_id filter, so one query.
        hits = store->search(query, limit + 1, 0, contextChars);
        if (hits.isEmpty()) {
            searchError = store->lastErrorString();
        }
    } else {
        for (const qint64 docId : docIds) {
            const QVector<LiteratureSearchHit> docHits =
                store->search(query, limit + 1, docId, contextChars);
            if (docHits.isEmpty()) {
                // An empty result *with* an error set is a failure, not "no
                // match"; fail fast instead of reporting an empty success.
                if (!store->lastErrorString().isEmpty()) {
                    searchError = store->lastErrorString();
                    break;
                }
                continue;
            }
            hits += docHits;
        }

        // bm25 is lower-is-better and comparable across the per-document
        // queries of one query string, so a stable sort by rank merges them the
        // way a single global query would have ordered them. On the LIKE
        // fallback every rank is 0 and the stable sort preserves document
        // order, which is the best ordering available there.
        std::stable_sort(hits.begin(), hits.end(),
                         [](const LiteratureSearchHit &left, const LiteratureSearchHit &right) {
                             return left.rank < right.rank;
                         });
        if (hits.size() > limit + 1) {
            hits.resize(limit + 1);
        }
    }

    if (!searchError.isEmpty()) {
        return errorResult(i18n("The literature search failed: %1", searchError));
    }

    QJsonArray results;
    int totalChars = 0;
    bool truncated = false;

    for (const LiteratureSearchHit &hit : hits) {
        if (results.size() >= limit) {
            truncated = true;
            break;
        }
        const QJsonObject formatted = formatHit(hit);
        const int cost = formatted.value(QStringLiteral("snippet")).toString().size();
        if (totalChars + cost > kMaxTotalChars && !results.isEmpty()) {
            truncated = true;
            break;
        }
        totalChars += cost;
        results.append(formatted);
    }

    QJsonObject result;
    result[QStringLiteral("success")] = true;
    result[QStringLiteral("query")] = query;
    result[QStringLiteral("scope")] = (choice == ScopeChoice::Selection)
                                          ? QStringLiteral("selection")
                                          : QStringLiteral("library");
    result[QStringLiteral("count")] = results.size();
    result[QStringLiteral("results")] = results;
    result[QStringLiteral("truncated")] = truncated;

    if (results.isEmpty()) {
        // Distinguish "nothing matched" from "there was nothing to search", which
        // otherwise reads identically to the model.
        if (choice == ScopeChoice::Library && store->documentCount() == 0) {
            result[QStringLiteral("message")] =
                i18n("The literature library is empty. The user has to upload papers "
                     "in the Literature dialog before any search can succeed.");
        } else {
            result[QStringLiteral("message")] =
                i18n("No passage matched \"%1\". Try fewer or more general terms, or "
                     "raise or lower context_chars.", query);
        }
    } else if (truncated) {
        result[QStringLiteral("message")] =
            i18n("Showing the first %1 matches; more exist. Narrow the query or use "
                 "doc_id to search a single paper.", results.size());
    }

    return result;
}
