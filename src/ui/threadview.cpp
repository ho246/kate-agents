#include "threadview.h"
#include "llmprovider.h"
#include "latexrenderer.h"
#include "syntaxhighlighter.h"
#include <KLocalizedString>
#include <QTextDocument>
#include <QTextCursor>
#include <QTextBlock>
#include <QJsonDocument>
#include <QTimer>
#include <QScrollBar>
#include <QResizeEvent>
#include <QClipboard>
#include <QApplication>
#include <QRegularExpression>

#include <algorithm>

ThreadView::ThreadView(QWidget *parent)
    : QTextBrowser(parent)
{
    setReadOnly(true);
    setOpenLinks(false);
    setOpenExternalLinks(false);
    setAcceptRichText(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumWidth(0);
    setMinimumHeight(0);
    
    setWordWrapMode(QTextOption::WordWrap);

    // NOTE: do NOT force a document text width here (or in showEvent/resizeEvent).
    // QTextBrowser/QTextEdit already size the document from the viewport. Setting
    // document()->setTextWidth() from those handlers created a feedback loop:
    // a wider document shows a horizontal scrollbar, which narrows the viewport,
    // which re-triggers resizeEvent with a smaller width, which removes the
    // scrollbar again ... The layout never settles, so the GUI thread spins at
    // 100% of one core and the window appears frozen.

    // Handle anchor clicks for "show older messages" link
    connect(this, &QTextBrowser::anchorClicked, this, &ThreadView::onAnchorClicked);
    
    // Initialize cursor timer for streaming effect
    m_cursorTimer = new QTimer(this);
    m_cursorTimer->setInterval(500);
    connect(m_cursorTimer, &QTimer::timeout, this, &ThreadView::toggleCursor);
    
    // Widget-level stylesheet (background color only)
    QPalette pal = palette();
    QString widgetSheet;
    widgetSheet += "QTextBrowser { background-color: " + pal.color(QPalette::Base).name() + "; color: " + pal.color(QPalette::Text).name() + "; }";
    setStyleSheet(widgetSheet);
    
    // Document-level stylesheet for HTML content
    QString docSheet;
    docSheet += ".user-message { background-color: " + pal.color(QPalette::AlternateBase).lighter(110).name() + "; border-left: 4px solid #3b82f6; border-radius: 6px; padding: 10px 12px; margin: 12px 0; white-space: pre-wrap; word-break: break-word; overflow-wrap: break-word; }\n";
    docSheet += ".assistant-message { background-color: " + pal.color(QPalette::Base).lighter(105).name() + "; border-left: 4px solid #10b981; border-radius: 6px; padding: 10px 12px; margin: 12px 0; white-space: pre-wrap; word-break: break-word; overflow-wrap: break-word; }\n";
    docSheet += ".tool-call { background-color: " + pal.color(QPalette::Base).name() + "; border: 1px solid " + pal.color(QPalette::Midlight).name() + "; border-radius: 4px; padding: 6px 8px; margin: 6px 0; font-family: monospace; font-size: 0.9em; word-break: break-word; }\n";
    docSheet += ".tool-result { background-color: " + pal.color(QPalette::Base).name() + "; border: 1px solid " + pal.color(QPalette::Mid).name() + "; border-radius: 4px; padding: 6px 8px; margin: 6px 0; font-family: monospace; font-size: 0.9em; word-break: break-word; }\n";
    docSheet += ".tool-result.error { background-color: " + pal.color(QPalette::Base).lighter(108).name() + "; border: 1px solid " + pal.color(QPalette::Text).name() + "; }\n";
    docSheet += ".terminal-output { background-color: " + pal.color(QPalette::Base).name() + "; border: 1px solid " + pal.color(QPalette::Midlight).name() + "; border-radius: 4px; margin: 6px 0; overflow: hidden; }\n";
    docSheet += ".terminal-header { background-color: " + pal.color(QPalette::Mid).name() + "; padding: 6px 8px; font-family: monospace; font-size: 0.9em; border-bottom: 1px solid " + pal.color(QPalette::Midlight).name() + "; }\n";
    docSheet += ".terminal-body { padding: 8px; font-family: monospace; font-size: 0.85em; overflow-x: auto; white-space: pre-wrap; word-break: break-all; }\n";
    docSheet += "code { background-color: " + pal.color(QPalette::Base).lighter(105).name() + "; padding: 2px 4px; border-radius: 3px; font-family: monospace; font-size: 0.9em; }\n";
    docSheet += "pre { background-color: " + pal.color(QPalette::Base).lighter(108).name() + "; padding: 8px; border-radius: 4px; overflow-x: auto; position: relative; }\n";
    docSheet += "pre code { background-color: transparent; padding: 0; }\n";
    docSheet += ".copy-btn { position: absolute; top: 4px; right: 4px; background-color: rgba(0,0,0,0.3); color: white; border: none; padding: 4px 8px; border-radius: 4px; cursor: pointer; font-size: 0.8em; }\n";
    docSheet += ".copy-btn:hover { background-color: rgba(0,0,0,0.5); }\n";
    docSheet += ".copy-btn.copied { background-color: #10b981; }\n";
    docSheet += "h1, h2, h3, h4, h5, h6 { margin: 12px 0 8px 0; font-weight: bold; }\n";
    docSheet += "h1 { font-size: 1.3em; }\n";
    docSheet += "h2 { font-size: 1.15em; }\n";
    docSheet += "h3 { font-size: 1.05em; }\n";
    docSheet += "h4 { font-size: 1em; }\n";
    docSheet += "h5 { font-size: 0.95em; }\n";
    docSheet += "h6 { font-size: 0.9em; }\n";
    // Math. Qt has no MathML engine, so equations are translated to flat rich
    // text by LatexRenderer; a monospace face keeps columns and operators
    // aligned and distinguishes variables from prose.
    docSheet += ".math-inline, .math-display { font-family: monospace; white-space: nowrap; }\n";
    docSheet += ".math-inline { background-color: " + pal.color(QPalette::AlternateBase).name() + "; padding: 0 3px; border-radius: 3px; }\n";
    docSheet += ".math-display { display: block; text-align: center; margin: 8px 0; padding: 4px 8px; border-radius: 4px; background-color: " + pal.color(QPalette::Base).lighter(105).name() + "; }\n";
    docSheet += "a { color: " + pal.color(QPalette::Highlight).name() + "; text-decoration: underline; }\n";
    docSheet += "hr { border: none; border-top: 1px solid " + pal.color(QPalette::Mid).name() + "; margin: 16px 0; opacity: 0.5; }\n";
    docSheet += ".model-label { color: " + pal.color(QPalette::Highlight).name() + "; font-size: 0.85em; font-weight: bold; display: block; margin-bottom: 4px; }\n";
    docSheet += ".model-name { font-weight: bold; }\n";
    docSheet += ".cursor { animation: blink 1s step-end infinite; }\n";
    docSheet += "@keyframes blink { 0%, 50% { opacity: 1; } 51%, 100% { opacity: 0; } }\n";
    
    // Syntax highlighting colors
    docSheet += ".hl-keyword { color: #8959a8; font-weight: bold; }\n";
    docSheet += ".hl-string { color: #718c00; }\n";
    docSheet += ".hl-comment { color: #8e908c; font-style: italic; }\n";
    docSheet += ".hl-number { color: #f5871f; }\n";
    docSheet += ".hl-preproc { color: #da70d6; }\n";
    
    document()->setDefaultStyleSheet(docSheet);
}

ThreadView::~ThreadView() = default;

QString ThreadView::escapeHtml(const QString &text) const
{
    return escapeHtmlStatic(text);
}

QString ThreadView::escapeHtmlStatic(const QString &text)
{
    QString result = text;
    result.replace("&", "&amp;");
    result.replace("<", "&lt;");
    result.replace(">", "&gt;");
    result.replace("\"", "&quot;");
    result.replace("'", "&#39;");
    return result;
}

QString ThreadView::parseMarkdown(const QString &text)
{
    // Delegate to static helper
    return parseMarkdownStatic(text, &m_codeBlocks);
}

QString ThreadView::parseMarkdownStatic(const QString &text, QMap<QString, QString> *codeBlocksOut)
{
    // Step 1: Process code blocks BEFORE HTML escaping (SyntaxHighlighter handles its own escaping)
    // Use placeholder markers to avoid double-escaping the code block HTML
    QString result = text;
    
    QRegularExpression codeBlockRegex("```(\\w*)\\n([\\s\\S]*?)```");
    QRegularExpressionMatch match;
    int offset = 0;
    
    // Collect code block replacements (process right-to-left to preserve positions)
    struct CodeBlockReplacement {
        qsizetype position;
        qsizetype length;
        QString placeholder;
        QString codeId;
        QString html;  // Store HTML directly for static function
    };
    QList<CodeBlockReplacement> blocks;
    
    // Use local counter for static function
    int codeBlockCounter = 0;
    
    while ((match = codeBlockRegex.match(result, offset)).hasMatch()) {
        QString language = match.captured(1);
        QString code = match.captured(2);
        
        QString id = QString("code_%1").arg(++codeBlockCounter);
        if (codeBlocksOut) {
            codeBlocksOut->insert(id, code);
        }

        QString highlighted = SyntaxHighlighter::highlight(code, language);
        
//        QString html = QString("<pre><a href='copy:%1' class='copy-btn'>Copy</a><code>%2</code></pre>")
        QString html = QString("<a href='copy:%1'>Copy</a><pre><code>%2</code></pre>")
                       .arg(id, highlighted);
        
        QString placeholder = QString("\x01CODEBLOCK_%1\x01").arg(codeBlockCounter);
        blocks.prepend({match.capturedStart(), match.capturedLength(), placeholder, id, html});
        offset = match.capturedEnd();
    }
    
    for (const auto &block : blocks) {
        result.replace(block.position, block.length, block.placeholder);
    }

    // Step 2: pull LaTeX math out of the text before the HTML escape and the
    // inline-markdown rules run. Left in place it would be doubly damaged: the
    // escape turns "<" into "&lt;" inside expressions like "a < b", and the
    // emphasis rules eat the "*" of "\mathbf{x}^*". The placeholders survive
    // both passes untouched, so math is restored at the very end instead.
    struct MathReplacement {
        qsizetype position;
        qsizetype length;
        QString placeholder;
        QString html;
    };
    QList<MathReplacement> maths;
    int mathCounter = 0;

    // Display math: $$...$$, \[...\], and the numbered display environments.
    // Inline math: $...$, \(...\).
    static const QRegularExpression displayMathRegex(
        QStringLiteral("\\$\\$([\\s\\S]*?)\\$\\$")
        + QStringLiteral("|\\\\\\[([\\s\\S]*?)\\\\\\]")
        + QStringLiteral("|\\\\begin\\{(equation|align|gather|eqnarray|displaymath)\\*?\\}"
                         "([\\s\\S]*?)"
                         "\\\\end\\{(?:equation|align|gather|eqnarray|displaymath)\\*?\\}"));

    struct MathHit {
        qsizetype position;
        qsizetype length;
        QString latex;
        bool display;
    };
    QList<MathHit> hits;

    QRegularExpressionMatch mathMatch;
    int mathOffset = 0;
    while ((mathMatch = displayMathRegex.match(result, mathOffset)).hasMatch()) {
        const QString latex = mathMatch.captured(1).isEmpty()
                ? (mathMatch.captured(2).isEmpty() ? mathMatch.captured(4)
                                                   : mathMatch.captured(2))
                : mathMatch.captured(1);
        hits.append({mathMatch.capturedStart(), mathMatch.capturedLength(), latex, true});
        mathOffset = mathMatch.capturedEnd();
    }

    // Inline math runs only over the text that display math did not claim.
    // Walking the gaps keeps "$$a$$ ... $b$" from being mis-paired by a single
    // greedy-in-the-wrong-way pattern.
    static const QRegularExpression inlineMathRegex(
        QStringLiteral("\\$([^$\\n]+?)\\$")
        + QStringLiteral("|\\\\\\(([\\s\\S]*?)\\\\\\)"));
    {
        qsizetype gapStart = 0;
        QList<QPair<qsizetype, qsizetype>> gaps;
        for (const MathHit &hit : hits) {
            gaps.append({gapStart, hit.position - gapStart});
            gapStart = hit.position + hit.length;
        }
        gaps.append({gapStart, static_cast<qsizetype>(result.size()) - gapStart});

        for (const auto &gap : gaps) {
            if (gap.second <= 0) {
                continue;
            }
            const QString chunk = result.mid(gap.first, gap.second);
            int offset = 0;
            QRegularExpressionMatch inlineMatch;
            while ((inlineMatch = inlineMathRegex.match(chunk, offset)).hasMatch()) {
                const bool dollarForm = !inlineMatch.captured(0).startsWith(QLatin1Char('\\'));
                const QString latex = inlineMatch.captured(1).isEmpty()
                        ? inlineMatch.captured(2)
                        : inlineMatch.captured(1);
                // A bare "$5$" is a price or an amount, not an equation.
                static const QRegularExpression bareNumber(
                    QStringLiteral("^[\\s\\d.,]+$"));
                // Pandoc's delimiter rule: no space just inside the dollar
                // signs. Without it "$100 and $200" would be read as one
                // equation running from the first "$" to the second.
                const bool paddingPolicy = !dollarForm
                        || (!latex.startsWith(QLatin1Char(' '))
                            && !latex.endsWith(QLatin1Char(' ')));
                if (paddingPolicy && !bareNumber.match(latex.trimmed()).hasMatch()) {
                    hits.append({gap.first + inlineMatch.capturedStart(),
                                 inlineMatch.capturedLength(), latex, false});
                }
                offset = inlineMatch.capturedEnd();
            }
        }
    }

    // Right-to-left, so earlier offsets stay valid.
    std::sort(hits.begin(), hits.end(), [](const MathHit &a, const MathHit &b) {
        return a.position > b.position;
    });
    for (const MathHit &hit : hits) {
        const QString html = LatexRenderer::toHtml(hit.latex, hit.display);
        if (html.isEmpty()) {
            continue;
        }
        const QString placeholder = QString("\x01MATH_%1\x01").arg(++mathCounter);
        maths.append({hit.position, hit.length, placeholder, html});
        result.replace(hit.position, hit.length, placeholder);
    }

    result = escapeHtmlStatic(result);
    
    // Headers before code block restoration to avoid matching # inside code blocks
    result.replace(QRegularExpression("^######\\s+(.+)$", QRegularExpression::MultilineOption), "<h6>\\1</h6>");
    result.replace(QRegularExpression("^#####\\s+(.+)$", QRegularExpression::MultilineOption), "<h5>\\1</h5>");
    result.replace(QRegularExpression("^####\\s+(.+)$", QRegularExpression::MultilineOption), "<h4>\\1</h4>");
    result.replace(QRegularExpression("^###\\s+(.+)$", QRegularExpression::MultilineOption), "<h3>\\1</h3>");
    result.replace(QRegularExpression("^##\\s+(.+)$", QRegularExpression::MultilineOption), "<h2>\\1</h2>");
    result.replace(QRegularExpression("^#\\s+(.+)$", QRegularExpression::MultilineOption), "<h1>\\1</h1>");
    
    for (const auto &block : blocks) {
        result.replace(escapeHtmlStatic(block.placeholder), block.html);
    }
    
    // Step 5: Process remaining inline markdown
    result.replace(QRegularExpression("`([^`]+)`"), 
                   "<code>\\1</code>");
    
    result.replace(QRegularExpression("\\*\\*([^*]+)\\*\\*"), 
                   "<strong>\\1</strong>");
    
    result.replace(QRegularExpression("\\*([^*]+)\\*"), 
                   "<em>\\1</em>");
    
    result.replace(QRegularExpression("\\[([^\\]]+)\\]\\(([^)]+)\\)"), 
                   "<a href=\"\\2\">\\1</a>");
    
    result.replace("\n", "<br>");

    // Step 6: restore the math that Step 2 lifted out, at the very end so the
    // emphasis and link rules above cannot touch the generated tags.
    for (const auto &math : maths) {
        result.replace(escapeHtmlStatic(math.placeholder), math.html);
    }

    return result;
}

void ThreadView::appendHtml(const QString &html)
{
    QTextCursor cursor = textCursor();
    cursor.movePosition(QTextCursor::End);
    setTextCursor(cursor);
    insertHtml(html);
    scrollToBottom();
}

void ThreadView::appendUserMessage(const QString &message, const QString &profile)
{
    // Record the message BEFORE rendering: the index is the id baked into the
    // HTML anchors, and it has to come from the vector that owns the history.
    // Previously nothing was ever pushed here, so every message rendered with
    // id 0 and every ✕ link deleted the first message.
    LLMMessage msg;
    msg.role = QStringLiteral("user");
    msg.content = message;
    msg.profile = profile;
    m_allMessages.push_back(msg);

    renderMessage(static_cast<int>(m_allMessages.size()) - 1);
}

void ThreadView::appendAssistantMessage(const QString &message, const QString &thinking)
{
    LLMMessage msg;
    msg.role = QStringLiteral("assistant");
    msg.content = message;
    msg.thinking = thinking;
    m_allMessages.push_back(msg);

    renderMessage(static_cast<int>(m_allMessages.size()) - 1);
}

void ThreadView::renderMessage(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= m_allMessages.size()) {
        return;
    }

    const LLMMessage &msg = m_allMessages[static_cast<size_t>(index)];
    const QString prefix = m_isFirstMessage ? QString() : QStringLiteral("<hr>");
    m_isFirstMessage = false;

    if (msg.role == QLatin1String("user")) {
        QString header = i18n("User:");
        if (!msg.profile.isEmpty()) {
            header += QString(" <span style='font-weight: normal; font-size: 0.85em; color: " + palette().color(QPalette::Highlight).name() + ";'>[%1]</span>").arg(escapeHtml(msg.profile));
        }
        appendHtml(prefix + QString("<div class='user-message' id='msg_%1' style='position:relative'><a href='delete:%1' style='position:absolute;right:8px;top:4px;color:#888;text-decoration:none;font-size:0.7em;'>✕</a><strong>%2</strong><br>%3</div>")
                   .arg(QString::number(index), header, parseMarkdown(msg.content)));
    } else if (msg.role == QLatin1String("assistant")) {
        QString content;
        if (!msg.thinking.isEmpty()) {
            content += QString("<details><summary style='cursor:pointer;color:#888;font-size:0.85em;user-select:none;'>🤔 Thinking</summary><div style='background:rgba(0,0,0,0.05);padding:8px;border-radius:4px;margin:4px 0;font-size:0.9em;color:#888;font-style:italic;white-space:pre-wrap;'>%1</div></details><br>")
                       .arg(escapeHtml(msg.thinking));
        }
        content += QString("<div class='assistant-message' id='msg_%1' style='position:relative'><a href='delete:%1' style='position:absolute;right:8px;top:4px;color:#888;text-decoration:none;font-size:0.7em;'>✕</a>%2</div>")
                   .arg(QString::number(index), parseMarkdown(msg.content));
        appendHtml(prefix + content);
    }
    // tool_call / tool_result rows are not part of the deletable history.
}

