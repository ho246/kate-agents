#ifndef APPLYDIFFTOOL_H
#define APPLYDIFFTOOL_H

#include "../toolregistry.h"
#include "../ui/diffpreviewdialog.h"
#include "../projectsandbox.h"
#include <KLocalizedString>
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>
#include <QThread>
#include <QList>

class ApplyDiffTool : public AgentTool
{
    Q_OBJECT

    ProjectSandbox *m_sandbox;

public:
    explicit ApplyDiffTool(QObject *parent = nullptr, ProjectSandbox *sandbox = nullptr) : AgentTool(parent), m_sandbox(sandbox) {}

    QString name() const override { return "apply_diff"; }
    QString description() const override {
        return QStringLiteral("Apply a diff patch - takes unified diff text and applies changes to file"
                    "the file needs to exist, the patch is applied with positional tolerance,"
                    "and a backup file is being produced");
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;

        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Path of the file to modify");
        properties["path"] = pathProp;

        QJsonObject diffProp;
        diffProp["type"] = "string";
        diffProp["description"] = i18n("Unified diff to apply");
        properties["diff"] = diffProp;

        schema["properties"] = properties;
        schema["required"] = QJsonArray{"path", "diff"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        static constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024; // 2 MiB
        static constexpr qint64 kMaxDiffBytes = 1024 * 1024;      // 1 MiB

        const QString path = args["path"].toString().trimmed();
        const QString diff = args["diff"].toString();

        if (path.isEmpty()) {
            return QJsonObject{
                {"error", i18n("File path is required")},
                {"success", false}
            };
        }

        if (diff.trimmed().isEmpty() || diff.toUtf8().size() > kMaxDiffBytes) {
            return QJsonObject{
                {"error", i18n("Diff content is missing or exceeds maximum size")},
                {"success", false}
            };
        }

        if (!m_sandbox) {
            return QJsonObject{{"error", i18n("No project sandbox available")}, {"success", false}};
        }


        QString resolvedPath;
        if (!m_sandbox->resolveExistingPath(path, &resolvedPath)) {
            return QJsonObject{
                {"error", i18n("Path is outside the project directory: %1", path)},
                {"success", false}
            };
        }

        const QFileInfo info(resolvedPath);
        if (!info.exists() || !info.isFile()) {
            return QJsonObject{
                {"error", i18n("File does not exist or is not a regular file: %1", resolvedPath)},
                {"success", false}
            };
        }

        if (info.size() > kMaxFileBytes) {
            return QJsonObject{
                {"error", i18n("File exceeds maximum patchable size (%1 bytes): %2", kMaxFileBytes, resolvedPath)},
                {"success", false}
            };
        }

        QFile file(resolvedPath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return QJsonObject{
                {"error", i18n("Cannot read file (%1): %2", file.errorString(), resolvedPath)},
                {"success", false}
            };
        }

        QTextStream in(&file);
        in.setEncoding(QStringConverter::Utf8);
        const QString content = in.readAll();
        file.close();

        bool ok = false;
        const QString modifiedContent = applyUnifiedDiff(content, diff, &ok);
        if (!ok) {
            return QJsonObject{
                {"error", i18n("Failed to apply diff. The patch may not apply cleanly.")},
                {"success", false}
            };
        }

        int dialogResult = QDialog::Rejected;
        auto showDialog = [&]() {
            DiffPreviewDialog dlg(resolvedPath, content, modifiedContent);
            dialogResult = dlg.exec();
        };

        if (!qApp || QThread::currentThread() == qApp->thread()) {
            showDialog();
        } else {
            QMetaObject::invokeMethod(qApp, showDialog, Qt::BlockingQueuedConnection);
        }

        if (dialogResult != QDialog::Accepted) {
            return QJsonObject{
                {"error", i18n("Diff rejected by user")},
                {"success", false}
            };
        }

        const QString backupPath = resolvedPath + QStringLiteral(".bak.")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
                QString safeBackupPath;
        if (!m_sandbox->resolveNewPath(backupPath, &safeBackupPath)) {
            return QJsonObject{
                {"error", i18n("Backup path is outside the project directory: %1", backupPath)},
                {"success", false}
            };
        }
        const bool backupOk = QFile::copy(resolvedPath, safeBackupPath);

        QSaveFile saveFile(resolvedPath);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return QJsonObject{
                {"error", i18n("Cannot open file for writing (%1): %2", saveFile.errorString(), resolvedPath)},
                {"success", false}
            };
        }

        QTextStream out(&saveFile);
        out.setEncoding(QStringConverter::Utf8);
        out << modifiedContent;
        out.flush();

        if (out.status() != QTextStream::Ok || !saveFile.commit()) {
            return QJsonObject{
                {"error", i18n("Failed to write updated content to file: %1", resolvedPath)},
                {"success", false}
            };
        }

        return QJsonObject{
            {"success", true},
            {"message", i18n("Diff applied successfully to %1", resolvedPath)},
            {"path", resolvedPath},
            {"backup", backupOk ? safeBackupPath : QString()}
        };
    }

