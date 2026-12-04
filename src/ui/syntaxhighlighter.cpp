#include "syntaxhighlighter.h"
#include <QHash>
#include <QSet>
#include <algorithm>

static const QSet<QString> cppKeywords = {
    "auto", "break", "case", "catch", "class", "const", "continue", "default",
    "delete", "do", "else", "enum", "explicit", "export", "extern", "for",
    "friend", "goto", "if", "inline", "mutable", "namespace", "new", "nullptr",
    "operator", "private", "protected", "public", "register", "return", "sizeof",
    "static", "static_cast", "struct", "switch", "template", "this", "throw",
    "try", "typedef", "typeid", "typename", "union", "using", "virtual", "volatile",
    "while", "int", "long", "short", "unsigned", "signed", "char", "double",
    "float", "bool", "void", "true", "false", "const_cast", "dynamic_cast",
    "reinterpret_cast", "noexcept", "override", "final", "decltype", "constexpr"
};

static const QSet<QString> pythonKeywords = {
    "and", "as", "assert", "break", "class", "continue", "def", "del", "elif",
    "else", "except", "finally", "for", "from", "global", "if", "import", "in",
    "is", "lambda", "nonlocal", "not", "or", "pass", "raise", "return", "try",
    "while", "with", "yield", "True", "False", "None", "async", "await"
};

static const QSet<QString> javascriptKeywords = {
    "var", "let", "const", "function", "return", "if", "else", "for", "while",
    "do", "switch", "case", "break", "continue", "default", "try", "catch",
    "finally", "throw", "new", "delete", "typeof", "instanceof", "void",
    "debugger", "with", "class", "extends", "super", "import", "export",
    "from", "as", "async", "await", "static", "get", "set", "true", "false",
    "null", "undefined", "this", "typeof", "instanceof"
};

static const QSet<QString> rustKeywords = {
    "as", "async", "await", "break", "const", "continue", "crate", "else",
    "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop",
    "match", "mod", "move", "mut", "pub", "ref", "return", "self", "Self",
    "static", "struct", "super", "true", "trait", "type", "unsafe", "use",
    "where", "while", "dyn", "abstract", "become", "box", "do", "final",
    "macro", "override", "priv", "try", "typeof", "unsized", "virtual", "yield"
};

static const QSet<QString> goKeywords = {
    "break", "case", "chan", "const", "continue", "default", "defer", "else",
    "fallthrough", "for", "func", "go", "goto", "if", "import", "interface",
    "map", "package", "range", "return", "select", "struct", "switch", "type",
    "var"
};

static const QSet<QString> javaKeywords = {
    "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char",
    "class", "const", "continue", "default", "do", "double", "else", "enum",
    "extends", "final", "finally", "float", "for", "goto", "if", "implements",
    "import", "instanceof", "int", "interface", "long", "native", "new",
    "package", "private", "protected", "public", "return", "short", "static",
    "strictfp", "super", "switch", "synchronized", "this", "throw", "throws",
    "transient", "try", "void", "volatile", "while", "true", "false", "null"
};

static const QSet<QString> sqlKeywords = {
    "SELECT", "FROM", "WHERE", "INSERT", "UPDATE", "DELETE", "JOIN", "LEFT",
    "RIGHT", "INNER", "OUTER", "ON", "AND", "OR", "NOT", "NULL", "IS", "LIKE",
    "IN", "BETWEEN", "EXISTS", "CASE", "WHEN", "THEN", "ELSE", "END", "AS",
    "ORDER", "BY", "GROUP", "HAVING", "LIMIT", "OFFSET", "DISTINCT", "ALL",
    "ANY", "SOME", "ASC", "DESC", "CREATE", "DROP", "ALTER", "TABLE", "INDEX",
    "VIEW", "TRIGGER", "PROCEDURE", "FUNCTION", "PRIMARY", "FOREIGN", "KEY",
    "REFERENCES", "UNIQUE", "CHECK", "DEFAULT", "CASCADE", "SET", "VALUES",
    "INTO", "INTO", "CROSS", "FULL", "NATURAL", "USING", "WITH", "RECURSIVE"
};

