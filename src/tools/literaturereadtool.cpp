#include "literaturereadtool.h"
#include "literaturetoolutils.h"

#include "../literaturestore.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QJsonObject>

using namespace LiteratureToolUtils;

namespace {

// Per-item text budget. A single "item" is normally a paragraph or a table row,
// but Docling occasionally emits a whole table - or a whole page of running text
// - as one text, so a ceiling per item is still needed.
constexpr int kMaxItemChars = 4000;

// Hard ceiling on the whole response. Reading two neighbouring items of a dense
// paper can otherwise consume a large part of the context window in one call,
// and the iteration budget cannot help with that once the tokens are spent.
constexpr int kMaxTotalChars = 24000;

// Ceiling on how many items a single call may return. max_chars already bounds
// the response, but a document of one-word list items would otherwise let a
// large max_items make many cheap store rows and a very long JSON array.
constexpr int kMaxItems = 40;

QString clampText(const QString &text)
{
    if (text.size() <= kMaxItemChars) {
        return text;
    }
    return text.left(kMaxItemChars) + QStringLiteral("\u2026");
}

// Docling's label vocabulary is open-ended (see LiteratureItem::label), so this
// only groups the labels that change how the text should be read. Everything
// else is "text".
QString regionForLabel(const QString &label)
{
    if (label == QLatin1String("section_header") || label == QLatin1String("title")) {
        return QStringLiteral("heading");
    }
    if (label == QLatin1String("caption")) {
        return QStringLiteral("caption");
    }
    if (label == QLatin1String("page_footer") || label == QLatin1String("page_header")) {
        return QStringLiteral("furniture");
    }
    if (label == QLatin1String("list_item")) {
        return QStringLiteral("list");
    }
    return QString();
}

} // namespace

LiteratureReadTool::LiteratureReadTool(const LiteratureScope *scope, QObject *parent)
    : AgentTool(parent)
    , m_scope(scope)
{
}

QString LiteratureReadTool::name() const
{
    return QStringLiteral("literature_read");
}

QString LiteratureReadTool::description() const
{
    return i18n(
        "Read the text of a paper in the literature library. literature_search finds "
        "where something is discussed and returns a short snippet; use this tool to read "
        "the passage properly, the surrounding paragraphs, a table, or a whole page. "
        "Address it by item_id (the id a search hit or equation returned) to read that "
        "passage with its neighbours, by doc_id and page to read one page, or by doc_id "
        "and from_ordinal to read the paper in order. Each item is returned with its "
        "kind (text, table, picture or formula), its label, page and bbox, so a table is "
        "recognisable as a table instead of looking like prose. A truncated response "
        "reports next_ordinal: pass it back to continue. Only the papers selected for "
        "this conversation can be read unless you pass scope=\"library\".");
}

QJsonObject LiteratureReadTool::parametersSchema() const
{
    QJsonObject docId;
    docId[QStringLiteral("type")] = QStringLiteral("integer");
    docId[QStringLiteral("description")] =
        i18n("Paper to read, using the doc_id shown in the selected literature list or "
             "returned by literature_search. Required unless item_id is given.");

    QJsonObject itemId;
    itemId[QStringLiteral("type")] = QStringLiteral("integer");
    itemId[QStringLiteral("description")] =
        i18n("Read around one specific passage, using the item_id from a "
             "literature_search hit or a literature_equation result. The paper is "
             "implied by the item, so doc_id is not needed.");

    QJsonObject page;
    page[QStringLiteral("type")] = QStringLiteral("integer");
    page[QStringLiteral("description")] =
        i18n("Read everything on this page (1-based). Requires doc_id. Use it when you "
             "want a citation for a specific page rather than a passage.");

    QJsonObject fromOrdinal;
    fromOrdinal[QStringLiteral("type")] = QStringLiteral("integer");
    fromOrdinal[QStringLiteral("description")] =
        i18n("Start reading at this position in reading order. Requires doc_id. Omit to "
             "start at the beginning, or pass the next_ordinal of a truncated response "
             "to continue where it stopped.");

    QJsonObject before;
    before[QStringLiteral("type")] = QStringLiteral("integer");
    before[QStringLiteral("default")] = 1;
    before[QStringLiteral("description")] =
        i18n("How many items before the one addressed by item_id to include (0-10).");

    QJsonObject after;
    after[QStringLiteral("type")] = QStringLiteral("integer");
    after[QStringLiteral("default")] = 1;
    after[QStringLiteral("description")] =
        i18n("How many items after the one addressed by item_id to include (0-10).");

    QJsonObject maxItems;
    maxItems[QStringLiteral("type")] = QStringLiteral("integer");
    maxItems[QStringLiteral("default")] = 10;
    maxItems[QStringLiteral("description")] =
        i18n("Maximum number of items to return (1-40).");

    QJsonObject maxChars;
    maxChars[QStringLiteral("type")] = QStringLiteral("integer");
    maxChars[QStringLiteral("default")] = 8000;
    maxChars[QStringLiteral("description")] =
        i18n("Approximate character budget for the whole response (500-24000). The "
             "response stops early and reports next_ordinal when it is reached.");

    QJsonObject properties;
    properties[QStringLiteral("doc_id")] = docId;
    properties[QStringLiteral("item_id")] = itemId;
    properties[QStringLiteral("page")] = page;
    properties[QStringLiteral("from_ordinal")] = fromOrdinal;
    properties[QStringLiteral("before")] = before;
    properties[QStringLiteral("after")] = after;
    properties[QStringLiteral("max_items")] = maxItems;
    properties[QStringLiteral("max_chars")] = maxChars;
    properties[QStringLiteral("scope")] = scopeParameterSchema();

    QJsonObject schema;
    schema[QStringLiteral("type")] = QStringLiteral("object");
    schema[QStringLiteral("properties")] = properties;
    // Nothing is required: item_id identifies the paper by itself, and doc_id
    // alone is the documented "read from the start" call. execute() enforces
    // that exactly one addressing mode is used.
    return schema;
}

