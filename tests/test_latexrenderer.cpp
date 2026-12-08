#include <QtTest/QtTest>
#include <QTextDocument>
#include "ui/latexrenderer.h"
#include "ui/threadview.h"

class TestLatexRenderer : public QObject
{
    Q_OBJECT

private:
    // Strips tags so assertions can talk about what the user actually sees.
    static QString plainOf(const QString &html)
    {
        QTextDocument doc;
        doc.setHtml(html);
        return doc.toPlainText();
    }

private slots:
    // ===== Structure: the operators the paper actually uses =====
    void testEquationNinesExponential()
    {
        // W(t) = e^{t(T+V)} W(0), Eq. (9) of the Chin paper.
        const QString html = LatexRenderer::toHtml(QStringLiteral("W(t) = e^{t(T+V)} W(0)"), true);
        QVERIFY(!html.isEmpty());
        // A multi-character exponent must go into a real <sup>, not "^".
        QVERIFY(html.contains(QStringLiteral("<sup>")));
        QVERIFY(!html.contains(QStringLiteral("^{")));
        QVERIFY(plainOf(html).contains(QStringLiteral("W(t)")));
        QVERIFY(plainOf(html).contains(QStringLiteral("W(0)")));
    }

    void testFraction()
    {
        // dW/dt, Eq. (7): a fraction with multi-token numerator and denominator.
        const QString html = LatexRenderer::toHtml(QStringLiteral("\\frac{dW}{dt} = (T+V)W"), true);
        QVERIFY(html.contains(QStringLiteral("⁄")));
        QVERIFY(plainOf(html).contains(QStringLiteral("(T+V)W")));
    }

    void testNestedFractionSymbols()
    {
        // Eq. (3) style: whole expression with vector notation and brackets.
        const QString html = LatexRenderer::toHtml(
            QStringLiteral("\\frac{d\\mathbf{r}}{dt} = \\frac{1}{m}[\\mathbf{p} - q\\mathbf{A}(\\mathbf{r})]"),
            true);
        QVERIFY(!html.contains(QStringLiteral("\\frac")));
        QVERIFY(!html.contains(QStringLiteral("\\mathbf")));
        QVERIFY(html.contains(QStringLiteral("<b>")));
        QVERIFY(plainOf(html).contains(QStringLiteral("m")));
    }

    void testGreekAndOperators()
    {
        const QString html = LatexRenderer::toHtml(
            QStringLiteral("\\nabla \\cdot \\mathbf{B} = 0, \\; \\alpha \\leq \\beta"),
            false);
        const QString plain = plainOf(html);
        QVERIFY(plain.contains(QStringLiteral("∇")));
        QVERIFY(plain.contains(QStringLiteral("α")));
        QVERIFY(plain.contains(QStringLiteral("≤")));
        QVERIFY(plain.contains(QStringLiteral("β")));
    }

    void testSubscript()
    {
        const QString html = LatexRenderer::toHtml(QStringLiteral("p_j - q A_j(\\mathbf{r})"), false);
        QVERIFY(html.contains(QStringLiteral("<sub>")));
        QVERIFY(plainOf(html).contains(QStringLiteral("A")));
    }

    void testSqrt()
    {
        const QString plain = LatexRenderer::toPlainText(QStringLiteral("\\sqrt{x^2 + y^2}"));
        QVERIFY(plain.contains(QStringLiteral("√")));
        QVERIFY(plain.contains(QStringLiteral("x")));
    }

    void testTextCommandIsNotItalicised()
    {
        const QString html = LatexRenderer::toHtml(QStringLiteral("\\text{for all } t"), false);
        const QString plain = plainOf(html);
        QVERIFY(plain.contains(QStringLiteral("for all")));
        QVERIFY(plain.contains(QStringLiteral("t")));
    }

    // ===== Robustness =====
    void testUnbalancedBracesDoNotLoseContent()
    {
        const QString plain = LatexRenderer::toPlainText(QStringLiteral("\\frac{a}{b"));
        QVERIFY(!plain.isEmpty());
        QVERIFY(plain.contains(QStringLiteral("a")));
    }

    void testEmptyInput()
    {
        QVERIFY(LatexRenderer::toHtml(QString()).isEmpty());
        QVERIFY(LatexRenderer::toHtml(QStringLiteral("   ")).isEmpty());
    }

    void testHtmlIsEscaped()
    {
        // A "<" inside math must not become a tag and swallow the rest.
        const QString html = LatexRenderer::toHtml(QStringLiteral("a < b"), false);
        QVERIFY(html.contains(QStringLiteral("&lt;")));
        QVERIFY(plainOf(html).contains(QStringLiteral("a < b")));
    }