static const QSet<QString> commonKeywords = {
    "int", "float", "double", "char", "long", "short", "bool", "void", "string",
    "const", "static", "extern", "inline", "virtual", "override", "final",
    "private", "protected", "public", "namespace", "using", "typedef", "struct",
    "enum", "union", "class", "interface", "implements", "extends", "import",
    "export", "module", "package",
    "if", "else", "for", "while", "do", "switch", "case", "break", "continue",
    "return", "try", "catch", "throw", "new", "delete", "sizeof", "this",
    "true", "false", "NULL", "nullptr", "typename", "operator"
};

static const QRegularExpression commentPattern("(//|(?!#\\w)#[^\\n]*|/\\*|\\b--)[^\\n]*");
static const QRegularExpression stringPattern("(\"\"\"[\\s\\S]*?\"\"\"|'''[\\s\\S]*?'''|\"[^\"]*\"|'[^']*'|`[^`]*`)");
static const QRegularExpression numberPattern("\\b\\d+\\.?\\d*([eE][+-]?\\d+)?\\b");
static const QRegularExpression preprocessorPattern("#\\w+[^\\n]*");

const QSet<QString>& SyntaxHighlighter::getCppKeywords() { return cppKeywords; }
const QSet<QString>& SyntaxHighlighter::getPythonKeywords() { return pythonKeywords; }
const QSet<QString>& SyntaxHighlighter::getJavascriptKeywords() { return javascriptKeywords; }
const QSet<QString>& SyntaxHighlighter::getRustKeywords() { return rustKeywords; }
const QSet<QString>& SyntaxHighlighter::getGoKeywords() { return goKeywords; }
const QSet<QString>& SyntaxHighlighter::getJavaKeywords() { return javaKeywords; }
const QSet<QString>& SyntaxHighlighter::getSqlKeywords() { return sqlKeywords; }
const QSet<QString>& SyntaxHighlighter::getCommonKeywords() { return commonKeywords; }
const QRegularExpression& SyntaxHighlighter::getCommentPattern() { return commentPattern; }
const QRegularExpression& SyntaxHighlighter::getStringPattern() { return stringPattern; }
const QRegularExpression& SyntaxHighlighter::getNumberPattern() { return numberPattern; }
const QRegularExpression& SyntaxHighlighter::getPreprocessorPattern() { return preprocessorPattern; }

void SyntaxHighlighter::escapeHtml(QString &text)
{
    text.replace("&", "&amp;");
    text.replace("<", "&lt;");
    text.replace(">", "&gt;");
    // Don't escape " or ' — they are needed for string/regex pattern matching
    // and are safe in text content (only dangerous in HTML attribute values)
}

struct HighlightMatch {
    int start;
    int length;
    int priority; // lower = higher priority (processed first)
    QString cssClass;
};

