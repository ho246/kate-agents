#ifndef LITERATURETOOLUTILS_H
#define LITERATURETOOLUTILS_H

#include "../literatureselection.h"
#include "../literaturestore.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <memory>

/**
 * Shared plumbing for the literature tools.
 *
 * Two things are common to every literature tool and easy to get wrong:
 *
 * - **Which database**, and on **which thread**. LiteratureStore is explicitly
 *   not a QObject and its QSqlDatabase connection belongs to the thread that
 *   opened it. ToolRegistry::executeTool() runs each tool on a fresh worker
 *   thread, so a tool must never reuse the store the AgentPanel owns. Every call
 *   therefore opens its own store on its own thread. That is cheap (one
 *   connection, read-only queries) and is the only way to stay inside the
 *   contract the store documents.
 *
 * - **Which papers are in scope**. See LiteratureScope in literatureselection.h.
 *   A tool with no scope must say so instead of silently searching the whole
 *   library, because a confident answer citing papers the user never selected is
 *   worse than no answer at all.
 */
namespace LiteratureToolUtils {

// How a tool call resolves the papers it may look at.
enum class ScopeChoice {
    // Use the papers selected for the running conversation. Errors when empty.
    Selection,
    // Search the whole library, ignoring the selection.
    Library,
};

/**
 * @brief Opens a read-only store on the calling thread.
 *
 * @return The store, or nullptr with @c error set. Callers must not keep it
 *         beyond the tool call: the connection is bound to this thread.
 */
inline std::unique_ptr<LiteratureStore> openStore(QString *error)
{
    auto store = std::make_unique<LiteratureStore>();

    if (!LiteratureStore::isDriverAvailable()) {
        if (error) {
            *error = i18n("The SQLite driver is not available, so the literature "
                          "library cannot be read.");
        }
        return nullptr;
    }

    // The plugin only ever writes through the popup, on the GUI thread. Tools
    // therefore open the default database and treat it as read-only. Opening it
    // also creates it when missing, which is harmless: an empty library is
    // reported as such below rather than as an error.
    if (!store->open()) {
        if (error) {
            *error = i18n("Cannot open the literature library at %1: %2",
                          LiteratureStore::defaultDatabasePath(),
                          store->lastErrorString());
        }
        return nullptr;
    }

    return store;
}

/**
 * @brief "3, 7, 12" - for error messages the model has to act on.
 */
inline QString joinIds(const QList<qint64> &ids)
{
    if (ids.isEmpty()) {
        return i18n("none");
    }
    QStringList parts;
    parts.reserve(ids.size());
    for (const qint64 id : ids) {
        parts.append(QString::number(id));
    }
    return parts.join(QStringLiteral(", "));
}

/**
 * @brief Resolves the document ids a call applies to.
 *
 * @param requestedId Optional explicit @c doc_id from the model. Honoured only
 *        when it is in scope, so a hallucinated id cannot pull in a paper the
 *        user did not select.
 * @param choice Whether the caller wants the selection or the whole library.
 * @param scope The live conversation scope.
 * @param outIds Receives the ids to search.
 * @param error Set when the call cannot proceed.
 * @return false when the call must be answered with an error (see @c error).
 */
inline bool resolveDocumentIds(qint64 requestedId,
                               ScopeChoice choice,
                               const LiteratureScope *scope,
                               QList<qint64> *outIds,
                               QString *error)
{
    const QList<qint64> selectionIds = scope ? scope->selectedDocumentIds() : QList<qint64>();

    if (choice == ScopeChoice::Selection && selectionIds.isEmpty()) {
        if (error) {
            *error = i18n("No literature is selected for this conversation. Ask the "
                          "user to pick papers in the Literature dialog, or pass "
                          "scope=\"library\" to search everything they have uploaded.");
        }
        return false;
    }

    if (requestedId > 0) {
        // An explicit id is a narrowing, not a widening: it must be inside the
        // scope the user granted. Checking this is what keeps a fabricated id
        // from turning into a citation of an unselected paper.
        if (choice == ScopeChoice::Selection && !selectionIds.contains(requestedId)) {
            if (error) {
                *error = i18n("Document %1 is not among the papers selected for this "
                              "conversation. Selected ids: %2.",
                              QString::number(requestedId),
                              joinIds(selectionIds));
            }
            return false;
        }
        outIds->clear();
        outIds->append(requestedId);
        return true;
    }

    if (choice == ScopeChoice::Selection) {
        *outIds = selectionIds;
    } else {
        // Whole library: an empty list means "no doc_id filter" to the store.
        outIds->clear();
    }
    return true;
}

/**
 * @brief The error shape every tool returns.
 *
 * Carries @c success=false and nothing else that could be mistaken for a result:
 * a partial or empty @c results array alongside an error is what makes a model
 * report "no matches" when the real problem was a missing database.
 */
inline QJsonObject errorResult(const QString &message, const QString &hint = QString())
{
    QJsonObject result;
    result[QStringLiteral("success")] = false;
    result[QStringLiteral("error")] = message;
    if (!hint.isEmpty()) {
        result[QStringLiteral("hint")] = hint;
    }
    return result;
}

/**
 * @brief Where a hit lives, in a form the model can cite.
 *
 * @c doc_id and @c item_id are the load-bearing fields: they are what a later
 * `literature_read` call takes, and what a citation like "Smith 2024, p. 7"
 * is built from.
 */
inline QJsonObject documentRef(qint64 docId, const QString &title)
{
    QJsonObject ref;
    ref[QStringLiteral("doc_id")] = docId;
    if (!title.isEmpty()) {
        ref[QStringLiteral("doc_title")] = title;
    }
    return ref;
}

/**
 * @brief Reads the optional `scope` argument.
 *
 * Defaults to the selection: predictable, and it matches what the system prompt
 * told the model about the papers in play. Passing "library" is an explicit
 * decision to step outside the user's selection.
 */
inline ScopeChoice scopeFromArgs(const QJsonObject &args, bool *ok)
{
    const QString scope = args.value(QStringLiteral("scope")).toString().trimmed().toLower();
    if (ok) {
        *ok = true;
    }
    if (scope.isEmpty() || scope == QLatin1String("selection")) {
        return ScopeChoice::Selection;
    }
    if (scope == QLatin1String("library")) {
        return ScopeChoice::Library;
    }
    if (ok) {
        *ok = false;
    }
    return ScopeChoice::Selection;
}

inline QJsonObject scopeParameterSchema()
{
    QJsonArray values;
    values.append(QStringLiteral("selection"));
    values.append(QStringLiteral("library"));

    QJsonObject scope;
    scope[QStringLiteral("type")] = QStringLiteral("string");
    scope[QStringLiteral("enum")] = values;
    scope[QStringLiteral("default")] = QStringLiteral("selection");
    scope[QStringLiteral("description")] =
        i18n("Which papers to search: \"selection\" (default) searches only the papers "
             "the user selected for this conversation; \"library\" searches every "
             "uploaded paper.");
    return scope;
}

} // namespace LiteratureToolUtils

#endif // LITERATURETOOLUTILS_H