void ThreadView::appendToolCall(const QString &toolName, const QJsonObject &args)
{
    QString argsStr = QJsonDocument(args).toJson(QJsonDocument::Compact);
    appendHtml(QString("<div class='tool-call'><strong>%1</strong><br>%2</div>")
               .arg(i18n("Tool:"), toolName)
               .arg(escapeHtml(argsStr)));
}

void ThreadView::appendToolResult(const QString &toolName, const QJsonObject &result)
{
    bool success = result["success"].toBool(true);
    
    // Special rendering for terminal tool
    if (toolName == "terminal") {
        QString command = result["command"].toString();
        QString output = result["output"].toString();
        int exitCode = result["exit_code"].toInt(0);
        bool timedOut = result["timed_out"].toBool(false);
        
        // Truncate output to 100 lines
        QStringList lines = output.split('\n');
        if (lines.length() > 100) {
            output = lines.mid(0, 100).join('\n') + "\n... (output truncated, 100 lines max)";
        }
        
        QString exitCodeInfo = exitCode != 0 ? QString(" (%1: %2)").arg(i18n("exit code"), QString::number(exitCode)) : "";
        if (timedOut) {
            exitCodeInfo += QString(" [%1]").arg(i18n("TIMED OUT"));
        }
        
        QString html = QString(R"(
            <div class='terminal-output'>
                <div class='terminal-header'>%1 %2%3</div>
                <div class='terminal-body'>%4</div>
            </div>
        )")
        .arg(i18n("Command:"), escapeHtml(command), exitCodeInfo)
        .arg(escapeHtml(output));
        
        appendHtml(html);
        return;
    }
    
    // Default rendering for other tools (compact JSON)
    QString resultStr = QJsonDocument(result).toJson(QJsonDocument::Compact);
    
    if (resultStr.length() > 500) {
        resultStr = resultStr.left(500) + "...";
    }
    
    QString statusIcon = success ? i18n("Success:") : i18n("Failed:");
    appendHtml(QString("<div class='tool-result %1'><strong>%2</strong> %3<br>%4</div>")
               .arg(success ? "" : "error")
               .arg(toolName)
               .arg(statusIcon)
               .arg(escapeHtml(resultStr)));
}