QJsonObject LiteratureReadTool::formatItem(const LiteratureItem &item)
{
    QJsonObject object;
    object[QStringLiteral("item_id")] = item.id;
    object[QStringLiteral("ordinal")] = item.ordinal;

    // kind is what separates a table from a paragraph. Without it a clamped
    // table row and a sentence look identical to the model.
    if (!item.kind.isEmpty()) {
        object[QStringLiteral("kind")] = item.kind;
    }
    if (!item.label.isEmpty()) {
        object[QStringLiteral("label")] = item.label;
        // A heading is what makes an outline possible from a plain read, so it
        // is called out rather than left to be inferred from the label string.
        const QString region = regionForLabel(item.label);
        if (!region.isEmpty()) {
            object[QStringLiteral("region")] = region;
        }
    }
    if (item.page > 0) {
        object[QStringLiteral("page")] = item.page;
    }
    // The bbox lets the UI jump to the exact place on the page instead of only
    // to the page, and it is what a citation preview would need later.
    if (item.hasBBox()) {
        object[QStringLiteral("bbox")] = QJsonArray{item.bboxLeft, item.bboxTop,
                                                    item.bboxRight, item.bboxBottom};
    }
    object[QStringLiteral("text")] = clampText(item.text);
    return object;
}

QJsonObject LiteratureReadTool::execute(const QJsonObject &args)
{
    const qint64 itemId = args.value(QStringLiteral("item_id")).toInteger(0);
    const qint64 requestedId = args.value(QStringLiteral("doc_id")).toInteger(0);
    const int page = args.value(QStringLiteral("page")).toInt(0);
    const int fromOrdinal = args.value(QStringLiteral("from_ordinal")).toInt(0);

    const bool hasItem = itemId > 0;
    const bool hasPage = page > 0;
    const bool hasOrdinal = args.contains(QStringLiteral("from_ordinal"));

    // More than one addressing mode is ambiguous: "page 7 from item 12" has no
    // meaning, and silently picking one would hide the mistake.
    const int modes = (hasItem ? 1 : 0) + (hasPage ? 1 : 0) + (hasOrdinal ? 1 : 0);
    if (modes > 1) {
        return errorResult(
            i18n("Address the paper one way at a time: item_id, or doc_id with page, "
                 "or doc_id with from_ordinal."));
    }
    if (hasItem && requestedId > 0) {
        return errorResult(
            i18n("Pass either item_id or doc_id, not both: an item already identifies "
                 "its paper."));
    }
    if (!hasItem && requestedId <= 0) {
        return errorResult(
            i18n("A paper is required: pass item_id to read around a passage, or doc_id "
                 "with an optional page or from_ordinal."));
    }

    // The bounds are asymmetric on purpose: "before" is how far back to look, so
    // going very far with it would cost a lot of context for little value, while
    // 0 is a legitimate "just this item".
    const int before = qBound(0, args.value(QStringLiteral("before")).toInt(1), 10);
    const int after = qBound(0, args.value(QStringLiteral("after")).toInt(1), 10);
    const int maxItems = qBound(1, args.value(QStringLiteral("max_items")).toInt(10), kMaxItems);
    const int maxChars = qBound(500, args.value(QStringLiteral("max_chars")).toInt(8000),
                                kMaxTotalChars);

    bool scopeOk = false;
    const ScopeChoice choice = scopeFromArgs(args, &scopeOk);
    if (!scopeOk) {
        return errorResult(i18n("Invalid scope: %1. Use \"selection\" or \"library\".",
                                args.value(QStringLiteral("scope")).toString()));
    }

    QString storeError;
    auto store = openStore(&storeError);
    if (!store) {
        return errorResult(storeError);
    }

    // --- Resolve the document ------------------------------------------------
    // An item_id names its own document, so the scope check has to happen after
    // the lookup: the id could belong to a paper outside the selection, and
    // reading it would then leak text the user never offered.
    qint64 docId = requestedId;
    std::optional<LiteratureItem> centre;

    if (hasItem) {
        centre = store->item(itemId);
        if (!centre) {
            if (!store->lastErrorString().isEmpty()) {
                return errorResult(i18n("The literature read failed: %1",
                                        store->lastErrorString()));
            }
            return errorResult(
                i18n("No item %1 exists in the literature library. Use the item_id "
                     "returned by literature_search or literature_equation.",
                     QString::number(itemId)));
        }
        docId = centre->docId;
    }

    // The selection check applies to both entry points: a doc_id from a previous
    // result or an item_id that resolves to an unselected paper must both be
    // refused, otherwise the scope guarantee has a hole.
    const QList<qint64> selectionIds = m_scope ? m_scope->selectedDocumentIds() : QList<qint64>();
    if (choice == ScopeChoice::Selection) {
        if (selectionIds.isEmpty()) {
            return errorResult(
                i18n("No literature is selected for this conversation. Ask the user to "
                     "pick papers in the Literature dialog, or pass scope=\"library\" to "
                     "read everything they have uploaded."));
        }
        if (!selectionIds.contains(docId)) {
            return errorResult(
                i18n("Document %1 is not among the papers selected for this "
                     "conversation. Selected ids: %2.",
                     QString::number(docId), joinIds(selectionIds)));
        }
    }

    const auto document = store->document(docId);
    if (!document) {
        return errorResult(i18n("Document %1 could not be loaded.", QString::number(docId)));
    }

    // --- Load the items ------------------------------------------------------
    // Every mode funnels into one bounded list here, so the budget code below is
    // shared and the response shape is the same whatever was asked for.
    QVector<LiteratureItem> items;
    QString mode;

    if (hasItem) {
        mode = QStringLiteral("item");
        items = store->itemsAround(docId, centre->ordinal, before, after);
    } else if (hasPage) {
        mode = QStringLiteral("page");
        items = store->itemsOnPage(docId, page);
        if (items.isEmpty() && store->lastErrorString().isEmpty()) {
            // Distinguish "this paper has no page 7" from "the read failed".
            return errorResult(
                i18n("Document %1 has no extracted content on page %2. The paper may "
                     "have fewer pages, or the extraction may have skipped it.",
                     QString::number(docId), QString::number(page)),
                i18n("Omit page to read the paper from the beginning."));
        }
    } else {
        mode = QStringLiteral("sequential");
        items = store->itemsFrom(docId, fromOrdinal, maxItems + 1);
    }

    if (items.isEmpty() && !store->lastErrorString().isEmpty()) {
        return errorResult(i18n("The literature read failed: %1", store->lastErrorString()));
    }

    // --- Apply the budget ---------------------------------------------------
    QJsonArray results;
    int totalChars = 0;
    bool truncated = false;
    int nextOrdinal = 0;
    int lastOrdinal = 0;

    for (const LiteratureItem &item : std::as_const(items)) {
        if (results.size() >= maxItems) {
            truncated = true;
            nextOrdinal = item.ordinal;
            break;
        }
        const QJsonObject formatted = formatItem(item);
        const int cost = formatted.value(QStringLiteral("text")).toString().size();
        // An over-budget first item is still returned, truncated by clampText:
        // answering with nothing at all because one table is large would make
        // the tool useless on exactly the papers that need it.
        if (totalChars + cost > maxChars && !results.isEmpty()) {
            truncated = true;
            nextOrdinal = item.ordinal;
            break;
        }
        totalChars += cost;
        lastOrdinal = item.ordinal;
        results.append(formatted);
    }

    // "More exists" must be a fact, not a guess: sequential reads fetch one item
    // beyond the window precisely so a full page of results does not claim there
    // is more to read. That extra item is what sets @c truncated in the loop
    // above, so nothing else has to infer it here.

    QJsonObject result;
    result[QStringLiteral("success")] = true;
    result[QStringLiteral("doc_id")] = docId;
    if (!document->title.isEmpty()) {
        result[QStringLiteral("doc_title")] = document->title;
    }
    result[QStringLiteral("mode")] = mode;
    result[QStringLiteral("count")] = results.size();
    result[QStringLiteral("items")] = results;
    result[QStringLiteral("truncated")] = truncated;

    if (truncated) {
        if (nextOrdinal > 0) {
            // The continuation cursor is the whole point of reporting truncation;
            // without it the model has to guess where the next slice begins.
            result[QStringLiteral("next_ordinal")] = nextOrdinal;
        }
        result[QStringLiteral("message")] =
            i18n("Showing %1 items. More exist: pass from_ordinal=%2 with the same "
                 "doc_id to continue, or raise max_items / max_chars.",
                 results.size(), QString::number(nextOrdinal > 0 ? nextOrdinal : lastOrdinal + 1));
    } else if (results.isEmpty()) {
        result[QStringLiteral("message")] =
            i18n("The requested range is empty. The document may have no extracted "
                 "items, or from_ordinal may be past the end.");
    }

    return result;
}