QString SyntaxHighlighter::highlight(const QString &code, const QString &language)
{
    QString result = code;
    escapeHtml(result);
    
    // Get keywords for the language
    const QSet<QString> *keywords = nullptr;
    QString langLower = language.toLower();
    
    if (langLower == "cpp" || langLower == "c" || langLower == "c++") {
        keywords = &cppKeywords;
    } else if (langLower == "python" || langLower == "py") {
        keywords = &pythonKeywords;
    } else if (langLower == "javascript" || langLower == "js" || langLower == "jsx") {
        keywords = &javascriptKeywords;
    } else if (langLower == "rust" || langLower == "rs") {
        keywords = &rustKeywords;
    } else if (langLower == "go" || langLower == "golang") {
        keywords = &goKeywords;
    } else if (langLower == "java") {
        keywords = &javaKeywords;
    } else if (langLower == "sql") {
        keywords = &sqlKeywords;
    } else {
        keywords = &commonKeywords;
    }
    
    // The keyword alternation and its QRegularExpression used to be rebuilt on
    // every call. The pattern has ~90 alternatives and PCRE compiles the whole
    // thing each time, so cache one compiled regex per keyword set. The keys are
    // the addresses of the file-static sets, which live for the whole process.
    struct KeywordRegexCache {
        QHash<const void *, QRegularExpression> byKeywordSet;
    };
    static KeywordRegexCache s_cache;

    QRegularExpression keywordRegex;
    auto cacheIt = s_cache.byKeywordSet.constFind(keywords);
    if (cacheIt != s_cache.byKeywordSet.constEnd() && cacheIt.value().isValid()) {
        keywordRegex = cacheIt.value();
    } else {
        QStringList kwList = keywords->values();
        kwList.append(commonKeywords.values());
        kwList.removeDuplicates();
        const QString kwPattern = "\\b(" + kwList.join("|") + ")\\b";
        keywordRegex = QRegularExpression(kwPattern, QRegularExpression::CaseInsensitiveOption);
        s_cache.byKeywordSet.insert(keywords, keywordRegex);
    }
    
    // Define highlighting rules with priority (lower = higher priority)
    // Comments and strings have highest priority so keywords/numbers inside them are not matched.
    // The regexes are read from the static getters instead of being copied into
    // the list, and the css class is interned once rather than per match.
    struct Rule {
        const QRegularExpression *regex;
        const char *cssClass;
        int priority;
    };
    
    const QList<Rule> rules = {
        {&getCommentPattern(), "hl-comment", 1},
        {&getStringPattern(), "hl-string", 1},
        {&getPreprocessorPattern(), "hl-preproc", 2},
        {&keywordRegex, "hl-keyword", 3},
        {&getNumberPattern(), "hl-number", 3},
    };
    
    // Step 1: Collect ALL matches on the ORIGINAL escaped string (before any span insertion)
    // This prevents the in-place modification bug and the keyword-in-HTML-attribute bug
    QList<HighlightMatch> allMatches;
    
    for (const Rule &rule : rules) {
        QRegularExpressionMatchIterator it = rule.regex->globalMatch(result);
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            const int matchStart = match.capturedStart(0); // Use full match (group 0)
            const int matchLen = match.capturedLength(0);
            
            if (matchStart < 0 || matchLen <= 0) {
                continue;
            }
            
            // Check if this match overlaps with an already-collected higher-priority match
            bool overlaps = false;
            for (const HighlightMatch &existing : allMatches) {
                // existing has higher priority (lower number) or same priority
                if (existing.priority > rule.priority) {
                    continue; // Only higher-priority (lower number) matches can block
                }
                // Check overlap: two ranges [a, a+L) and [b, b+L)
                if (matchStart < existing.start + existing.length &&
                    matchStart + matchLen > existing.start) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) {
                continue;
            }
            
            allMatches.append({matchStart, matchLen, rule.priority, QString::fromLatin1(rule.cssClass)});
        }
    }
    
    if (allMatches.isEmpty()) {
        return result;
    }

    // Step 2: Sort by position so the output can be assembled in one forward pass
    std::sort(allMatches.begin(), allMatches.end(),
              [](const HighlightMatch &a, const HighlightMatch &b) {
                  return a.start < b.start;
              });
    
    // Step 3: Emit the spans in a single left-to-right pass. The previous version
    // rebuilt the whole string once per match (O(matches x length) copying), which
    // is what made the GUI thread crawl when a tool result held a large file.
    QString output;
    output.reserve(result.size() + allMatches.size() * 32);
    int cursor = 0;
    for (const HighlightMatch &m : std::as_const(allMatches)) {
        if (m.start < cursor) {
            continue; // Defensive: never emit overlapping markup
        }
        output.append(result.constData() + cursor, m.start - cursor);
        output += QStringLiteral("<span class='");
        output += m.cssClass;
        output += QStringLiteral("'>");
        output.append(result.constData() + m.start, m.length);
        output += QStringLiteral("</span>");
        cursor = m.start + m.length;
    }
    output.append(result.constData() + cursor, result.size() - cursor);

    return output;
}