void ThreadView::showStreamingChunk(const QString &chunk)
{
    // Remove pipe separators if present (fix for tokenized stream)
    QString cleanChunk = chunk;
    cleanChunk.remove("|");
    
    bool isFirst = m_streamingContent.isEmpty();
    m_streamingContent += cleanChunk;
    
    QTextCursor cursor = textCursor();
    cursor.movePosition(QTextCursor::End);
    
    if (cursor.position() > 0 && !isFirst) {
        QTextCursor removeCursor = cursor;
        removeCursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::MoveAnchor);
        if (removeCursor.selectedText() == QStringLiteral("|")) {
            removeCursor.removeSelectedText();
        }
    }
    
    setTextCursor(cursor);
    if (isFirst) {
        insertHtml("<hr>");
        if (!m_streamingModel.isEmpty()) {
            insertHtml(QString("<span style='font-weight: bold; font-size: 0.85em;'>%1</span><br>").arg(escapeHtml(m_streamingModel)));
        }
//        insertHtml("<div style='white-space: pre-wrap; word-break: break-word;'>");
        m_streamingStartPosition = textCursor().position();
        // Start cursor blinking on first chunk to avoid indefinite waiting
        m_cursorBlinkCount = 0;
        m_cursorTimer->start();
    }
    
    textCursor().insertText(cleanChunk);
    
    insertHtml("<span class='cursor'>|</span>");
    scrollToBottom();
}

