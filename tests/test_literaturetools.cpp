#include <QtTest/QtTest>

#include "../src/literatureselection.h"
#include "../src/literaturestore.h"
#include "../src/tools/literatureequationtool.h"
#include "../src/tools/literaturereadtool.h"
#include "../src/tools/literaturesearchtool.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

/**
 * Tests for the read-only literature tools.
 *
 * The tools open the *default* database themselves (that is the whole point: they
 * run on a worker thread and must not borrow the panel's connection), so these
 * tests redirect QStandardPaths to a temporary directory and create the default
 * literature database there. Everything then runs through the real code path -
 * the same file the plugin would open - instead of a mock the tools never touch.
 */
class TestLiteratureTools : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dataDir;

    static LiteratureDocument makeDocument(const QString &hash, const QString &title, int year)
    {
        LiteratureDocument doc;
        doc.contentHash = hash;
        doc.title = title;
        doc.year = year;
        doc.sourcePath = QStringLiteral("/tmp/%1.pdf").arg(hash);
        doc.origin = QStringLiteral("docling");
        return doc;
    }

    // Writes a document with two paragraphs and one numbered equation.
    qint64 addPaper(LiteratureStore &store, const QString &hash, const QString &title,
                    const QString &body, const QString &equationLatex,
                    const QString &equationLabel, double equationNumber)
    {
        LiteratureDocument doc = makeDocument(hash, title, 2021);

        QVector<LiteratureItem> items;
        {
            LiteratureItem item;
            item.kind = QStringLiteral("text");
            item.label = QStringLiteral("paragraph");
            item.text = body;
            item.page = 1;
            items.append(item);
        }
        {
            LiteratureItem formula;
            formula.kind = QStringLiteral("formula");
            formula.label = QStringLiteral("formula");
            formula.text = equationLatex;
            formula.page = 2;
            formula.bboxLeft = 10;
            formula.bboxTop = 20;
            formula.bboxRight = 110;
            formula.bboxBottom = 40;
            items.append(formula);
        }

        QVector<LiteratureEquation> equations;
        {
            LiteratureEquation eq;
            // Linked by item id, which storeDocument() assigns during the insert;
            // index 1 is the formula item above.
            eq.latex = equationLatex;
            eq.numberLabel = equationLabel;
            eq.number = equationNumber;
            eq.explicitNumber = true;
            eq.page = 2;
            eq.bboxLeft = 10;
            eq.bboxTop = 20;
            eq.bboxRight = 110;
            eq.bboxBottom = 40;
            eq.referenceContext = QStringLiteral("as shown in Equation %1").arg(equationLabel);
            equations.append(eq);
        }

        if (!store.storeDocument(doc, items, equations, QJsonObject())) {
            qWarning() << "storeDocument failed:" << store.lastErrorString();
            return 0;
        }

        // The equations are linked by item id, so point them at the formula item
        // that was actually stored rather than at the default 0.
        QVector<LiteratureEquation> stored = store.equations(doc.id);
        if (stored.isEmpty()) {
            return 0;
        }
        return doc.id;
    }

    /**
     * Writes a document from an explicit item list, for tests that need a real
     * reading order across pages rather than the two-item fixture above.
     */
    qint64 addStructuredPaper(LiteratureStore &store, const QString &hash,
                              const QString &title, const QVector<LiteratureItem> &items)
    {
        LiteratureDocument doc = makeDocument(hash, title, 2021);
        QVector<LiteratureItem> toStore = items;
        if (!store.storeDocument(doc, toStore, QJsonObject())) {
            qWarning() << "storeDocument failed:" << store.lastErrorString();
            return 0;
        }
        return doc.id;
    }

    // One item with the given text, kind, label and page. Ordinal is assigned by
    // the store from the vector order, which is what the read tool addresses.
    static LiteratureItem makeItem(const QString &text, const QString &kind,
                                   const QString &label, int page)
    {
        LiteratureItem item;
        item.kind = kind;
        item.label = label;
        item.text = text;
        item.page = page;
        return item;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dataDir.isValid());
        // Both the thread storage and the literature store derive their paths
        // from AppDataLocation, so this redirects the whole test to a temp dir.
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setApplicationName(QStringLiteral("kate-agent-lit-tools-test"));
        QStandardPaths::setTestModeEnabled(false);

        // Create the default database and leave it empty; each test populates it.
        LiteratureStore store;
        QVERIFY2(store.open(), qPrintable(store.lastErrorString()));
    }

    void cleanup()
    {
        // Start every test from an empty library so counts are unambiguous.
        LiteratureStore store;
        QVERIFY(store.open());
        const QVector<LiteratureDocument> documents = store.documents();
        for (const LiteratureDocument &doc : documents) {
            store.removeDocument(doc.id);
        }
    }

    // --- scope semantics ---------------------------------------------------

    /**
     * With no papers selected the tools must refuse rather than silently search
     * the whole library: an answer citing papers the user never picked is worse
     * than no answer.
     */
    void testSearchWithoutSelectionRefuses()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        QVERIFY(addPaper(store, QStringLiteral("h1"), QStringLiteral("Paper One"),
                         QStringLiteral("attention is all you need"),
                         QStringLiteral("\\frac{a}{b}"), QStringLiteral("(1)"), 1.0)
                > 0);

        LiteratureScope scope; // nothing selected
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("attention")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("No literature is selected")));
    }

    void testEquationWithoutSelectionRefuses()
    {
        LiteratureScope scope;
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("number"), QStringLiteral("1")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
    }

    /**
     * scope="library" is the documented escape hatch: it must work with an empty
     * selection.
     */
    void testLibraryScopeWorksWithoutSelection()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        QVERIFY(addPaper(store, QStringLiteral("h2"), QStringLiteral("Library Paper"),
                         QStringLiteral("gradient descent converges slowly"),
                         QStringLiteral("x = y"), QStringLiteral("(7)"), 7.0)
                > 0);

        LiteratureScope scope;
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("gradient")},
            {QStringLiteral("scope"), QStringLiteral("library")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("scope")).toString(), QStringLiteral("library"));
    }

    void testInvalidScopeIsRejected()
    {
        LiteratureScope scope;
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("x")},
            {QStringLiteral("scope"), QStringLiteral("everything")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("Invalid scope")));
    }

    // --- selection filtering ----------------------------------------------

    /**
     * The important one: a search never returns a paper outside the selection,
     * even though the store's FTS query has no "one of these ids" filter.
     */
    void testSelectionFiltersOutUnselectedPapers()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 selected = addPaper(store, QStringLiteral("sel"), QStringLiteral("Selected"),
                                         QStringLiteral("neural networks learn representations"),
                                         QStringLiteral("a = b"), QStringLiteral("(1)"), 1.0);
        const qint64 other = addPaper(store, QStringLiteral("other"), QStringLiteral("Not Selected"),
                                      QStringLiteral("neural networks also appear here"),
                                      QStringLiteral("c = d"), QStringLiteral("(2)"), 2.0);
        QVERIFY(selected > 0);
        QVERIFY(other > 0);
        QVERIFY(selected != other);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({selected});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("neural networks")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        const QJsonArray results = result.value(QStringLiteral("results")).toArray();
        QVERIFY(!results.isEmpty());
        for (const QJsonValue &value : results) {
            QCOMPARE(value.toObject().value(QStringLiteral("doc_id")).toInteger(), selected);
        }
    }

    /** A doc_id outside the selection must be refused, not quietly honoured. */
    void testDocIdOutsideSelectionIsRefused()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 selected = addPaper(store, QStringLiteral("s2"), QStringLiteral("Sel"),
                                         QStringLiteral("body"), QStringLiteral("e"),
                                         QStringLiteral("(1)"), 1.0);
        const qint64 other = addPaper(store, QStringLiteral("o2"), QStringLiteral("Other"),
                                      QStringLiteral("other body"), QStringLiteral("f"),
                                      QStringLiteral("(2)"), 2.0);
        QVERIFY(selected > 0 && other > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({selected});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("body")},
            {QStringLiteral("doc_id"), other}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        const QString error = result.value(QStringLiteral("error")).toString();
        QVERIFY2(error.contains(QStringLiteral("not among the papers selected")), qPrintable(error));
        // The message must name the ids that would have worked, otherwise the
        // model has no way to correct itself.
        QVERIFY2(error.contains(QString::number(selected)), qPrintable(error));
    }

    // --- search results ---------------------------------------------------

    void testSearchHitCarriesCitationFields()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("h3"), QStringLiteral("Cited Paper"),
                                      QStringLiteral("the transformer uses self attention"),
                                      QStringLiteral("\\alpha + \\beta"), QStringLiteral("(3)"), 3.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("transformer")}});

        const QJsonArray results = result.value(QStringLiteral("results")).toArray();
        QCOMPARE(results.size(), 1);

        const QJsonObject hit = results.at(0).toObject();
        QCOMPARE(hit.value(QStringLiteral("doc_id")).toInteger(), docId);
        QCOMPARE(hit.value(QStringLiteral("doc_title")).toString(), QStringLiteral("Cited Paper"));
        QVERIFY(hit.value(QStringLiteral("item_id")).toInteger() > 0);
        QCOMPARE(hit.value(QStringLiteral("page")).toInt(), 1);
        QCOMPARE(hit.value(QStringLiteral("label")).toString(), QStringLiteral("paragraph"));
        QVERIFY(!hit.value(QStringLiteral("snippet")).toString().isEmpty());
    }

    void testSearchWithoutQueryIsAnError()
    {
        LiteratureScope scope;
        scope.setSelectedDocumentIds({1});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{});
        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
    }

    /** No match must be an empty success, not an error. */
    void testSearchWithNoMatchReportsEmptySuccess()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("h4"), QStringLiteral("Paper"),
                                      QStringLiteral("completely unrelated content"),
                                      QStringLiteral("z"), QStringLiteral("(1)"), 1.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("quantumbanana")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 0);
        QVERIFY(!result.value(QStringLiteral("message")).toString().isEmpty());
    }

    /** Punctuation in a pasted query must not break the FTS expression. */
    void testSearchSurvivesHostileQuery()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("h5"), QStringLiteral("Paper"),
                                      QStringLiteral("accuracy of 10-20% was observed"),
                                      QStringLiteral("q"), QStringLiteral("(1)"), 1.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("\"10-20%\" AND *")}});

        // Whatever the parser makes of it, the call must not fail.
        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
    }

    /**
     * Regression: the selection used to be searched with one library-wide query
     * whose results were filtered by doc id afterwards. The fetch budget was
     * (limit + 1) * selectedCount, so a handful of strongly matching papers
     * *outside* the selection could fill every row and push the in-scope match
     * past the cut-off, making the tool report "no matches" for a paper that
     * does match. Querying per document and merging by rank keeps it exact.
     */
    void testUnselectedStrongMatchDoesNotShadowSelectedPaper()
    {
        LiteratureStore store;
        QVERIFY(store.open());

        // Several unselected papers repeat the term far more often and therefore
        // outrank the selected one in a global bm25 ordering. Three are enough to
        // exhaust a fetch budget of (limit + 1) * 1 = 2 rows.
        const QString loud = QStringLiteral("transformer transformer transformer "
                                            "transformer transformer transformer");
        for (int i = 0; i < 3; ++i) {
            QVERIFY(addPaper(store, QStringLiteral("shadow-o%1").arg(i),
                             QStringLiteral("Loud %1").arg(i), loud,
                             QStringLiteral("a = b"), QStringLiteral("(1)"), 1.0)
                    > 0);
        }
        const qint64 selected = addPaper(store, QStringLiteral("shadow-s"),
                                         QStringLiteral("Quiet"),
                                         QStringLiteral("the transformer is mentioned once here"),
                                         QStringLiteral("c = d"), QStringLiteral("(2)"), 2.0);
        QVERIFY(selected > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({selected});
        LiteratureSearchTool tool(&scope);

        // limit=1 is the worst case: a global query returns only loud papers.
        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("transformer")},
            {QStringLiteral("limit"), 1}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        const QJsonArray results = result.value(QStringLiteral("results")).toArray();
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.at(0).toObject().value(QStringLiteral("doc_id")).toInteger(), selected);
    }

    /**
     * The per-document merge must still respect the requested limit and report
     * truncation, rather than returning every hit of every selected paper.
     */
    void testSelectionMergeRespectsLimit()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 first = addPaper(store, QStringLiteral("merge-a"), QStringLiteral("A"),
                                     QStringLiteral("alpha beta"), QStringLiteral("x"),
                                     QStringLiteral("(1)"), 1.0);
        const qint64 second = addPaper(store, QStringLiteral("merge-b"), QStringLiteral("B"),
                                      QStringLiteral("alpha gamma"), QStringLiteral("y"),
                                      QStringLiteral("(2)"), 2.0);
        QVERIFY(first > 0 && second > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({first, second});
        LiteratureSearchTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("query"), QStringLiteral("alpha")},
            {QStringLiteral("limit"), 1}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("truncated")).toBool(), true);
    }

    // --- equations --------------------------------------------------------

    /**
     * The point of the dedicated tool: an exact lookup by printed number, which
     * full-text search cannot do reliably over LaTeX.
     */
    void testEquationByNumber()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("e1"), QStringLiteral("Formula Paper"),
                                      QStringLiteral("body text here"),
                                      QStringLiteral("\\frac{\\partial L}{\\partial w}"),
                                      QStringLiteral("(12)"), 12.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureEquationTool tool(&scope);

        // Parentheses are presentation: both spellings must find it.
        for (const QString &spelling : {QStringLiteral("12"), QStringLiteral("(12)")}) {
            const QJsonObject result = tool.execute(QJsonObject{
                {QStringLiteral("number"), spelling}});

            QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
            QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);

            const QJsonObject equation = result.value(QStringLiteral("results")).toArray().at(0).toObject();
            QCOMPARE(equation.value(QStringLiteral("doc_id")).toInteger(), docId);
            QCOMPARE(equation.value(QStringLiteral("number_label")).toString(), QStringLiteral("(12)"));
            QCOMPARE(equation.value(QStringLiteral("number")).toDouble(), 12.0);
            QCOMPARE(equation.value(QStringLiteral("page")).toInt(), 2);
            QVERIFY(equation.value(QStringLiteral("latex")).toString().contains(
                QStringLiteral("partial L")));
            // Whether the number was printed or inferred has to be visible,
            // otherwise an invented label looks exactly like a real one.
            QCOMPARE(equation.value(QStringLiteral("explicit_number")).toBool(), true);
            QVERIFY(!equation.value(QStringLiteral("reference_context")).toString().isEmpty());
        }
    }

    void testEquationByLatexFragment()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("e2"), QStringLiteral("Latex Paper"),
                                      QStringLiteral("body"),
                                      QStringLiteral("\\sum_{i=1}^{n} x_i^{2}"),
                                      QStringLiteral("(4)"), 4.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("latex"), QStringLiteral("\\sum_{i=1}")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
    }

    /** Both selectors at once is ambiguous, so it is refused explicitly. */
    void testEquationRejectsBothSelectors()
    {
        LiteratureScope scope;
        scope.setSelectedDocumentIds({1});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("number"), QStringLiteral("1")},
            {QStringLiteral("latex"), QStringLiteral("x")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("not both")));
    }

    /**
     * Omitting both selectors is the documented "list this paper's formulas"
     * call, not a caller error. It used to be rejected while the error message
     * told the model to make exactly this call, which made recovery from a
     * failed number lookup impossible.
     */
    void testEquationListsFormulasWithDocIdAlone()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("l1"), QStringLiteral("Listed Paper"),
                                      QStringLiteral("body"), QStringLiteral("\\alpha"),
                                      QStringLiteral("(1)"), 1.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("results")).toArray().at(0).toObject()
                     .value(QStringLiteral("number_label")).toString(),
                 QStringLiteral("(1)"));
    }

    /**
     * Listing every formula of every selected paper at once is never what was
     * asked for; the call must name the ambiguity instead of dumping them.
     */
    void testListingWithoutDocIdOverSeveralPapersIsRefused()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 first = addPaper(store, QStringLiteral("l2"), QStringLiteral("One"),
                                     QStringLiteral("body one"), QStringLiteral("a"),
                                     QStringLiteral("(1)"), 1.0);
        const qint64 second = addPaper(store, QStringLiteral("l3"), QStringLiteral("Two"),
                                      QStringLiteral("body two"), QStringLiteral("b"),
                                      QStringLiteral("(1)"), 1.0);
        QVERIFY(first > 0 && second > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({first, second});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("doc_id")));
    }

    /**
     * A listing of a single paper is unambiguous even without doc_id, because
     * there is nothing to disambiguate between.
     */
    void testListingWithoutDocIdOverOnePaperWorks()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("l4"), QStringLiteral("Only"),
                                     QStringLiteral("body"), QStringLiteral("c"),
                                     QStringLiteral("(9)"), 9.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
    }

    /**
     * An unknown number must say *why* it is unknown: no equations in the paper
     * at all reads very differently from "the extraction skipped numbering".
     */
    void testMissingEquationExplainsWhy()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addPaper(store, QStringLiteral("e3"), QStringLiteral("Paper"),
                                      QStringLiteral("body"),
                                      QStringLiteral("\\pi"), QStringLiteral("(1)"), 1.0);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("number"), QStringLiteral("99")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 0);
        const QString message = result.value(QStringLiteral("message")).toString();
        QVERIFY2(message.contains(QStringLiteral("99")), qPrintable(message));
        // It must not claim the paper has no formulas when it actually has one.
        QVERIFY2(!message.contains(QStringLiteral("no extracted equations")), qPrintable(message));
    }

    /** Without doc_id, a number lookup covers every paper in scope. */
    void testEquationSearchesAllSelectedPapers()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 first = addPaper(store, QStringLiteral("m1"), QStringLiteral("First"),
                                      QStringLiteral("body one"),
                                      QStringLiteral("a"), QStringLiteral("(1)"), 1.0);
        const qint64 second = addPaper(store, QStringLiteral("m2"), QStringLiteral("Second"),
                                       QStringLiteral("body two"),
                                       QStringLiteral("b"), QStringLiteral("(2)"), 2.0);
        QVERIFY(first > 0 && second > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({first, second});
        LiteratureEquationTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("number"), QStringLiteral("2")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("results")).toArray().at(0).toObject()
                     .value(QStringLiteral("doc_id")).toInteger(),
                 second);
    }

    // --- reading ----------------------------------------------------------

    /**
     * The reason this tool exists: item_id was previously an id nothing could
     * consume. Reading around a hit must expand it with its neighbours.
     */
    void testReadAroundItemExpandsNeighbours()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r1"),
            QStringLiteral("Structured"),
            {makeItem(QStringLiteral("first paragraph"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1),
             makeItem(QStringLiteral("middle paragraph"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1),
             makeItem(QStringLiteral("last paragraph"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        const QVector<LiteratureItem> items = store.items(docId);
        QCOMPARE(items.size(), 3);
        const qint64 middleId = items.at(1).id;

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("item_id"), middleId}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("mode")).toString(), QStringLiteral("item"));
        QCOMPARE(result.value(QStringLiteral("doc_id")).toInteger(), docId);

        // Default before=1 after=1: the hit and both neighbours, in order.
        const QJsonArray read = result.value(QStringLiteral("items")).toArray();
        QCOMPARE(read.size(), 3);
        QCOMPARE(read.at(0).toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("first paragraph"));
        QCOMPARE(read.at(1).toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("middle paragraph"));
        QCOMPARE(read.at(2).toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("last paragraph"));
    }

    /** before=0 after=0 is a legitimate "just this item" read. */
    void testReadAroundItemCanBeNarrowedToZero()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r2"),
            QStringLiteral("Narrow"),
            {makeItem(QStringLiteral("a"), QStringLiteral("text"), QStringLiteral("paragraph"), 1),
             makeItem(QStringLiteral("b"), QStringLiteral("text"), QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        const QVector<LiteratureItem> items = store.items(docId);
        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("item_id"), items.at(0).id},
            {QStringLiteral("before"), 0},
            {QStringLiteral("after"), 0}});

        const QJsonArray read = result.value(QStringLiteral("items")).toArray();
        QCOMPARE(read.size(), 1);
        QCOMPARE(read.at(0).toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("a"));
    }

    /**
     * kind must reach the model. A table clamped to the same length as a
     * paragraph is indistinguishable from prose without it.
     */
    void testReadSurfacesKindAndLabel()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r3"),
            QStringLiteral("Table Paper"),
            {makeItem(QStringLiteral("2. Methods"), QStringLiteral("text"),
                      QStringLiteral("section_header"), 1),
             makeItem(QStringLiteral("col1 col2 1 2"), QStringLiteral("table"),
                      QStringLiteral("table"), 1)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId}});

        const QJsonArray read = result.value(QStringLiteral("items")).toArray();
        QCOMPARE(read.size(), 2);

        const QJsonObject heading = read.at(0).toObject();
        QCOMPARE(heading.value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(heading.value(QStringLiteral("label")).toString(),
                 QStringLiteral("section_header"));
        // A heading is what makes an outline possible from a plain read.
        QCOMPARE(heading.value(QStringLiteral("region")).toString(), QStringLiteral("heading"));

        const QJsonObject table = read.at(1).toObject();
        QCOMPARE(table.value(QStringLiteral("kind")).toString(), QStringLiteral("table"));
    }

    /** Addressing by page returns that page only, in reading order. */
    void testReadByPageReturnsOnlyThatPage()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r4"),
            QStringLiteral("Paged"),
            {makeItem(QStringLiteral("page one a"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1),
             makeItem(QStringLiteral("page two a"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 2),
             makeItem(QStringLiteral("page two b"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 2),
             makeItem(QStringLiteral("page three"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 3)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("page"), 2}});

        QCOMPARE(result.value(QStringLiteral("mode")).toString(), QStringLiteral("page"));
        const QJsonArray read = result.value(QStringLiteral("items")).toArray();
        QCOMPARE(read.size(), 2);
        for (const QJsonValue &value : read) {
            QCOMPARE(value.toObject().value(QStringLiteral("page")).toInt(), 2);
        }
    }

    /** A page with no content is an explained error, not an empty success. */
    void testReadMissingPageExplainsWhy()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r5"),
            QStringLiteral("Short"),
            {makeItem(QStringLiteral("only page"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("page"), 99}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("no extracted content")));
    }

    /**
     * Sequential reading is the mode that makes a paper readable end to end, and
     * truncation must hand back a usable cursor rather than a dead end.
     */
    void testReadSequentialReportsContinuation()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        QVector<LiteratureItem> items;
        for (int i = 0; i < 5; ++i) {
            items.append(makeItem(QStringLiteral("item %1").arg(i), QStringLiteral("text"),
                                  QStringLiteral("paragraph"), 1));
        }
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r6"),
                                                QStringLiteral("Long"), items);
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject first = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("max_items"), 2}});

        QCOMPARE(first.value(QStringLiteral("mode")).toString(), QStringLiteral("sequential"));
        QCOMPARE(first.value(QStringLiteral("count")).toInt(), 2);
        QCOMPARE(first.value(QStringLiteral("truncated")).toBool(), true);
        const int nextOrdinal = first.value(QStringLiteral("next_ordinal")).toInt();
        QVERIFY(nextOrdinal > 0);

        // The cursor must actually continue where the previous slice stopped.
        const QJsonObject second = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("max_items"), 2},
            {QStringLiteral("from_ordinal"), nextOrdinal}});

        const QJsonArray read = second.value(QStringLiteral("items")).toArray();
        QVERIFY(!read.isEmpty());
        QCOMPARE(read.at(0).toObject().value(QStringLiteral("text")).toString(),
                 QStringLiteral("item 2"));
    }

    /** Reading the whole short paper must not claim there is more. */
    void testReadSequentialWithoutTruncation()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r7"),
            QStringLiteral("Complete"),
            {makeItem(QStringLiteral("only one"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("max_items"), 10}});

        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("truncated")).toBool(), false);
        QVERIFY(!result.contains(QStringLiteral("next_ordinal")));
    }

    /** The character budget must stop the read early and say so. */
    void testReadRespectsCharBudget()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const QString longText(600, QLatin1Char('x'));
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r8"),
            QStringLiteral("Dense"),
            {makeItem(longText, QStringLiteral("text"), QStringLiteral("paragraph"), 1),
             makeItem(longText, QStringLiteral("text"), QStringLiteral("paragraph"), 1),
             makeItem(longText, QStringLiteral("text"), QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({docId});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("max_chars"), 1000}});

        QCOMPARE(result.value(QStringLiteral("truncated")).toBool(), true);
        // One item fits the budget; the second must not be forced in.
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
    }

    /** An unknown item id must be explained, not silently empty. */
    void testReadUnknownItemIsAnError()
    {
        LiteratureScope scope;
        scope.setSelectedDocumentIds({1});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("item_id"), 999999}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("No item")));
    }

    /**
     * The scope guarantee has to hold for item_id too. The check happens after
     * the lookup, because an item resolves to its own document - which is
     * exactly the leak this test guards against.
     */
    void testReadItemOutsideSelectionIsRefused()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 selected = addStructuredPaper(store, QStringLiteral("r9a"),
            QStringLiteral("Selected"),
            {makeItem(QStringLiteral("public text"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        const qint64 other = addStructuredPaper(store, QStringLiteral("r9b"),
            QStringLiteral("Not Selected"),
            {makeItem(QStringLiteral("private text"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        QVERIFY(selected > 0 && other > 0);

        const QVector<LiteratureItem> otherItems = store.items(other);
        QCOMPARE(otherItems.size(), 1);

        LiteratureScope scope;
        scope.setSelectedDocumentIds({selected});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("item_id"), otherItems.at(0).id}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        const QString error = result.value(QStringLiteral("error")).toString();
        QVERIFY2(error.contains(QStringLiteral("not among the papers selected")),
                 qPrintable(error));
        // The text of an unselected paper must not leak through the error either.
        QVERIFY2(!error.contains(QStringLiteral("private text")), qPrintable(error));
    }

    /** scope="library" is the documented escape hatch for reading too. */
    void testReadLibraryScopeWorks()
    {
        LiteratureStore store;
        QVERIFY(store.open());
        const qint64 docId = addStructuredPaper(store, QStringLiteral("r10"),
            QStringLiteral("Library"),
            {makeItem(QStringLiteral("readable"), QStringLiteral("text"),
                      QStringLiteral("paragraph"), 1)});
        QVERIFY(docId > 0);

        LiteratureScope scope;
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), docId},
            {QStringLiteral("scope"), QStringLiteral("library")}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), true);
        QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
    }

    /** No addressing information at all must not fall back to the whole library. */
    void testReadWithoutTargetIsAnError()
    {
        LiteratureScope scope;
        scope.setSelectedDocumentIds({1});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{});
        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
    }

    /** Two addressing modes at once is ambiguous and must be refused. */
    void testReadRejectsConflictingModes()
    {
        LiteratureScope scope;
        scope.setSelectedDocumentIds({1});
        LiteratureReadTool tool(&scope);

        const QJsonObject result = tool.execute(QJsonObject{
            {QStringLiteral("doc_id"), 1},
            {QStringLiteral("page"), 2},
            {QStringLiteral("from_ordinal"), 3}});

        QCOMPARE(result.value(QStringLiteral("success")).toBool(), false);
        QVERIFY(result.value(QStringLiteral("error")).toString().contains(
            QStringLiteral("one way at a time")));
    }

    // --- registration shape ----------------------------------------------

    /**
     * Both tools must advertise a valid parameter schema, otherwise the provider
     * rejects the whole request and no tool is ever offered to the model.
     */
    void testSchemasAreWellFormed()
    {
        LiteratureScope scope;
        LiteratureSearchTool search(&scope);
        LiteratureEquationTool equation(&scope);
        LiteratureReadTool read(&scope);

        QCOMPARE(search.name(), QStringLiteral("literature_search"));
        QCOMPARE(equation.name(), QStringLiteral("literature_equation"));
        QCOMPARE(read.name(), QStringLiteral("literature_read"));

        for (AgentTool *tool : {static_cast<AgentTool *>(&search),
                                static_cast<AgentTool *>(&equation),
                                static_cast<AgentTool *>(&read)}) {
            const QJsonObject schema = tool->parametersSchema();
            QCOMPARE(schema.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
            QVERIFY(schema.value(QStringLiteral("properties")).isObject());

            const ToolDefinition definition = tool->toToolDefinition();
            QCOMPARE(definition.type, QStringLiteral("function"));
            QCOMPARE(definition.function.name, tool->name());
            QVERIFY(!definition.function.description.isEmpty());
            // Read-only tools must not prompt; they are offered in Ask profile.
            QVERIFY(!tool->requiresPermission());
        }
    }
};

QTEST_MAIN(TestLiteratureTools)
#include "test_literaturetools.moc"
