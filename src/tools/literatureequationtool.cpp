#include "literatureequationtool.h"
#include "literaturetoolutils.h"

#include "../literaturestore.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QJsonObject>

using namespace LiteratureToolUtils;

namespace {

// An equation can be repeated across pages (restated, or detected twice by the
// extractor), so a number lookup may legitimately return several rows. The cap
// keeps a sub-numbered paper ("(4.1)" ... "(4.99)") from flooding the answer.
constexpr int kMaxEquations = 20;

// Same reasoning as the search tool: one result must not eat the context window.
constexpr int kMaxLatexChars = 2000;

QString clampLatex(const QString &latex)
{
    if (latex.size() <= kMaxLatexChars) {
        return latex;
    }
    return latex.left(kMaxLatexChars) + QStringLiteral("\u2026");
}

} // namespace

LiteratureEquationTool::LiteratureEquationTool(const LiteratureScope *scope, QObject *parent)
    : AgentTool(parent)
    , m_scope(scope)
{
}

QString LiteratureEquationTool::name() const
{
    return QStringLiteral("literature_equation");
}

QString LiteratureEquationTool::description() const
{
    return i18n(
        "Look up an extracted formula in the user's papers by its printed number "
        "(\"12\", \"(12)\", \"4.2\"), by its label, or by a LaTeX fragment. Returns the "
        "LaTeX source, the page and the sentence that referred to it. Prefer this over "
        "literature_search when you know which equation you need: full-text search "
        "tokenises LaTeX poorly. Without doc_id every paper in scope is searched, which "
        "is the right call when the user says \"equation (3)\" without naming a paper. "
        "Pass doc_id and neither selector to list all formulas of one paper, which is "
        "how you recover the right label when a number lookup finds nothing.");
}

QJsonObject LiteratureEquationTool::parametersSchema() const
{
    QJsonObject docId;
    docId[QStringLiteral("type")] = QStringLiteral("integer");
    docId[QStringLiteral("description")] =
        i18n("Paper to look in, using the doc_id from the selected literature list. "
             "Omit to search every paper in scope. Pass doc_id alone, with neither "
             "\"number\" nor \"latex\", to list every formula that paper contains.");

    QJsonObject number;
    number[QStringLiteral("type")] = QStringLiteral("string");
    number[QStringLiteral("description")] =
        i18n("Equation number as printed, e.g. \"12\", \"(12)\" or \"4.2\". Parentheses "
             "are optional and both forms find the same equation.");

    QJsonObject latex;
    latex[QStringLiteral("type")] = QStringLiteral("string");
    latex[QStringLiteral("description")] =
        i18n("Substring of the LaTeX source, matched literally and case-insensitively, "
             "e.g. \"\\\\frac\" or \"softmax\". Use this when the paper numbers its "
             "equations in a way Docling did not capture.");

    QJsonObject limit;
    limit[QStringLiteral("type")] = QStringLiteral("integer");
    limit[QStringLiteral("default")] = 5;
    limit[QStringLiteral("description")] =
        i18n("Maximum number of equations to return (1-20).");

    QJsonObject properties;
    properties[QStringLiteral("doc_id")] = docId;
    properties[QStringLiteral("number")] = number;
    properties[QStringLiteral("latex")] = latex;
    properties[QStringLiteral("limit")] = limit;
    properties[QStringLiteral("scope")] = scopeParameterSchema();

    QJsonObject schema;
    schema[QStringLiteral("type")] = QStringLiteral("object");
    schema[QStringLiteral("properties")] = properties;
    // Neither "number" nor "latex" is required: omitting both is the documented
    // "list what this paper contains" call, which execute() serves when doc_id
    // is present. Requiring a selector would make that impossible. execute()
    // does reject the combination of both, which is meaningless.
    return schema;
}

QJsonObject LiteratureEquationTool::formatEquation(const LiteratureEquation &equation,
                                                   const QString &docTitle)
{
    QJsonObject object = documentRef(equation.docId, docTitle);
    object[QStringLiteral("item_id")] = equation.itemId;
    object[QStringLiteral("number_label")] = equation.numberLabel;
    object[QStringLiteral("number")] = equation.number;

    // Tells the model whether the label was printed in the paper or assigned
    // from the order of appearance. Without it an invented number looks exactly
    // like a real one.
    object[QStringLiteral("explicit_number")] = equation.explicitNumber;

    if (equation.page > 0) {
        object[QStringLiteral("page")] = equation.page;
    }
    if (equation.bboxRight > equation.bboxLeft && equation.bboxBottom > equation.bboxTop) {
        object[QStringLiteral("bbox")] = QJsonArray{equation.bboxLeft, equation.bboxTop,
                                                    equation.bboxRight, equation.bboxBottom};
    }
    object[QStringLiteral("latex")] = clampLatex(equation.latex);
    if (!equation.referenceContext.isEmpty()) {
        object[QStringLiteral("reference_context")] = equation.referenceContext;
    }
    return object;
}

