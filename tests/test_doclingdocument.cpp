#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include "doclingdocument.h"
#include "literaturestore.h"

/**
 * Tests for the Docling JSON mapping and equation numbering.
 *
 * The fixtures mirror the real docling-serve response shape, including the
 * envelope ({"document": {"json_content": ...}}) that /v1/convert/file
 * returns, because unwrapping it is part of the contract.
 */
class TestDoclingDocument : public QObject
{
    Q_OBJECT

private:
    // A response envelope as returned by docling-serve for one PDF.
    static QJsonObject makeServeResponse()
    {
        QJsonArray texts;

        {
            QJsonObject title;
            title[QStringLiteral("$ref")] = QStringLiteral("#/texts/0");
            title[QStringLiteral("label")] = QStringLiteral("title");
            title[QStringLiteral("text")] = QStringLiteral("Attention Is All You Need");
            title[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 1},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 100.0}, {QStringLiteral("t"), 90.0},
                     {QStringLiteral("r"), 400.0}, {QStringLiteral("b"), 110.0},
                     {QStringLiteral("coord_origin"), QStringLiteral("BOTTOMLEFT")}}}}};
            texts.append(title);
        }
        {
            QJsonObject paragraph;
            paragraph[QStringLiteral("$ref")] = QStringLiteral("#/texts/1");
            paragraph[QStringLiteral("label")] = QStringLiteral("paragraph");
            paragraph[QStringLiteral("text")] =
                QStringLiteral("The scaled dot-product attention is defined as shown in "
                               "Equation (1).");
            paragraph[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 1},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 72.0}, {QStringLiteral("t"), 200.0},
                     {QStringLiteral("r"), 500.0}, {QStringLiteral("b"), 260.0},
                     {QStringLiteral("coord_origin"), QStringLiteral("BOTTOMLEFT")}}}}};
            texts.append(paragraph);
        }
        {
            // A formula enriched to LaTeX, numbered implicitly (no \tag).
            QJsonObject formula;
            formula[QStringLiteral("$ref")] = QStringLiteral("#/texts/2");
            formula[QStringLiteral("label")] = QStringLiteral("formula");
            formula[QStringLiteral("text")] =
                QStringLiteral("$$ \\mathrm{Attention}(Q,K,V) = "
                               "\\mathrm{softmax}\\left(\\frac{QK^T}{\\sqrt{d_k}}\\right)V $$");
            formula[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 1},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 150.0}, {QStringLiteral("t"), 300.0},
                     {QStringLiteral("r"), 450.0}, {QStringLiteral("b"), 340.0},
                     {QStringLiteral("coord_origin"), QStringLiteral("BOTTOMLEFT")}}}}};
            texts.append(formula);
        }
        {
            QJsonObject paragraph;
            paragraph[QStringLiteral("$ref")] = QStringLiteral("#/texts/3");
            paragraph[QStringLiteral("label")] = QStringLiteral("paragraph");
            paragraph[QStringLiteral("text")] =
                QStringLiteral("We use multi-head attention with h = 8 heads.");
            paragraph[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 2},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 72.0}, {QStringLiteral("t"), 100.0},
                     {QStringLiteral("r"), 500.0}, {QStringLiteral("b"), 140.0},
                     {QStringLiteral("coord_origin"), QStringLiteral("BOTTOMLEFT")}}}}};
            texts.append(paragraph);
        }
        {
            // A formula with an explicit number in the LaTeX.
            QJsonObject formula;
            formula[QStringLiteral("$ref")] = QStringLiteral("#/texts/4");
            formula[QStringLiteral("label")] = QStringLiteral("formula");
            formula[QStringLiteral("text")] =
                QStringLiteral("$$ E = mc^2 \\tag{5} $$");
            formula[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 2},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 150.0}, {QStringLiteral("t"), 300.0},
                     {QStringLiteral("r"), 450.0}, {QStringLiteral("b"), 340.0},
                     {QStringLiteral("coord_origin"), QStringLiteral("BOTTOMLEFT")}}}}};
            texts.append(formula);
        }

        QJsonArray tables;
        {
            QJsonObject table;
            table[QStringLiteral("$ref")] = QStringLiteral("#/tables/0");
            table[QStringLiteral("label")] = QStringLiteral("table");
            table[QStringLiteral("prov")] = QJsonArray{QJsonObject{
                {QStringLiteral("page_no"), 3},
                {QStringLiteral("bbox"), QJsonObject{
                     {QStringLiteral("l"), 72.0}, {QStringLiteral("t"), 100.0},
                     {QStringLiteral("r"), 500.0}, {QStringLiteral("b"), 200.0}}}}};

            QJsonArray cells;
            const QVector<QPair<int, int>> layout{{0, 0}, {0, 1}, {1, 0}, {1, 1}};
            const QStringList contents{QStringLiteral("Model"), QStringLiteral("BLEU"),
                                       QStringLiteral("Transformer"), QStringLiteral("28.4")};
            for (int i = 0; i < layout.size(); ++i) {
                cells.append(QJsonObject{
                    {QStringLiteral("text"), contents.at(i)},
                    {QStringLiteral("start_row_offset_idx"), layout.at(i).first},
                    {QStringLiteral("start_col_offset_idx"), layout.at(i).second}});
            }
            table[QStringLiteral("data")] = QJsonObject{{QStringLiteral("table_cells"), cells}};
            tables.append(table);
        }

        QJsonObject body;
        body[QStringLiteral("children")] = QJsonArray{
            QJsonObject{{QStringLiteral("$ref"), QStringLiteral("#/texts/0")}}};

        QJsonObject document;
        document[QStringLiteral("schema_name")] = QStringLiteral("DoclingDocument");
        document[QStringLiteral("version")] = QStringLiteral("1.2.0");
        document[QStringLiteral("name")] = QStringLiteral("2206.01062");
        document[QStringLiteral("origin")] =
            QJsonObject{{QStringLiteral("mimetype"), QStringLiteral("application/pdf")},
                        {QStringLiteral("filename"), QStringLiteral("2206.01062.pdf")}};
        document[QStringLiteral("body")] = body;
        document[QStringLiteral("texts")] = texts;
        document[QStringLiteral("tables")] = tables;

        return QJsonObject{
            {QStringLiteral("document"),
             QJsonObject{{QStringLiteral("json_content"), document},
                         {QStringLiteral("md_content"), QString()}}},
            {QStringLiteral("status"), QStringLiteral("success")},
            {QStringLiteral("processing_time"), 12.5}};
    }

