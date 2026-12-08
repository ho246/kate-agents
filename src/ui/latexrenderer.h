#ifndef LATEXRENDERER_H
#define LATEXRENDERER_H

#include <QString>

/**
 * Minimal LaTeX-math to rich-text translator.
 *
 * Rationale: ThreadView is a QTextBrowser, i.e. a Qt rich-text (HTML subset)
 * widget with no MathML or JavaScript engine. An LLM that answers with
 * @c $$...$$ therefore used to show the raw TeX source, which is unreadable for
 * anything past a single symbol: "\frac{dW}{dt} = (T+V)W".
 *
 * This class turns the subset of LaTeX that actually shows up in physics and ML
 * papers into HTML that QTextBrowser can lay out: real @c \<sup\>/\<sub\>,
 * Unicode operators (partial, nabla, sum...), bold and italic math alphabets,
 * and fractions/roots in linear form ("∂W⁄∂r", "√(x)"). The output is rendered in
 * the system fixed-width font, which is the closest thing to a math font Qt
 * offers without shipping one.
 *
 * It is deliberately not a TeX engine. Unknown constructs degrade to their
 * escaped source text rather than failing the whole equation, so a rendering
 * glitch never swallows content.
 */
class LatexRenderer
{
public:
    struct Rendered
    {
        // Rich text for QTextDocument. Empty when the input is blank.
        QString html;
        // Unicode approximation, for tooltips and plain-text consumers.
        QString plain;
    };

    /**
     * Translates one math snippet (the body of $...$, $$...$$ or \[...\],
     * without the delimiters).
     */
    static Rendered render(const QString &latex);

    /**
     * Rich-text fragment ready to be inserted into a QTextDocument.
     * @param display true for a display equation, which is centred on its own
     *                line; false for inline math.
     * @return an empty string when there is nothing to render.
     */
    static QString toHtml(const QString &latex, bool display = false);

    /**
     * Unicode-only rendering, e.g. "e^t(T+V)W(0)" for "e^{t(T+V)} W(0)".
     */
    static QString toPlainText(const QString &latex);

private:
    LatexRenderer() = delete;
};

#endif // LATEXRENDERER_H