void ThreadView::resetStreaming()
{
    m_streamingContent.clear();
    m_streamingThinking.clear();
    // The recorded start position belongs to the round that just finished. Leaving
    // it set made the next endStreaming() treat a stale offset as the beginning of
    // the new streamed range.
    m_streamingStartPosition = 0;
}

void ThreadView::endStreaming()
{
    m_cursorTimer->stop();

    const QString streamingContent = m_streamingContent;
    m_streamingContent.clear();

    if (!streamingContent.isEmpty()) {
        // Replace exactly the streamed range [m_streamingStartPosition, end).
        // The previous implementation moved the cursor twice without KeepAnchor,
        // so selectedText() was empty and removeSelectedText() silently wiped
        // everything between the stored position and the end of the document.
        const int startPos = m_streamingStartPosition;
        const int lastPos = document()->characterCount() - 1; // last valid position

        if (startPos > 0 && startPos <= lastPos) {
            QTextCursor cursor(document());
            cursor.setPosition(startPos);
            cursor.setPosition(lastPos, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
            cursor.insertHtml(parseMarkdown(streamingContent));
            cursor.insertHtml(QStringLiteral("<br>"));
        } else {
            // Position unknown (document was rebuilt underneath us). Appending is
            // safer than destroying or duplicating earlier history.
            appendHtml(parseMarkdown(streamingContent) + QStringLiteral("<br>"));
        }
    }

    scrollToBottom();
    m_streamingStartPosition = 0;
}

void ThreadView::setStreamingModel(const QString &model)
{
    m_streamingModel = model;
}

void ThreadView::scrollToBottom()
{
    QScrollBar *scrollBar = verticalScrollBar();
    scrollBar->setValue(scrollBar->maximum());
}

void ThreadView::clear()
{

    QTextBrowser::clear();
    m_codeBlocks.clear();
    m_streamingContent.clear();
    m_streamingStartPosition = 0;
    m_cursorTimer->stop();
    m_cursorVisible = true;
    m_cursorBlinkCount = 0;
    m_isFirstMessage = true;
}

void ThreadView::toggleCursor()
{
    m_cursorVisible = !m_cursorVisible;
    m_cursorBlinkCount++;
    
    if (m_cursorBlinkCount >= 3) {
        m_cursorTimer->stop();
    }
}

void ThreadView::loadMessages(const QList<LLMMessage> &messages)
{
    m_allMessages.clear();
    m_allMessages.reserve(messages.size());
    for (const auto &msg : messages) {
        m_allMessages.push_back(msg);
    }
    clear();
    
    const bool truncated = m_allMessages.size() > MAX_VISIBLE_MESSAGES;
    const int startIndex = truncated ? m_allMessages.size() - MAX_VISIBLE_MESSAGES : 0;
    
    if (truncated) {
        const int older = m_allMessages.size() - MAX_VISIBLE_MESSAGES;
        appendHtml(QString("<p style='font-style: italic; color: #666;'><a href='show-all'>%1</a></p>")
                   .arg(i18np("Show %1 older message...", "Show %1 older messages...", older)));
    }

    for (size_t i = static_cast<size_t>(startIndex); i < m_allMessages.size(); ++i) {
        // renderMessage() instead of the append methods: the vector is already
        // populated above, and append would push duplicates. This also makes the
        // anchors carry the true vector index instead of m_allMessages.size(),
        // which is what AgentPanel::onDeleteMessage() indexes with.
        renderMessage(static_cast<int>(i));
    }

    QTextCursor cursor = textCursor();
    cursor.movePosition(QTextCursor::End);
    setTextCursor(cursor);
}

void ThreadView::renderThread(const QList<LLMMessage> &messages)
{
    loadMessages(messages);
}

void ThreadView::setSource(const QUrl &name)
{
    QString urlStr = name.toString();
    if (urlStr == "show-all" || urlStr.startsWith("copy:") || urlStr.startsWith("delete:")) {
        onAnchorClicked(name);
        return;
    }
    QTextBrowser::setSource(name);
}

void ThreadView::onAnchorClicked(const QUrl &url)
{
    if (m_handlingAnchor) {
        return;
    }
    m_handlingAnchor = true;

    QString urlStr = url.toString();
    if (urlStr == "show-all") {
        QList<LLMMessage> messages;
        messages.reserve(m_allMessages.size());
        for (const auto &msg : m_allMessages) {
            messages.append(msg);
        }
        loadMessages(messages);
    } else if (urlStr.startsWith("copy:")) {
        QString id = urlStr.mid(5);
        if (m_codeBlocks.contains(id)) {
            QClipboard *clipboard = QApplication::clipboard();
            clipboard->setText(m_codeBlocks[id]);
        }
    } else if (urlStr.startsWith("delete:")) {
        QString id = urlStr.mid(7);
        emit deleteMessageRequested(id.toInt());
    }

    m_handlingAnchor = false;
}
