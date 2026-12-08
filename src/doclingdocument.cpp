#include "doclingdocument.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QRegularExpression>

namespace {

// Docling labels that identify an equation. do_formula_enrichment converts the
// formula into LaTeX and stores it as the item's text.
bool isFormulaLabel(const QString &label)
{
    return label == QLatin1String("formula")
        || label == QLatin1String("equation")
        || label == QLatin1String("equation_block");
}

// Docling wraps inline/display math in $...$ or $$...$$. The LaTeX is what we
// want to store; the delimiters are presentation.
QString stripMathDelimiters(const QString &text)
{
    QString value = text.trimmed();
    if (value.startsWith(QLatin1String("$$")) && value.endsWith(QLatin1String("$$"))
        && value.size() > 4) {
        return value.mid(2, value.size() - 4).trimmed();
    }
    if (value.startsWith(QLatin1String("\\[")) && value.endsWith(QLatin1String("\\]"))
        && value.size() > 4) {
        return value.mid(2, value.size() - 4).trimmed();
    }
    if (value.startsWith(QLatin1Char('$')) && value.endsWith(QLatin1Char('$'))
        && value.size() > 2) {
        return value.mid(1, value.size() - 2).trimmed();
    }
    return value;
}

// Reads the first provenance entry: page number and bbox. Docling reports a
// list because an item can span pages; the first entry is the origin.
void applyProvenance(const QJsonArray &prov, LiteratureItem &item)
{
    if (prov.isEmpty()) {
        return;
    }
    const QJsonObject first = prov.first().toObject();
    item.page = first.value(QStringLiteral("page_no")).toInt(0);

    const QJsonObject bbox = first.value(QStringLiteral("bbox")).toObject();
    item.bboxLeft = bbox.value(QStringLiteral("l")).toDouble(0.0);
    item.bboxTop = bbox.value(QStringLiteral("t")).toDouble(0.0);
    item.bboxRight = bbox.value(QStringLiteral("r")).toDouble(0.0);
    item.bboxBottom = bbox.value(QStringLiteral("b")).toDouble(0.0);
    item.coordOrigin = bbox.value(QStringLiteral("coord_origin")).toString();
}

void applyProvenance(const QJsonArray &prov, LiteratureEquation &eq)
{
    if (prov.isEmpty()) {
        return;
    }
    const QJsonObject first = prov.first().toObject();
    eq.page = first.value(QStringLiteral("page_no")).toInt(0);

    const QJsonObject bbox = first.value(QStringLiteral("bbox")).toObject();
    eq.bboxLeft = bbox.value(QStringLiteral("l")).toDouble(0.0);
    eq.bboxTop = bbox.value(QStringLiteral("t")).toDouble(0.0);
    eq.bboxRight = bbox.value(QStringLiteral("r")).toDouble(0.0);
    eq.bboxBottom = bbox.value(QStringLiteral("b")).toDouble(0.0);
}

// Rebuilds a table's text from its cells. Docling stores tables as a grid of
// table_cells with row/col offsets and row/col spans; a pipe-separated
// rendering keeps the content searchable without a second table schema.
QString tableToText(const QJsonObject &table)
{
    const QJsonObject data = table.value(QStringLiteral("data")).toObject();
    const QJsonArray cells = data.value(QStringLiteral("table_cells")).toArray();
    if (cells.isEmpty()) {
        return table.value(QStringLiteral("text")).toString();
    }

    // Determine the grid size so rows can be emitted in order with stable
    // column positions, including empty cells.
    int maxRow = 0;
    int maxCol = 0;
    for (const QJsonValue &cellValue : cells) {
        const QJsonObject cell = cellValue.toObject();
        maxRow = qMax(maxRow, cell.value(QStringLiteral("start_row_offset_idx")).toInt());
        maxCol = qMax(maxCol, cell.value(QStringLiteral("start_col_offset_idx")).toInt());
    }

    QVector<QStringList> grid(maxRow + 1);
    for (QStringList &row : grid) {
        // resize() is the size constructor here: QStringList's
        // QString/QStringList constructors would build a one-element list,
        // which then cannot be indexed up to maxCol.
        row.resize(maxCol + 1);
    }

    for (const QJsonValue &cellValue : cells) {
        const QJsonObject cell = cellValue.toObject();
        const int row = cell.value(QStringLiteral("start_row_offset_idx")).toInt();
        const int col = cell.value(QStringLiteral("start_col_offset_idx")).toInt();
        if (row < 0 || row >= grid.size() || col < 0 || col > maxCol) {
            continue;
        }
        grid[row][col] = cell.value(QStringLiteral("text")).toString().trimmed();
    }

    QStringList lines;
    lines.reserve(grid.size());
    for (const QStringList &row : grid) {
        lines.append(row.join(QLatin1String(" | ")));
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace

bool DoclingDocument::parse(const QByteArray &jsonBytes, DoclingDocument &out, QString *error)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        const QString message = QStringLiteral("Invalid Docling JSON: %1 at offset %2")
                                    .arg(parseError.errorString())
                                    .arg(parseError.offset);
        if (error) {
            *error = message;
        }
        return false;
    }

    // Accept both the raw document and the docling-serve envelope, so callers
    // (and tests) do not have to care which one they hold.
    const QJsonObject object = unwrapServeResponse(doc.object());
    return parse(object, out, error);
}

QJsonObject DoclingDocument::unwrapServeResponse(const QJsonObject &response)
{
    // /v1/convert/file answers with {"document": {"json_content": {...}}}.
    const QJsonObject document = response.value(QStringLiteral("document")).toObject();
    if (!document.isEmpty()) {
        const QJsonValue jsonContent = document.value(QStringLiteral("json_content"));
        if (jsonContent.isObject()) {
            return jsonContent.toObject();
        }
        // Some versions return json_content as a JSON string.
        if (jsonContent.isString()) {
            const QJsonDocument inner =
                QJsonDocument::fromJson(jsonContent.toString().toUtf8());
            if (inner.isObject()) {
                return inner.object();
            }
        }
    }

    // Already a DoclingDocument (or an async result body with it on top).
    if (response.contains(QStringLiteral("texts"))
        || response.contains(QStringLiteral("body"))
        || response.contains(QStringLiteral("schema_name"))) {
        return response;
    }

    return QJsonObject();
}

bool DoclingDocument::parse(const QJsonObject &json, DoclingDocument &out, QString *error)
{
    out = DoclingDocument();

    const QJsonObject unwrapped = unwrapServeResponse(json);
    const QJsonObject root = unwrapped.isEmpty() ? json : unwrapped;

    const QJsonArray texts = root.value(QStringLiteral("texts")).toArray();
    const QJsonArray tables = root.value(QStringLiteral("tables")).toArray();
    const QJsonArray pictures = root.value(QStringLiteral("pictures")).toArray();
    const QJsonArray equations = root.value(QStringLiteral("equations")).toArray();

    // A DoclingDocument always has at least a body or one of the content
    // arrays. Anything else means we were handed the wrong JSON.
    if (texts.isEmpty() && tables.isEmpty() && pictures.isEmpty()
        && equations.isEmpty() && !root.contains(QStringLiteral("body"))) {
        const QString message = QStringLiteral(
            "Not a DoclingDocument: no texts, tables, pictures, equations or body");
        out.m_errorString = message;
        if (error) {
            *error = message;
        }
        return false;
    }

    out.m_raw = root;
    out.m_valid = true;

    LiteratureDocument &doc = out.m_document;
    doc.origin = QStringLiteral("docling");
    doc.schemaVersion = root.value(QStringLiteral("version")).toString();

    const QJsonObject origin = root.value(QStringLiteral("origin")).toObject();
    doc.sourcePath = origin.value(QStringLiteral("filename")).toString();
    if (doc.sourcePath.isEmpty()) {
        doc.sourcePath = root.value(QStringLiteral("name")).toString();
    }

    // --- Items -------------------------------------------------------------
    // Order: Docling keeps reading order inside each array, so the ordinal is
    // assigned as texts, then tables, then pictures. The body tree would give
    // a better order for exotic layouts, but it costs a full tree walk for
    // little gain on ordinary papers.
    int ordinal = 0;
    QStringList contextTexts;

    const auto appendItem = [&out, &ordinal](LiteratureItem item) {
        item.ordinal = ordinal++;
        out.m_items.append(item);
    };

    for (const QJsonValue &value : texts) {
        const QJsonObject textObject = value.toObject();
        LiteratureItem item;
        item.kind = QStringLiteral("text");
        item.label = textObject.value(QStringLiteral("label")).toString();
        item.text = textObject.value(QStringLiteral("text")).toString();
        item.selfRef = textObject.value(QStringLiteral("$ref")).toString();
        item.parentRef = textObject.value(QStringLiteral("parent")).toObject()
                             .value(QStringLiteral("$ref")).toString();
        applyProvenance(textObject.value(QStringLiteral("prov")).toArray(), item);

        if (isFormulaLabel(item.label)) {
            // do_formula_enrichment puts the LaTeX here.
            item.kind = QStringLiteral("formula");

            LiteratureEquation eq;
            eq.latex = stripMathDelimiters(item.text);
            eq.selfRef = item.selfRef;
            eq.page = item.page;
            eq.bboxLeft = item.bboxLeft;
            eq.bboxTop = item.bboxTop;
            eq.bboxRight = item.bboxRight;
            eq.bboxBottom = item.bboxBottom;
            out.m_equations.append(eq);

            // Keep the formula searchable as text too, without the delimiters.
            item.text = eq.latex;
        }

        if (!item.text.isEmpty() && item.kind != QLatin1String("formula")) {
            contextTexts.append(item.text);
        }

        appendItem(item);
    }

    for (const QJsonValue &value : tables) {
        const QJsonObject tableObject = value.toObject();
        LiteratureItem item;
        item.kind = QStringLiteral("table");
        item.label = QStringLiteral("table");
        item.text = tableToText(tableObject);
        item.selfRef = tableObject.value(QStringLiteral("$ref")).toString();
        applyProvenance(tableObject.value(QStringLiteral("prov")).toArray(), item);
        if (!item.text.isEmpty()) {
            contextTexts.append(item.text);
        }
        appendItem(item);
    }

    for (const QJsonValue &value : pictures) {
        const QJsonObject pictureObject = value.toObject();
        LiteratureItem item;
        item.kind = QStringLiteral("picture");
        item.label = QStringLiteral("picture");
        // Picture captions live in separate texts; the picture itself has no
        // text unless image captioning was enabled.
        item.text = pictureObject.value(QStringLiteral("text")).toString();
        item.selfRef = pictureObject.value(QStringLiteral("$ref")).toString();
        applyProvenance(pictureObject.value(QStringLiteral("prov")).toArray(), item);
        appendItem(item);
    }

    // Newer Docling versions also ship a dedicated equations array. Its entries
    // reference the same texts, so only items not already seen are added to
    // avoid storing one formula twice.
    for (const QJsonValue &value : equations) {
        const QJsonObject equationObject = value.toObject();
        const QString ref = equationObject.value(QStringLiteral("$ref")).toString();

        bool known = false;
        for (LiteratureEquation &existing : out.m_equations) {
            if (!ref.isEmpty() && existing.selfRef == ref) {
                known = true;
                break;
            }
        }
        if (known) {
            continue;
        }

        LiteratureEquation eq;
        eq.latex = stripMathDelimiters(equationObject.value(QStringLiteral("text")).toString());
        eq.selfRef = ref;
        applyProvenance(equationObject.value(QStringLiteral("prov")).toArray(), eq);
        out.m_equations.append(eq);
    }

    // --- Document metadata -------------------------------------------------
    // Title: Docling marks it with label "title" (or "section_header" at the
    // very top). Fall back to the origin file name so a document is never
    // nameless in the UI.
    for (const LiteratureItem &item : std::as_const(out.m_items)) {
        if (item.label == QLatin1String("title") && !item.text.isEmpty()) {
            doc.title = item.text.simplified();
            break;
        }
    }
    if (doc.title.isEmpty()) {
        for (const LiteratureItem &item : std::as_const(out.m_items)) {
            if (item.label == QLatin1String("section_header") && !item.text.isEmpty()) {
                doc.title = item.text.simplified();
                break;
            }
        }
    }
    if (doc.title.isEmpty()) {
        doc.title = QFileInfo(doc.sourcePath).completeBaseName();
    }

    // Author names: Docling often has them as the first paragraphs after the
    // title; there is no structured author field in the base schema.
    QStringList authors;
    for (const LiteratureItem &item : std::as_const(out.m_items)) {
        if (item.label == QLatin1String("paragraph") && item.page == 1
            && item.text.size() < 200 && !item.text.contains(QLatin1Char('.'))) {
            authors.append(item.text.simplified());
        }
        if (authors.size() >= 2) {
            break;
        }
    }
    doc.authors = authors.join(QStringLiteral(", "));

    // Year: first four-digit year mentioned in the first page's header/footer,
    // which on arXiv-style PDFs is the publication year.
    static const QRegularExpression yearPattern(QStringLiteral("\\b(19|20)\\d{2}\\b"));
    for (const LiteratureItem &item : std::as_const(out.m_items)) {
        if (item.page > 1) {
            break;
        }
        const QRegularExpressionMatch match = yearPattern.match(item.text);
        if (match.hasMatch()) {
            doc.year = match.captured(0).toInt();
            break;
        }
    }

    // The content hash identifies the paper for idempotent re-ingestion. It is
    // computed over the normalised document content (not the raw JSON, which
    // carries volatile fields such as timings), so converting the same PDF
    // twice produces the same hash.
    QString fingerprint;
    fingerprint.reserve(4096);
    for (const LiteratureItem &item : std::as_const(out.m_items)) {
        fingerprint += item.kind;
        fingerprint += QLatin1Char('\x1f');
        fingerprint += item.label;
        fingerprint += QLatin1Char('\x1f');
        fingerprint += item.text;
        fingerprint += QLatin1Char('\x1e');
    }
    doc.contentHash = QString::fromLatin1(
        QCryptographicHash::hash(fingerprint.toUtf8(), QCryptographicHash::Sha256).toHex());

    // --- Equation numbering ------------------------------------------------
    assignEquationNumbers(out.m_equations, contextTexts);

    // Link equations to their formula items by self reference.
    for (LiteratureEquation &eq : out.m_equations) {
        if (eq.selfRef.isEmpty()) {
            continue;
        }
        for (const LiteratureItem &item : std::as_const(out.m_items)) {
            if (item.selfRef == eq.selfRef) {
                eq.itemId = item.id; // 0 until stored; the store relinks by ref
                break;
            }
        }
    }

    return true;
}

double DoclingDocument::extractEquationNumber(const QString &text, bool *found, QString *label)
{
    if (found) {
        *found = false;
    }
    if (text.isEmpty()) {
        return 0.0;
    }

    // \tag{12} / \tag*{4.2}: the most reliable marker, written by LaTeX itself.
    static const QRegularExpression tagPattern(
        QStringLiteral("\\\\tag\\*?\\s*\\{\\s*([A-Za-z]?\\d+(?:\\.\\d+)*)\\s*\\}"));
    // A trailing "(12)" inside the formula: how plain TeX papers number equations.
    static const QRegularExpression trailingParen(QStringLiteral("\\(\\s*([A-Za-z]?\\d+(?:\\.\\d+)*)\\s*\\)\\s*$"));
    // Prose references, e.g. "as shown in Equation (12)", "Eq. 3", "(4.2)".
    static const QRegularExpression prosePattern(QStringLiteral(
        "(?:equations?|eqs?\\.?|formula|formulae)\\s*\\(?\\s*([A-Za-z]?\\d+(?:\\.\\d+)*)\\s*\\)?"),
        QRegularExpression::CaseInsensitiveOption);

    const auto buildLabel = [](const QString &digits) {
        return QStringLiteral("(%1)").arg(digits);
    };

    for (const QRegularExpression &pattern : {tagPattern, trailingParen}) {
        const QRegularExpressionMatch match = pattern.match(text);
        if (match.hasMatch()) {
            const QString digits = match.captured(1);
            if (label) {
                *label = buildLabel(digits);
            }
            if (found) {
                *found = true;
            }
            return digits.toDouble();
        }
    }

    const QRegularExpressionMatch proseMatch = prosePattern.match(text);
    if (proseMatch.hasMatch()) {
        const QString digits = proseMatch.captured(1);
        if (label) {
            *label = buildLabel(digits);
        }
        if (found) {
            *found = true;
        }
        return digits.toDouble();
    }

    return 0.0;
}

void DoclingDocument::assignEquationNumbers(QVector<LiteratureEquation> &equations,
                                            const QStringList &contextTexts)
{
    if (equations.isEmpty()) {
        return;
    }

    // nextNumber is the implicit counter used when nothing explicit is found.
    int nextNumber = 1;

    // Prose references, e.g. "as shown in Equation (2)". Each one is consumed
    // by the first formula that uses it, so the same sentence cannot renumber
    // several equations.
    static const QRegularExpression referencePattern(
        QStringLiteral("(?:equation|eq\\.?|formula|formulae)"),
        QRegularExpression::CaseInsensitiveOption);

    QVector<bool> contextUsed;
    contextUsed.fill(false, contextTexts.size());

    // Labels already assigned in this document. A prose reference can point at
    // a number that an earlier formula already took ("see Equation (1)" restated
    // after the first formula), so the assignment below must be able to say "not
    // that label" instead of producing a duplicate the store would have to
    // reject. See LiteratureStore::distinctNumberLabel().
    QStringList usedLabels;
    usedLabels.reserve(equations.size());

    for (LiteratureEquation &eq : equations) {
        bool explicitFound = false;
        QString explicitLabel;

        // 1. The formula itself ("\tag{12}" or a trailing "(12)").
        double value = extractEquationNumber(eq.latex, &explicitFound, &explicitLabel);

        // 2. A prose reference to that number in the document text. This is a
        //    heuristic and has to distinguish two cases:
        //    - the reference agrees with the implicit counter: it confirms the
        //      number the formula would get anyway, so the formula stays
        //      implicit ("... is defined as in Equation (1)" right after the
        //      first formula);
        //    - the reference names a different, not yet used number: the paper
        //      numbers its equations differently from their array order, so the
        //      reference wins and the formula becomes explicit.
        //    References to an earlier number are ignored: they point back at an
        //    equation already numbered, and adopting them would make the
        //    sequence go backwards.
        if (!explicitFound && !contextTexts.isEmpty()) {
            for (int i = 0; i < contextTexts.size(); ++i) {
                if (contextUsed.at(i)) {
                    continue;
                }
                const QString &context = contextTexts.at(i);
                if (!context.contains(referencePattern)) {
                    continue;
                }

                bool contextFound = false;
                QString contextLabel;
                const double contextValue =
                    extractEquationNumber(context, &contextFound, &contextLabel);
                if (!contextFound || contextValue <= 0.0) {
                    continue;
                }
                // Quarter-step tolerance: equation numbers are integers or
                // dotted decimals, so anything closer than .25 is the same
                // number.
                if (contextValue + 0.25 < nextNumber) {
                    continue;
                }

                contextUsed[i] = true;
                eq.referenceContext = context.simplified().left(200);

                const double counterValue = nextNumber;
                if (qAbs(contextValue - counterValue) < 0.25
                    && !usedLabels.contains(QStringLiteral("(%1)").arg(counterValue))) {
                    // Confirmation only: keep the formula implicit. A number
                    // that is already taken is not a confirmation, so it falls
                    // through and becomes an explicit (disambiguated) label.
                    break;
                }

                value = contextValue;
                explicitLabel = contextLabel;
                explicitFound = true;
                break;
            }
        }

        if (explicitFound && value > 0.0) {
            eq.number = value;
            const QString requested = explicitLabel.isEmpty()
                ? QStringLiteral("(%1)").arg(value)
                : explicitLabel;
            // A repeated \tag or a prose reference to an already numbered
            // equation must not reuse the label: equations are looked up by it.
            eq.numberLabel = LiteratureStore::distinctNumberLabel(requested, usedLabels);
            eq.explicitNumber = true;
            // Continue the implicit sequence after an explicit number, so a
            // document that jumps from (3) to (5) numbers the next unlabelled
            // formula (6) rather than colliding with (4). A number an explicit
            // label already claimed is disambiguated the same way instead of
            // being skipped, so the printed numbering is never invented.
            nextNumber = int(value) + 1;
        } else {
            eq.number = nextNumber;
            eq.numberLabel = LiteratureStore::distinctNumberLabel(
                QStringLiteral("(%1)").arg(nextNumber), usedLabels);
            eq.explicitNumber = false;
            ++nextNumber;
        }
    }
}