    bool requiresPermission() const override { return true; }

    // Shows a modal DiffPreviewDialog; see EditFileTool::requiresGuiThread().
    bool requiresGuiThread() const override { return true; }

private:
    struct HunkLine {
        QChar prefix;   // ' ' = context, '-' = removed, '+' = added
        QString body;
    };

    static bool hunkMatchesAt(const QStringList &lines, int at, const QList<HunkLine> &hunk)
    {
        int pos = at;
        for (const HunkLine &hl : hunk) {
            if (hl.prefix == QLatin1Char('+')) {
                continue;
            }
            if (pos < 0 || pos >= lines.size() || lines.at(pos) != hl.body) {
                return false;
            }
            ++pos;
        }
        return true;
    }

    // Header line numbers are a hint, not a promise: try the advertised spot,
    // then fan outwards so a stale offset still applies.
    static int locateHunk(const QStringList &lines, const QList<HunkLine> &hunk,
                          int expected, int minIndex)
    {
        expected = qBound(minIndex, expected, lines.size());
        if (hunkMatchesAt(lines, expected, hunk)) {
            return expected;
        }
        for (int d = 1; d <= lines.size(); ++d) {
            if (expected - d >= minIndex && hunkMatchesAt(lines, expected - d, hunk)) {
                return expected - d;
            }
            if (expected + d <= lines.size() && hunkMatchesAt(lines, expected + d, hunk)) {
                return expected + d;
            }
        }
        return -1;
    }

    static bool isHunkBoundary(const QString &line, bool countsSatisfied)
    {
        if (line.startsWith(QLatin1Char('@')) || line.startsWith(QStringLiteral("diff "))) {
            return true;
        }
        // "--- "/"+++ " only starts a new file once the counts are met;
        // before that it is ordinary hunk content.
        return countsSatisfied
            && (line.startsWith(QStringLiteral("--- "))
                || line.startsWith(QStringLiteral("+++ ")));
    }

