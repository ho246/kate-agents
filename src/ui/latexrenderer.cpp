#include "latexrenderer.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringList>

namespace {

// ---------------------------------------------------------------------------
// Symbol tables
// ---------------------------------------------------------------------------

// Greek letters and the handful of named symbols a physics paper uses.
const QHash<QString, QString> &symbolTable()
{
    static const QHash<QString, QString> table = {
        // Lowercase Greek.
        { QStringLiteral("alpha"),   QStringLiteral("α") },
        { QStringLiteral("beta"),    QStringLiteral("β") },
        { QStringLiteral("gamma"),   QStringLiteral("γ") },
        { QStringLiteral("delta"),   QStringLiteral("δ") },
        { QStringLiteral("epsilon"), QStringLiteral("ϵ") },
        { QStringLiteral("varepsilon"), QStringLiteral("ε") },
        { QStringLiteral("zeta"),    QStringLiteral("ζ") },
        { QStringLiteral("eta"),     QStringLiteral("η") },
        { QStringLiteral("theta"),   QStringLiteral("θ") },
        { QStringLiteral("vartheta"), QStringLiteral("ϑ") },
        { QStringLiteral("iota"),    QStringLiteral("ι") },
        { QStringLiteral("kappa"),   QStringLiteral("κ") },
        { QStringLiteral("lambda"),  QStringLiteral("λ") },
        { QStringLiteral("mu"),      QStringLiteral("μ") },
        { QStringLiteral("nu"),      QStringLiteral("ν") },
        { QStringLiteral("xi"),      QStringLiteral("ξ") },
        { QStringLiteral("pi"),      QStringLiteral("π") },
        { QStringLiteral("rho"),     QStringLiteral("ρ") },
        { QStringLiteral("sigma"),   QStringLiteral("σ") },
        { QStringLiteral("tau"),     QStringLiteral("τ") },
        { QStringLiteral("upsilon"), QStringLiteral("υ") },
        { QStringLiteral("phi"),     QStringLiteral("ϕ") },
        { QStringLiteral("varphi"),  QStringLiteral("φ") },
        { QStringLiteral("chi"),     QStringLiteral("χ") },
        { QStringLiteral("psi"),     QStringLiteral("ψ") },
        { QStringLiteral("omega"),   QStringLiteral("ω") },
        // Uppercase Greek (the ones that differ from Latin).
        { QStringLiteral("Gamma"),   QStringLiteral("Γ") },
        { QStringLiteral("Delta"),   QStringLiteral("Δ") },
        { QStringLiteral("Theta"),   QStringLiteral("Θ") },
        { QStringLiteral("Lambda"),  QStringLiteral("Λ") },
        { QStringLiteral("Xi"),      QStringLiteral("Ξ") },
        { QStringLiteral("Pi"),      QStringLiteral("Π") },
        { QStringLiteral("Sigma"),   QStringLiteral("Σ") },
        { QStringLiteral("Upsilon"), QStringLiteral("Υ") },
        { QStringLiteral("Phi"),     QStringLiteral("Φ") },
        { QStringLiteral("Psi"),     QStringLiteral("Ψ") },
        { QStringLiteral("Omega"),   QStringLiteral("Ω") },
        // Binary operators and relations.
        { QStringLiteral("times"),   QStringLiteral("×") },
        { QStringLiteral("cdot"),    QStringLiteral("·") },
        { QStringLiteral("pm"),      QStringLiteral("±") },
        { QStringLiteral("mp"),      QStringLiteral("∓") },
        { QStringLiteral("div"),     QStringLiteral("÷") },
        { QStringLiteral("ast"),     QStringLiteral("∗") },
        { QStringLiteral("star"),    QStringLiteral("⋆") },
        { QStringLiteral("circ"),    QStringLiteral("∘") },
        { QStringLiteral("oplus"),   QStringLiteral("⊕") },
        { QStringLiteral("otimes"),  QStringLiteral("⊗") },
        { QStringLiteral("leq"),     QStringLiteral("≤") },
        { QStringLiteral("le"),      QStringLiteral("≤") },
        { QStringLiteral("geq"),     QStringLiteral("≥") },
        { QStringLiteral("ge"),      QStringLiteral("≥") },
        { QStringLiteral("neq"),     QStringLiteral("≠") },
        { QStringLiteral("ne"),      QStringLiteral("≠") },
        { QStringLiteral("approx"),  QStringLiteral("≈") },
        { QStringLiteral("equiv"),   QStringLiteral("≡") },
        { QStringLiteral("sim"),     QStringLiteral("∼") },
        { QStringLiteral("simeq"),   QStringLiteral("≃") },
        { QStringLiteral("propto"),  QStringLiteral("∝") },
        { QStringLiteral("ll"),      QStringLiteral("≪") },
        { QStringLiteral("gg"),      QStringLiteral("≫") },
        { QStringLiteral("rightarrow"), QStringLiteral("→") },
        { QStringLiteral("to"),      QStringLiteral("→") },
        { QStringLiteral("leftarrow"), QStringLiteral("←") },
        { QStringLiteral("leftrightarrow"), QStringLiteral("↔") },
        { QStringLiteral("Rightarrow"), QStringLiteral("⇒") },
        { QStringLiteral("Leftarrow"), QStringLiteral("⇐") },
        { QStringLiteral("Leftrightarrow"), QStringLiteral("⇔") },
        { QStringLiteral("mapsto"),  QStringLiteral("↦") },
        { QStringLiteral("in"),      QStringLiteral("∈") },
        { QStringLiteral("notin"),   QStringLiteral("∉") },
        { QStringLiteral("subset"),  QStringLiteral("⊂") },
        { QStringLiteral("infty"),   QStringLiteral("∞") },
        { QStringLiteral("partial"), QStringLiteral("∂") },
        { QStringLiteral("nabla"),   QStringLiteral("∇") },
        { QStringLiteral("forall"),  QStringLiteral("∀") },
        { QStringLiteral("exists"),  QStringLiteral("∃") },
        { QStringLiteral("emptyset"), QStringLiteral("∅") },
        { QStringLiteral("ldots"),   QStringLiteral("…") },
        { QStringLiteral("dots"),    QStringLiteral("…") },
        { QStringLiteral("cdots"),   QStringLiteral("⋯") },
        { QStringLiteral("vdots"),   QStringLiteral("⋮") },
        { QStringLiteral("ddots"),   QStringLiteral("⋱") },
        // Big operators and friends.
        { QStringLiteral("sum"),     QStringLiteral("∑") },
        { QStringLiteral("prod"),    QStringLiteral("∏") },
        { QStringLiteral("int"),     QStringLiteral("∫") },
        { QStringLiteral("oint"),    QStringLiteral("∮") },
        { QStringLiteral("iint"),    QStringLiteral("∬") },
        { QStringLiteral("sqrt"),    QStringLiteral("√") },
        { QStringLiteral("perp"),    QStringLiteral("⊥") },
        { QStringLiteral("parallel"), QStringLiteral("∥") },
        { QStringLiteral("angle"),   QStringLiteral("∠") },
        { QStringLiteral("prime"),   QStringLiteral("′") },
        { QStringLiteral("dagger"),  QStringLiteral("†") },
        { QStringLiteral("hbar"),    QStringLiteral("ℏ") },
        { QStringLiteral("ell"),     QStringLiteral("ℓ") },
        { QStringLiteral("Re"),      QStringLiteral("ℜ") },
        { QStringLiteral("Im"),      QStringLiteral("ℑ") },
        { QStringLiteral("aleph"),   QStringLiteral("ℵ") },
        // Delimiters with no ASCII spelling.
        { QStringLiteral("langle"),  QStringLiteral("⟨") },
        { QStringLiteral("rangle"),  QStringLiteral("⟩") },
        { QStringLiteral("lfloor"),  QStringLiteral("⌊") },
        { QStringLiteral("rfloor"),  QStringLiteral("⌋") },
        { QStringLiteral("lceil"),   QStringLiteral("⌈") },
        { QStringLiteral("rceil"),   QStringLiteral("⌉") },
        { QStringLiteral("vert"),    QStringLiteral("|") },
        { QStringLiteral("Vert"),    QStringLiteral("‖") },
        { QStringLiteral("|"),       QStringLiteral("‖") },
    };
    return table;
}

// Function names: roman (upright), with a thin space after them.
const QHash<QString, QString> &functionTable()
{
    static const QHash<QString, QString> table = {
        { QStringLiteral("sin"),   QStringLiteral("sin") },
        { QStringLiteral("cos"),   QStringLiteral("cos") },
        { QStringLiteral("tan"),   QStringLiteral("tan") },
        { QStringLiteral("cot"),   QStringLiteral("cot") },
        { QStringLiteral("sec"),   QStringLiteral("sec") },
        { QStringLiteral("csc"),   QStringLiteral("csc") },
        { QStringLiteral("sinh"),  QStringLiteral("sinh") },
        { QStringLiteral("cosh"),  QStringLiteral("cosh") },
        { QStringLiteral("tanh"),  QStringLiteral("tanh") },
        { QStringLiteral("arcsin"), QStringLiteral("arcsin") },
        { QStringLiteral("arccos"), QStringLiteral("arccos") },
        { QStringLiteral("arctan"), QStringLiteral("arctan") },
        { QStringLiteral("exp"),   QStringLiteral("exp") },
        { QStringLiteral("log"),   QStringLiteral("log") },
        { QStringLiteral("ln"),    QStringLiteral("ln") },
        { QStringLiteral("lg"),    QStringLiteral("lg") },
        { QStringLiteral("lim"),   QStringLiteral("lim") },
        { QStringLiteral("max"),   QStringLiteral("max") },
        { QStringLiteral("min"),   QStringLiteral("min") },
        { QStringLiteral("sup"),   QStringLiteral("sup") },
        { QStringLiteral("inf"),   QStringLiteral("inf") },
        { QStringLiteral("det"),   QStringLiteral("det") },
        { QStringLiteral("dim"),   QStringLiteral("dim") },
        { QStringLiteral("ker"),   QStringLiteral("ker") },
        { QStringLiteral("arg"),   QStringLiteral("arg") },
        { QStringLiteral("deg"),   QStringLiteral("deg") },
        { QStringLiteral("gcd"),   QStringLiteral("gcd") },
        { QStringLiteral("mod"),   QStringLiteral("mod") },
        { QStringLiteral("bmod"),  QStringLiteral("mod") },
        { QStringLiteral("Pr"),    QStringLiteral("Pr") },
    };
    return table;
}

// Escaped single characters: `\{`, `\,` and the like.
const QHash<QChar, QString> &escapeTable()
{
    static const QHash<QChar, QString> table = {
        { QLatin1Char('{'), QStringLiteral("{") },
        { QLatin1Char('}'), QStringLiteral("}") },
        { QLatin1Char('%'), QStringLiteral("%") },
        { QLatin1Char('&'), QStringLiteral("&") },
        { QLatin1Char('#'), QStringLiteral("#") },
        { QLatin1Char('_'), QStringLiteral("_") },
        { QLatin1Char('$'), QStringLiteral("$") },
        // Spacing commands collapse to spaces: HTML collapses runs anyway.
        { QLatin1Char(','), QStringLiteral(" ") },
        { QLatin1Char(';'), QStringLiteral(" ") },
        { QLatin1Char(':'), QStringLiteral(" ") },
        { QLatin1Char('!'), QString() },
        { QLatin1Char(' '), QStringLiteral(" ") },
    };
    return table;
}

// Commands that only change spacing or styling; dropped without a trace.
bool isNoiseCommand(const QString &name)
{
    static const QSet<QString> noise = {
        QStringLiteral("left"), QStringLiteral("right"), QStringLiteral("big"),
        QStringLiteral("Big"), QStringLiteral("bigg"), QStringLiteral("Bigg"),
        QStringLiteral("bigl"), QStringLiteral("bigr"), QStringLiteral("Bigl"),
        QStringLiteral("Bigr"), QStringLiteral("displaystyle"), QStringLiteral("textstyle"),
        QStringLiteral("scriptstyle"), QStringLiteral("scriptscriptstyle"),
        QStringLiteral("limits"), QStringLiteral("nolimits"), QStringLiteral("quad"),
        QStringLiteral("qquad"), QStringLiteral("enspace"), QStringLiteral("thinspace"),
        QStringLiteral("hspace"), QStringLiteral("vspace"), QStringLiteral("phantom"),
        QStringLiteral("label"), QStringLiteral("tag"), QStringLiteral("nonumber"),
        QStringLiteral("notag"), QStringLiteral("medskip"), QStringLiteral("smallskip"),
        QStringLiteral("bigskip"), QStringLiteral("hfill"), QStringLiteral("centering"),
    };
    return noise.contains(name);
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

QString escapeHtml(const QString &text)
{
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    return out;
}

// Reads a braced argument starting at `pos`. Returns the group body and
// advances `pos` past the closing brace. When the brace is missing a single
// character is consumed instead, so unbalanced input still produces something
// reasonable rather than dropping content.
QString readGroup(const QString &src, int &pos)
{
    while (pos < src.size() && src.at(pos).isSpace()) {
        ++pos;
    }
    if (pos >= src.size()) {
        return QString();
    }
    if (src.at(pos) != QLatin1Char('{')) {
        return QString(src.at(pos++));
    }

    ++pos; // skip '{'
    int depth = 1;
    const int start = pos;
    while (pos < src.size() && depth > 0) {
        const QChar c = src.at(pos);
        if (c == QLatin1Char('{')) {
            ++depth;
        } else if (c == QLatin1Char('}')) {
            --depth;
            if (depth == 0) {
                const QString body = src.mid(start, pos - start);
                ++pos; // skip '}'
                return body;
            }
        }
        ++pos;
    }
    // Unterminated group: take the rest.
    return src.mid(start);
}

// Skips a bracketed optional argument "[...]", returning true when present.
bool skipOptionalArgument(const QString &src, int &pos)
{
    while (pos < src.size() && src.at(pos).isSpace()) {
        ++pos;
    }
    if (pos >= src.size() || src.at(pos) != QLatin1Char('[')) {
        return false;
    }
    const int close = src.indexOf(QLatin1Char(']'), pos);
    if (close < 0) {
        return false;
    }
    pos = close + 1;
    return true;
}

QString readCommandName(const QString &src, int &pos)
{
    // pos points at the backslash.
    ++pos;
    if (pos >= src.size()) {
        return QString();
    }
    if (!src.at(pos).isLetter()) {
        return QString(src.at(pos++));
    }
    const int start = pos;
    while (pos < src.size() && src.at(pos).isLetter()) {
        ++pos;
    }
    return src.mid(start, pos - start);
}

} // namespace

// ---------------------------------------------------------------------------
// Core translation
// ---------------------------------------------------------------------------

namespace {

QString renderSegment(const QString &src);

// Wraps rendered content in <sup>/<sub>. Kept separate from the content so the
// caller decides whether flattening is needed (see the branch that handles
// multi-token script arguments).
QString wrapScript(const QString &html, bool superscript)
{
    return QStringLiteral("<%1>%2</%1>")
            .arg(superscript ? QStringLiteral("sup") : QStringLiteral("sub"), html);
}

} // namespace

// The recursive translator. Declared in the anonymous namespace above; defined
// here because it is the largest piece of the file.
namespace {

QString renderSegment(const QString &src)
{
    QString out;
    int pos = 0;

    while (pos < src.size()) {
        const QChar c = src.at(pos);

        if (c == QLatin1Char('\\')) {
            const int cmdStart = pos;
            const QString name = readCommandName(src, pos);

            // Escaped single characters (also spacing commands).
            if (name.size() == 1 && escapeTable().contains(name.at(0))) {
                out += escapeTable().value(name.at(0));
                continue;
            }
            if (name.size() == 1) {
                // Unknown single-character escape: keep the character.
                out += escapeHtml(name);
                continue;
            }

            // Structural commands.
            if (name == QLatin1String("frac") || name == QLatin1String("dfrac")
                || name == QLatin1String("tfrac")) {
                const QString num = readGroup(src, pos);
                const QString den = readGroup(src, pos);
                out += QStringLiteral("<span style='white-space: nowrap;'>%1⁄%2</span>")
                           .arg(renderSegment(num), renderSegment(den));
                continue;
            }
            if (name == QLatin1String("binom")) {
                const QString top = readGroup(src, pos);
                const QString bottom = readGroup(src, pos);
                out += QStringLiteral("(<span style='white-space: nowrap;'>%1⁄%2</span>)")
                           .arg(renderSegment(top), renderSegment(bottom));
                continue;
            }
            if (name == QLatin1String("sqrt")) {
                skipOptionalArgument(src, pos);
                const QString body = readGroup(src, pos);
                const QString inner = renderSegment(body);
                if (inner.size() <= 1) {
                    out += QStringLiteral("√") + inner;
                } else {
                    out += QStringLiteral("√(") + inner + QStringLiteral(")");
                }
                continue;
            }
            if (name == QLatin1String("text") || name == QLatin1String("textrm")
                || name == QLatin1String("mathrm") || name == QLatin1String("mbox")
                || name == QLatin1String("operatorname") || name == QLatin1String("mathit")
                || name == QLatin1String("mathsf") || name == QLatin1String("mathtt")
                || name == QLatin1String("mathnormal")) {
                const QString body = readGroup(src, pos);
                // Text is upright, so its content must not be italicised.
                out += escapeHtml(body);
                continue;
            }
            if (name == QLatin1String("mathbf") || name == QLatin1String("boldsymbol")
                || name == QLatin1String("bm") || name == QLatin1String("vec")
                || name == QLatin1String("bar") || name == QLatin1String("overline")) {
                const QString body = readGroup(src, pos);
                out += QStringLiteral("<b>%1</b>").arg(renderSegment(body));
                continue;
            }
            if (name == QLatin1String("hat") || name == QLatin1String("tilde")
                || name == QLatin1String("dot") || name == QLatin1String("ddot")
                || name == QLatin1String("widehat") || name == QLatin1String("widetilde")) {
                const QString body = readGroup(src, pos);
                QString accent;
                if (name == QLatin1String("hat") || name == QLatin1String("widehat")) {
                    accent = QStringLiteral("\u0302");
                } else if (name == QLatin1String("tilde") || name == QLatin1String("widetilde")) {
                    accent = QStringLiteral("\u0303");
                } else if (name == QLatin1String("dot")) {
                    accent = QStringLiteral("\u0307");
                } else {
                    accent = QStringLiteral("\u0308");
                }
                out += renderSegment(body) + accent;
                continue;
            }
            if (name == QLatin1String("mathcal") || name == QLatin1String("mathbb")) {
                // No script/fraktur glyphs available: keep the content, styled
                // upright so it is still distinguishable from variables.
                const QString body = readGroup(src, pos);
                out += QStringLiteral("<i>%1</i>").arg(escapeHtml(body));
                continue;
            }
            if (name == QLatin1String("textbf") || name == QLatin1String("textit")
                || name == QLatin1String("emph")) {
                const QString body = readGroup(src, pos);
                if (name == QLatin1String("textbf")) {
                    out += QStringLiteral("<b>%1</b>").arg(escapeHtml(body));
                } else {
                    out += QStringLiteral("<i>%1</i>").arg(escapeHtml(body));
                }
                continue;
            }
            if (name == QLatin1String("begin") || name == QLatin1String("end")) {
                // Environments only matter for layout; drop the marker and any
                // row separators, keeping the cell contents.
                readGroup(src, pos);
                continue;
            }

            if (isNoiseCommand(name)) {
                // A few of these take a mandatory argument we must swallow.
                if (name == QLatin1String("hspace") || name == QLatin1String("vspace")
                    || name == QLatin1String("phantom") || name == QLatin1String("label")
                    || name == QLatin1String("tag")) {
                    readGroup(src, pos);
                }
                continue;
            }

            if (functionTable().contains(name)) {
                out += QStringLiteral("<span style='font-style: normal;'>%1</span> ")
                           .arg(functionTable().value(name));
                continue;
            }
            if (symbolTable().contains(name)) {
                out += symbolTable().value(name);
                continue;
            }

            // Unknown command: keep it visible rather than dropping content.
            out += escapeHtml(src.mid(cmdStart, pos - cmdStart));
            continue;
        }

        if (c == QLatin1Char('{')) {
            // A bare group is just grouping.
            const QString body = readGroup(src, pos);
            out += renderSegment(body);
            continue;
        }
        if (c == QLatin1Char('}')) {
            ++pos; // stray closing brace
            continue;
        }
        if (c == QLatin1Char('^') || c == QLatin1Char('_')) {
            ++pos;
            const bool superscript = (c == QLatin1Char('^'));
            QString body = readGroup(src, pos);
            if (body.isEmpty()) {
                continue;
            }
            QString inner = renderSegment(body);
            // <sup>/<sub> is fine as long as the script is a single line. Qt
            // cannot shrink a line box, so anything that expands into a block
            // (a fraction's nowrap span, a <br>, a nested div) is flattened to
            // "^(...)" / "_(...)" instead of wrecking the baseline.
            const bool hasBlockContent = inner.contains(QStringLiteral("<div"))
                    || inner.contains(QStringLiteral("<br"))
                    || inner.contains(QStringLiteral("<span"))
                    || inner.size() > 32;
            if (!inner.isEmpty() && !hasBlockContent) {
                out += wrapScript(inner, superscript);
            } else if (!inner.isEmpty()) {
                out += superscript ? QStringLiteral("^(") + inner + QStringLiteral(")")
                                   : QStringLiteral("_(") + inner + QStringLiteral(")");
            }
            continue;
        }
        if (c == QLatin1Char('&')) {
            ++pos; // alignment tab
            out += QStringLiteral(" ");
            continue;
        }
        if (c == QLatin1Char('~')) {
            ++pos; // non-breaking space
            out += QStringLiteral(" ");
            continue;
        }
        if (c == QLatin1Char('\n')) {
            ++pos;
            out += QStringLiteral("<br>");
            continue;
        }
        if (c.isLetter()) {
            // Single letters are variables: italic, as in TeX's math mode.
            out += QStringLiteral("<i>%1</i>").arg(escapeHtml(QString(c)));
            ++pos;
            continue;
        }
        if (c.isDigit() || c.isSpace() || QStringLiteral("+-=<>()[]|/*.,;:!?'\"").contains(c)) {
            out += escapeHtml(QString(c));
            ++pos;
            continue;
        }

        // Anything else: show it escaped.
        out += escapeHtml(QString(c));
        ++pos;
    }

    // Collapse the runs of spaces that dropped commands leave behind, but keep
    // the output readable when it is consumed as plain text.
    out.replace(QRegularExpression(QStringLiteral("[ ]{2,}")), QStringLiteral(" "));
    return out.trimmed();
}

// Unicode-only variant of the translator, used for tooltips and tests.
QString renderPlainSegment(const QString &src)
{
    QString out;
    int pos = 0;
    while (pos < src.size()) {
        const QChar c = src.at(pos);
        if (c == QLatin1Char('\\')) {
            const int cmdStart = pos;
            const QString name = readCommandName(src, pos);
            if (name.size() == 1 && escapeTable().contains(name.at(0))) {
                out += escapeTable().value(name.at(0));
                continue;
            }
            if (name == QLatin1String("frac") || name == QLatin1String("dfrac")
                || name == QLatin1String("tfrac")) {
                const QString num = readGroup(src, pos);
                const QString den = readGroup(src, pos);
                out += renderPlainSegment(num) + QStringLiteral("/") + renderPlainSegment(den);
                continue;
            }
            if (name == QLatin1String("sqrt")) {
                skipOptionalArgument(src, pos);
                out += QStringLiteral("√(") + renderPlainSegment(readGroup(src, pos)) + QStringLiteral(")");
                continue;
            }
            if (functionTable().contains(name)) {
                out += functionTable().value(name) + QStringLiteral(" ");
                continue;
            }
            if (symbolTable().contains(name)) {
                out += symbolTable().value(name);
                continue;
            }
            if (isNoiseCommand(name)) {
                if (name == QLatin1String("hspace") || name == QLatin1String("vspace")
                    || name == QLatin1String("phantom") || name == QLatin1String("label")
                    || name == QLatin1String("tag")) {
                    readGroup(src, pos);
                }
                continue;
            }
            if (name == QLatin1String("text") || name == QLatin1String("mathrm")
                || name == QLatin1String("mathbf") || name == QLatin1String("mathit")
                || name == QLatin1String("vec") || name == QLatin1String("hat")
                || name == QLatin1String("mathcal")) {
                out += renderPlainSegment(readGroup(src, pos));
                continue;
            }
            if (name == QLatin1String("begin") || name == QLatin1String("end")) {
                readGroup(src, pos);
                continue;
            }
            out += src.mid(cmdStart, pos - cmdStart);
            continue;
        }
        if (c == QLatin1Char('{')) {
            out += renderPlainSegment(readGroup(src, pos));
            continue;
        }
        if (c == QLatin1Char('}')) {
            ++pos;
            continue;
        }
        if (c == QLatin1Char('^') || c == QLatin1Char('_')) {
            ++pos;
            QString body = readGroup(src, pos);
            const QString inner = renderPlainSegment(body);
            out += (c == QLatin1Char('^')) ? QStringLiteral("^") + inner
                                           : QStringLiteral("_") + inner;
            continue;
        }
        if (c == QLatin1Char('&') || c == QLatin1Char('~')) {
            ++pos;
            out += QStringLiteral(" ");
            continue;
        }
        if (c == QLatin1Char('\n')) {
            ++pos;
            out += QStringLiteral(" ");
            continue;
        }
        out += c;
        ++pos;
    }
    out.replace(QRegularExpression(QStringLiteral("[ \\t]{2,}")), QStringLiteral(" "));
    return out.trimmed();
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

LatexRenderer::Rendered LatexRenderer::render(const QString &latex)
{
    Rendered result;
    const QString trimmed = latex.trimmed();
    if (trimmed.isEmpty()) {
        return result;
    }
    result.html = renderSegment(trimmed);
    result.plain = renderPlainSegment(trimmed);
    if (result.plain.isEmpty()) {
        result.plain = trimmed;
    }
    return result;
}

QString LatexRenderer::toHtml(const QString &latex, bool display)
{
    const Rendered rendered = render(latex);
    if (rendered.html.isEmpty()) {
        return QString();
    }

    // Styling is inline on purpose. QTextDocument only honours a small CSS
    // subset - "display" is not part of it - so a class alone would leave the
    // equation in the body font and inside the running paragraph. The class is
    // still emitted so the document stylesheet can refine colours.
    const QString mathFont = QStringLiteral("font-family: monospace; white-space: nowrap;");

    if (display) {
        return QStringLiteral("<div class='math-display' style=\"text-align: center; "
                              "margin: 8px 0; %1\" title='%2'>%3</div>")
                .arg(mathFont, escapeHtml(rendered.plain), rendered.html);
    }
    return QStringLiteral("<span class='math-inline' style=\"%1\" title='%2'>%3</span>")
            .arg(mathFont, escapeHtml(rendered.plain), rendered.html);
}

QString LatexRenderer::toPlainText(const QString &latex)
{
    return render(latex).plain;
}