QJsonObject LiteratureEquationTool::execute(const QJsonObject &args)
{
    const QString number = args.value(QStringLiteral("number")).toString().trimmed();
    const QString latex = args.value(QStringLiteral("latex")).toString().trimmed();

    if (!number.isEmpty() && !latex.isEmpty()) {
        return errorResult(
            i18n("Pass either \"number\" or \"latex\", not both: they are different "
                 "lookups and combining them would silently return nothing."));
    }

    // No selector at all is the documented "list what this paper contains" call,
    // not an error. It is what a model does after a failed number lookup and what
    // the schema comment advertises, so it must not be rejected.
    const bool listing = number.isEmpty() && latex.isEmpty();
    const qint64 requestedId = args.value(QStringLiteral("doc_id")).toInteger(0);

    bool scopeOk = false;
    const ScopeChoice choice = scopeFromArgs(args, &scopeOk);
    if (!scopeOk) {
        return errorResult(i18n("Invalid scope: %1. Use \"selection\" or \"library\".",
                                args.value(QStringLiteral("scope")).toString()));
    }

    const int limit = qBound(1, args.value(QStringLiteral("limit")).toInt(5), kMaxEquations);

    QList<qint64> docIds;
    QString error;
    if (!resolveDocumentIds(requestedId, choice, m_scope, &docIds, &error)) {
        return errorResult(error);
    }

    QString storeError;
    auto store = openStore(&storeError);
    if (!store) {
        return errorResult(storeError);
    }

    // A listing with no doc_id and no selection would otherwise mean "every
    // formula in the library", which is rarely what was asked for and expensive
    // to read. Ask for the paper explicitly instead.
    if (listing && requestedId <= 0 && choice == ScopeChoice::Selection
        && docIds.size() > 1) {
        return errorResult(
            i18n("Pass doc_id to list the formulas of one paper, or a \"number\" or "
                 "\"latex\" selector to search all %1 selected papers.",
                 QString::number(docIds.size())));
    }

    // Whole-library searches need concrete ids here: unlike the FTS query there
    // is no "no doc_id filter" path for equations, they are always per document.
    if (docIds.isEmpty()) {
        const QVector<LiteratureDocument> documents = store->documents();
        for (const LiteratureDocument &document : documents) {
            docIds.append(document.id);
        }
        if (docIds.isEmpty()) {
            return errorResult(
                i18n("The literature library is empty. The user has to upload papers in "
                     "the Literature dialog before any equation can be found."));
        }
    }

    // Cache the titles once: an equation row carries no title, and one query per
    // document is cheaper than one per equation.
    QHash<qint64, QString> titles;
    QHash<qint64, int> equationCounts;

    QJsonArray results;
    bool truncated = false;

    for (const qint64 docId : docIds) {
        if (results.size() >= limit) {
            truncated = true;
            break;
        }
        if (!titles.contains(docId)) {
            const auto document = store->document(docId);
            titles.insert(docId, document ? document->title : QString());
            equationCounts.insert(docId, document ? store->equationCount(docId) : 0);
        }
        const QString title = titles.value(docId);

        if (!number.isEmpty()) {
            // equation() accepts "12", "(12)", " (12) " and "12)" alike, so the
            // model does not have to match the printed formatting exactly.
            const auto equation = store->equation(docId, number);
            if (equation) {
                results.append(formatEquation(*equation, title));
            }
            continue;
        }

        if (listing) {
            // Appearance order, so the model sees the formulas as a reader of the
            // paper would. Capped by the remaining budget, not by the store's own
            // default, otherwise a large paper would silently return a subset.
            const QVector<LiteratureEquation> all = store->equations(docId);
            for (const LiteratureEquation &equation : all) {
                if (results.size() >= limit) {
                    truncated = true;
                    break;
                }
                results.append(formatEquation(equation, title));
            }
            if (truncated) {
                break;
            }
            continue;
        }

        // LaTeX lookup: the store matches the fragment literally, which is why
        // the model is told not to escape it.
        const QVector<LiteratureEquation> matches =
            store->equationsMatchingLatex(docId, latex, limit);
        for (const LiteratureEquation &equation : matches) {
            if (results.size() >= limit) {
                truncated = true;
                break;
            }
            results.append(formatEquation(equation, title));
        }
    }

    QJsonObject result;
    result[QStringLiteral("success")] = true;
    result[QStringLiteral("scope")] = (choice == ScopeChoice::Selection)
                                          ? QStringLiteral("selection")
                                          : QStringLiteral("library");
    result[QStringLiteral("count")] = results.size();
    result[QStringLiteral("results")] = results;
    result[QStringLiteral("truncated")] = truncated;

    if (results.isEmpty()) {
        // An empty answer has three very different meanings; name the right one
        // instead of letting the model guess "the paper has no such equation".
        int totalEquations = 0;
        for (auto it = equationCounts.constBegin(); it != equationCounts.constEnd(); ++it) {
            totalEquations += it.value();
        }

        if (totalEquations == 0) {
            result[QStringLiteral("message")] =
                i18n("The papers in scope contain no extracted equations at all. The "
                     "formulas are only available when Docling's formula enrichment was "
                     "enabled during ingestion.");
        } else if (!number.isEmpty()) {
            result[QStringLiteral("message")] =
                i18n("None of the papers in scope has an equation numbered \"%1\" "
                     "(%2 equations were extracted in total). The label may differ from "
                     "what the paper prints; try a LaTeX fragment instead.", number,
                     QString::number(totalEquations));
        } else if (!latex.isEmpty()) {
            result[QStringLiteral("message")] =
                i18n("No equation contains the LaTeX fragment \"%1\" (%2 equations were "
                     "extracted in total). Try a shorter fragment such as a single "
                     "command name.", latex, QString::number(totalEquations));
        } else {
            // Only reachable when the limit was exhausted by documents that had
            // no equations at all, so do not claim the library is empty.
            result[QStringLiteral("message")] =
                i18n("No equations were found under the given constraints (%1 equations "
                     "exist elsewhere in scope).",
                     QString::number(totalEquations));
        }
    } else if (truncated) {
        result[QStringLiteral("message")] =
            i18n("Showing the first %1 equations; more exist. Pass doc_id or a more "
                 "specific fragment to narrow the result.", results.size());
    }

    return result;
}