    QString applyUnifiedDiff(const QString &originalContent, const QString &diff, bool *ok)
    {
        if (ok) {
            *ok = false;
        }

        const bool hadTrailingNewline = originalContent.endsWith(QLatin1Char('\n'));
        QStringList origLines = originalContent.isEmpty()
            ? QStringList()
            : originalContent.split(QLatin1Char('\n'));
        if (hadTrailingNewline && !origLines.isEmpty() && origLines.last().isEmpty()) {
            origLines.removeLast();
        }

        static const QRegularExpression hunkHeaderRe(
            QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@")
        );

        QStringList diffLines = diff.split(QLatin1Char('\n'));
        // A blank line at the very end is the diff's own terminating newline,
        // not hunk content. Treating it as content aborted every patch.
        while (!diffLines.isEmpty() && diffLines.last().isEmpty()) {
            diffLines.removeLast();
        }

        QStringList output;
        int sourceIndex = 0;   // first original line not yet emitted
        int searchFloor = 0;   // keeps hunks in file order
        bool sawHunk = false;

        int i = 0;
        while (i < diffLines.size()) {
            QString line = diffLines.at(i);
            if (line.endsWith(QLatin1Char('\r'))) {
                line.chop(1);
            }

            if (line.startsWith(QStringLiteral("diff "))
                || line.startsWith(QStringLiteral("index "))
                || line.startsWith(QStringLiteral("--- "))
                || line.startsWith(QStringLiteral("+++ "))) {
                ++i;
                continue;
            }

            const QRegularExpressionMatch match = hunkHeaderRe.match(line);
            if (!match.hasMatch()) {
                if (line.trimmed().isEmpty()) {
                    ++i;
                    continue;
                }
                return QString();
            }

            sawHunk = true;
            const int oldStart = match.captured(1).toInt();
            const int oldCount = match.captured(2).isEmpty() ? 1 : match.captured(2).toInt();
            const int newCount = match.captured(4).isEmpty() ? 1 : match.captured(4).toInt();
            const int expected = oldStart > 0 ? oldStart - 1 : 0;

            ++i;
            QList<HunkLine> hunk;
            int oldSeen = 0;
            int newSeen = 0;
            while (i < diffLines.size()) {
                QString hunkLine = diffLines.at(i);
                if (hunkLine.endsWith(QLatin1Char('\r'))) {
                    hunkLine.chop(1);
                }

                if (hunkLine.startsWith(QLatin1Char('\\'))) {
                    ++i;   // "\ No newline at end of file"
                    continue;
                }

                const bool countsSatisfied = oldSeen >= oldCount && newSeen >= newCount;

                if (hunkLine.isEmpty()) {
                    if (countsSatisfied) {
                        int j = i + 1;
                        while (j < diffLines.size() && diffLines.at(j).trimmed().isEmpty()) {
                            ++j;
                        }
                        if (j >= diffLines.size()) {
                            i = j;
                            break;
                        }
                        QString next = diffLines.at(j);
                        if (next.endsWith(QLatin1Char('\r'))) {
                            next.chop(1);
                        }
                        if (isHunkBoundary(next, true)) {
                            i = j;
                            break;
                        }
                    }
                    // Context line whose leading space was stripped in transit.
                    hunk.append(HunkLine{QLatin1Char(' '), QString()});
                    ++i;
                    continue;
                }

                if (isHunkBoundary(hunkLine, countsSatisfied)) {
                    break;
                }

                const QChar prefix = hunkLine.at(0);
                if (prefix != QLatin1Char(' ') && prefix != QLatin1Char('-')
                    && prefix != QLatin1Char('+')) {
                    return QString();
                }

                hunk.append(HunkLine{prefix, hunkLine.mid(1)});
                if (prefix != QLatin1Char('+')) {
                    ++oldSeen;
                }
                if (prefix != QLatin1Char('-')) {
                    ++newSeen;
                }
                ++i;
            }

            while (!hunk.isEmpty() && hunk.last().prefix == QLatin1Char(' ')
                   && hunk.last().body.isEmpty()) {
                hunk.removeLast();
            }

            const int hunkStart = locateHunk(origLines, hunk, expected, searchFloor);
            if (hunkStart < 0) {
                return QString();
            }

            while (sourceIndex < hunkStart) {
                output.append(origLines.at(sourceIndex++));
            }

            int pos = hunkStart;
            for (const HunkLine &hl : hunk) {
                if (hl.prefix != QLatin1Char('-')) {
                    output.append(hl.body);
                }
                if (hl.prefix != QLatin1Char('+')) {
                    ++pos;
                }
            }
            sourceIndex = pos;
            searchFloor = pos;
        }

        if (!sawHunk) {
            return QString();
        }

        while (sourceIndex < origLines.size()) {
            output.append(origLines.at(sourceIndex++));
        }

        if (ok) {
            *ok = true;
        }

        QString result = output.join(QLatin1Char('\n'));
        if (hadTrailingNewline && !result.isEmpty()) {
            result.append(QLatin1Char('\n'));
        }
        return result;
    }

};

#endif