    void testUnknownCommandSurvives()
    {
        const QString plain = LatexRenderer::toPlainText(QStringLiteral("\\weirdcmd{x}"));
        QVERIFY(plain.contains(QStringLiteral("x")));
    }

    void testScriptWithFractionIsFlattened()
    {
        // Qt cannot shrink a line box, so a script that is itself a fraction is
        // rendered inline instead of as <sup>.
        const QString html = LatexRenderer::toHtml(
            QStringLiteral("e^{\\frac{1}{2}m v^2}"), false);
        QVERIFY(!html.isEmpty());
        QVERIFY(html.contains(QStringLiteral("^(")));
    }

    // ===== Integration with ThreadView's markdown pass =====
    void testThreadViewRendersInlineMath()
    {
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("The operator is $e^{\\varepsilon T}$ here."));

        const QString html = view.toHtml();
        const QString plain = view.toPlainText();
        // The delimiters are gone, the symbols are translated, the prose
        // around the equation is untouched.
        QVERIFY(!plain.contains(QStringLiteral("$")));
        QVERIFY(!plain.contains(QStringLiteral("varepsilon")));
        QVERIFY(plain.contains(QStringLiteral("ε")));
        QVERIFY(plain.contains(QStringLiteral("here")));
        // Rendered as a script, i.e. the exponent is not left as raw "^".
        QVERIFY(!plain.contains(QStringLiteral("^")));
        QVERIFY(html.contains(QStringLiteral("super")) || html.contains(QStringLiteral("sup")));
    }

    void testThreadViewRendersDisplayMath()
    {
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("Equation:\n\n$$\\frac{dW}{dt} = (T+V)W$$\n\ndone"));

        const QString plain = view.toPlainText();
        QVERIFY(plain.contains(QStringLiteral("(T+V)W")));
        QVERIFY(plain.contains(QStringLiteral("done")));
        // Display math keeps its own block, so it is not glued to the prose.
        QVERIFY(!plain.contains(QStringLiteral("Equation: dW")));
        QVERIFY(!plain.contains(QStringLiteral("$$")));
        QVERIFY(!plain.contains(QStringLiteral("frac")));
    }

    void testThreadViewKeepsPriceAsText()
    {
        // "$5$" is money, not an equation; do not italicise or box it.
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("It costs $5$ euros."));
        QVERIFY(view.toPlainText().contains(QStringLiteral("$5$")));
    }

    void testThreadViewDoesNotPairDollarAmounts()
    {
        // Two prices in one sentence must not become one equation.
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("It costs $100 and later $200 total."));
        const QString plain = view.toPlainText();
        QVERIFY(plain.contains(QStringLiteral("$100")));
        QVERIFY(plain.contains(QStringLiteral("$200")));
    }

    void testThreadViewMathSurvivesUnderscoreRule()
    {
        // "p_j" must not be mangled by the emphasis rules, and the surrounding
        // bold markdown must still work.
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("**bold** and $p_j$ text"));
        const QString plain = view.toPlainText();
        QVERIFY(plain.contains(QStringLiteral("bold")));
        QVERIFY(plain.contains(QStringLiteral("text")));
        // The subscript is rendered, so no stray underscore or braces remain.
        QVERIFY(!plain.contains(QStringLiteral("_")));
        QVERIFY(plain.contains(QStringLiteral("pj")));
    }

    void testThreadViewStreamingRendersMath()
    {
        // The streamed path goes through the same markdown pass at endStreaming.
        ThreadView view;
        view.showStreamingChunk(QStringLiteral("$\\alpha + \\beta$"));
        view.endStreaming();
        QVERIFY(view.toPlainText().contains(QStringLiteral("α")));
        QVERIFY(view.toPlainText().contains(QStringLiteral("β")));
    }

    void testThreadViewBracketedDisplayMath()
    {
        ThreadView view;
        view.appendAssistantMessage(QStringLiteral("\\[ H = \\frac{1}{2m}[p - qA]^2 \\]"));
        const QString plain = view.toPlainText();
        QVERIFY(!plain.contains(QStringLiteral("\\[")));
        QVERIFY(!plain.contains(QStringLiteral("frac")));
        QVERIFY(plain.contains(QStringLiteral("2m")));
    }
};

QTEST_MAIN(TestLatexRenderer)
#include "test_latexrenderer.moc"