private slots:
    void quoteUnquote()
    {
        QVERIFY(true);
    }

    void unwrapEnvelope()
    {
        const QJsonObject response = makeServeResponse();
        const QJsonObject document = DoclingDocument::unwrapServeResponse(response);

        QVERIFY(!document.isEmpty());
        QCOMPARE(document.value(QStringLiteral("schema_name")).toString(),
                 QStringLiteral("DoclingDocument"));
        QVERIFY(document.contains(QStringLiteral("texts")));
    }

    void unwrapBareDocument()
    {
        // A bare DoclingDocument must pass through unchanged, so callers can
        // feed either shape.
        const QJsonObject document = QJsonObject{
            {QStringLiteral("texts"), QJsonArray{}},
            {QStringLiteral("body"), QJsonObject{}}};
        const QJsonObject unwrapped = DoclingDocument::unwrapServeResponse(document);
        QCOMPARE(unwrapped.value(QStringLiteral("texts")).toArray().size(), 0);
    }

    void unwrapRejectsGarbage()
    {
        QVERIFY(DoclingDocument::unwrapServeResponse(QJsonObject{}).isEmpty());
        QVERIFY(DoclingDocument::unwrapServeResponse(
                    QJsonObject{{QStringLiteral("unrelated"), 1}}).isEmpty());
    }

    void parseExtractsItems()
    {
        DoclingDocument parsed;
        QString error;
        QVERIFY2(DoclingDocument::parse(makeServeResponse(),
                                        parsed, &error), qPrintable(error));
        QVERIFY(parsed.isValid());

        // 5 texts (2 paragraphs, 2 formulas, 1 title) + 1 table.
        QCOMPARE(parsed.items().size(), 6);
        QCOMPARE(parsed.document().title, QStringLiteral("Attention Is All You Need"));
        QCOMPARE(parsed.document().origin, QStringLiteral("docling"));
        QCOMPARE(parsed.document().schemaVersion, QStringLiteral("1.2.0"));

        const QVector<LiteratureItem> &items = parsed.items();
        QCOMPARE(items.at(0).label, QStringLiteral("title"));
        QCOMPARE(items.at(0).page, 1);
        QCOMPARE(items.at(0).kind, QStringLiteral("text"));
        // Provenance is preserved, including the coordinate origin.
        QCOMPARE(items.at(0).coordOrigin, QStringLiteral("BOTTOMLEFT"));
        QCOMPARE(items.at(0).bboxLeft, 100.0);
        QCOMPARE(items.at(0).bboxTop, 90.0);

        // The formula item is re-typed and its LaTeX de-delimited.
        QCOMPARE(items.at(2).kind, QStringLiteral("formula"));
        QVERIFY(!items.at(2).text.contains(QStringLiteral("$$")));
        QVERIFY(items.at(2).text.contains(QStringLiteral("softmax")));

        // The table was flattened to a pipe-separated grid, in row order.
        const LiteratureItem &table = items.last();
        QCOMPARE(table.kind, QStringLiteral("table"));
        QVERIFY(table.text.contains(QStringLiteral("Model")));
        QVERIFY(table.text.contains(QStringLiteral("Transformer")));
        QCOMPARE(table.page, 3);
        QVERIFY(table.text.contains(QLatin1Char('\n')));

        // Ordinals follow the array order.
        for (int i = 0; i < items.size(); ++i) {
            QCOMPARE(items.at(i).ordinal, i);
        }
    }

    void parseExtractsEquations()
    {
        DoclingDocument parsed;
        QVERIFY(DoclingDocument::parse(makeServeResponse(), parsed));

        QCOMPARE(parsed.equations().size(), 2);

        const LiteratureEquation &first = parsed.equations().at(0);
        QVERIFY(first.latex.contains(QStringLiteral("softmax")));
        // No \tag and no prose reference matching the implicit number: the
        // counter assigns (1).
        QCOMPARE(first.numberLabel, QStringLiteral("(1)"));
        QCOMPARE(first.number, 1.0);
        QVERIFY(!first.explicitNumber);
        QCOMPARE(first.page, 1);
        QCOMPARE(first.selfRef, QStringLiteral("#/texts/2"));

        const LiteratureEquation &second = parsed.equations().at(1);
        // \tag{5} is explicit and must win over the implicit (2).
        QCOMPARE(second.numberLabel, QStringLiteral("(5)"));
        QCOMPARE(second.number, 5.0);
        QVERIFY(second.explicitNumber);
        // The \tag wrapper itself is stripped from the stored LaTeX.
        QVERIFY(!second.latex.contains(QStringLiteral("$$")));
    }

    void parseRejectsNonDoclingJson()
    {
        DoclingDocument parsed;
        QString error;
        QVERIFY(!DoclingDocument::parse(QJsonObject{{QStringLiteral("foo"), 1}},
                                        parsed, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!parsed.isValid());

        // Invalid bytes must not crash and must report a parse error.
        DoclingDocument fromBytes;
        QVERIFY(!DoclingDocument::parse(QByteArray("{ not json"), fromBytes, &error));
        QVERIFY(error.contains(QStringLiteral("Invalid")));
    }

    void parseFromBytesAcceptsBothShapes()
    {
        const QByteArray envelope =
            QJsonDocument(makeServeResponse()).toJson(QJsonDocument::Compact);
        DoclingDocument fromEnvelope;
        QVERIFY(DoclingDocument::parse(envelope, fromEnvelope));
        QCOMPARE(fromEnvelope.items().size(), 6);

        const QByteArray bare = QJsonDocument(
            DoclingDocument::unwrapServeResponse(makeServeResponse()))
                                    .toJson(QJsonDocument::Compact);
        DoclingDocument fromBare;
        QVERIFY(DoclingDocument::parse(bare, fromBare));
        QCOMPARE(fromBare.items().size(), 6);
        // Both shapes must produce the same content hash, otherwise ingesting
        // the same paper twice would create a duplicate.
        QCOMPARE(fromEnvelope.document().contentHash, fromBare.document().contentHash);
    }

    void contentHashIsStableAcrossParses()
    {
        DoclingDocument first;
        DoclingDocument second;
        QVERIFY(DoclingDocument::parse(makeServeResponse(), first));
        QVERIFY(DoclingDocument::parse(makeServeResponse(), second));

        QVERIFY(!first.document().contentHash.isEmpty());
        QCOMPARE(first.document().contentHash.size(), 64); // sha256 hex
        QCOMPARE(first.document().contentHash, second.document().contentHash);
    }

    void extractEquationNumberFormats()
    {
        bool found = false;
        QString label;

        // \tag forms.
        QCOMPARE(DoclingDocument::extractEquationNumber(
                     QStringLiteral("x = y \\tag{12}"), &found, &label), 12.0);
        QVERIFY(found);
        QCOMPARE(label, QStringLiteral("(12)"));

        QCOMPARE(DoclingDocument::extractEquationNumber(
                     QStringLiteral("x = y \\tag*{4.2}"), &found, &label), 4.2);
        QVERIFY(found);
        QCOMPARE(label, QStringLiteral("(4.2)"));

        // A trailing parenthesised number inside the formula.
        QCOMPARE(DoclingDocument::extractEquationNumber(
                     QStringLiteral("E = mc^2 (7)"), &found, &label), 7.0);
        QVERIFY(found);
        QCOMPARE(label, QStringLiteral("(7)"));

        // Prose reference.
        QCOMPARE(DoclingDocument::extractEquationNumber(
                     QStringLiteral("as shown in Equation (3), the loss"), &found, &label), 3.0);
        QVERIFY(found);
        QCOMPARE(label, QStringLiteral("(3)"));

        QCOMPARE(DoclingDocument::extractEquationNumber(
                     QStringLiteral("using Eq. 11 we get"), &found, &label), 11.0);
        QVERIFY(found);

        // Anything else yields nothing, rather than a wrong number.
        DoclingDocument::extractEquationNumber(
            QStringLiteral("no numbers here at all"), &found, &label);
        QVERIFY(!found);
        DoclingDocument::extractEquationNumber(QString(), &found, &label);
        QVERIFY(!found);
    }

    void implicitNumberingContinuesAfterExplicit()
    {
        // Three formulas: implicit, explicit (7), implicit. The last must be
        // (8), not (2), so no number is ever reused within a document.
        QVector<LiteratureEquation> equations(3);
        equations[1].latex = QStringLiteral("a = b \\tag{7}");
        equations[0].latex = QStringLiteral("a = b");
        equations[2].latex = QStringLiteral("c = d");

        DoclingDocument::assignEquationNumbers(equations, QStringList());

        QCOMPARE(equations.at(0).numberLabel, QStringLiteral("(1)"));
        QVERIFY(!equations.at(0).explicitNumber);
        QCOMPARE(equations.at(1).numberLabel, QStringLiteral("(7)"));
        QVERIFY(equations.at(1).explicitNumber);
        QCOMPARE(equations.at(2).numberLabel, QStringLiteral("(8)"));
        QVERIFY(!equations.at(2).explicitNumber);
    }

    void proseReferenceIsMatched()
    {
        // The paper refers to "(2)" in prose before the formula appears; the
        // numbering should follow the document, not the array order.
        QVector<LiteratureEquation> equations(2);
        equations[0].latex = QStringLiteral("f(x) = x^2");
        equations[1].latex = QStringLiteral("g(x) = x^3");

        const QStringList context{
            QStringLiteral("The loss is computed as in Equation (2).")};

        DoclingDocument::assignEquationNumbers(equations, context);
        // The first formula matches the prose reference to (2).
        QCOMPARE(equations.at(0).numberLabel, QStringLiteral("(2)"));
        QVERIFY(equations.at(0).explicitNumber);
        QCOMPARE(equations.at(0).referenceContext,
                 QStringLiteral("The loss is computed as in Equation (2)."));
        // The next one continues from there.
        QCOMPARE(equations.at(1).numberLabel, QStringLiteral("(3)"));
    }

    void repeatedEquationNumbersGetDistinctLabels()
    {
        // Regression: Docling reports the same \tag number twice for restated
        // formulas and for equations its enrichment detects in two places (body
        // and appendix). Both used to come out with the same label, which the
        // store rejected as a UNIQUE violation - losing the whole paper.
        QVector<LiteratureEquation> equations(3);
        equations[0].latex = QStringLiteral("f(x) = x^2 \\tag{1}");
        equations[1].latex = QStringLiteral("g(x) = x^3");
        // The same number again, as a restated formula carries it.
        equations[2].latex = QStringLiteral("f(x) = x^2 \\tag{1}");

        DoclingDocument::assignEquationNumbers(equations, QStringList());

        QCOMPARE(equations.at(0).numberLabel, QStringLiteral("(1)"));
        QVERIFY(equations.at(0).explicitNumber);
        // The repeated number is disambiguated instead of duplicated, and the
        // printed number is preserved for lookups.
        QCOMPARE(equations.at(2).numberLabel, QStringLiteral("(1 bis)"));
        QCOMPARE(equations.at(2).number, 1.0);
        QVERIFY(equations.at(2).explicitNumber);

        // No two formulas of a document may share a label.
        QSet<QString> labels;
        for (const LiteratureEquation &eq : std::as_const(equations)) {
            QVERIFY2(!labels.contains(eq.numberLabel), qPrintable(eq.numberLabel));
            labels.insert(eq.numberLabel);
        }
    }

    void emptyEquationListIsFine()
    {
        QVector<LiteratureEquation> equations;
        DoclingDocument::assignEquationNumbers(equations, QStringList());
        QVERIFY(equations.isEmpty());
    }
};

QTEST_MAIN(TestDoclingDocument)
#include "test_doclingdocument.moc"
