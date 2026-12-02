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

class ApplyDiffTool : public AgentTool
{
    Q_OBJECT

    ProjectSandbox *m_sandbox;

public:
    explicit ApplyDiffTool(QObject *parent = nullptr, ProjectSandbox *sandbox = nullptr) : AgentTool(parent), m_sandbox(sandbox) {}

    QString name() const override { return "apply_diff"; }
    QString description() const override {
        return i18n("Apply a diff patch - takes unified diff text and applies changes to file");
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


        QString resolvedPath;
        if (!m_sandbox->resolveExistingPath(path, &resolvedPath)) {
            return QJsonObject{
                {"error", i18n("Path is outside the project directory: %1", path)},
                {"success", false}
            };
        }

        if (diff.trimmed().isEmpty() || diff.toUtf8().size() > kMaxDiffBytes) {
            return QJsonObject{
                {"error", i18n("Diff content is missing or exceeds maximum size")},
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

private:
    QString applyUnifiedDiff(const QString &originalContent, const QString &diff, bool *ok) {
        if (ok) {
            *ok = false;
        }

        const bool hadTrailingNewline = originalContent.endsWith(QLatin1Char('\n'));
        QStringList origLines = originalContent.split(QLatin1Char('\n'));
        if (hadTrailingNewline && !origLines.isEmpty() && origLines.last().isEmpty()) {
            origLines.removeLast();
        }

        static const QRegularExpression hunkHeaderRe(
            QStringLiteral("^@@ -(\\d+)(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@")
        );

        const QStringList diffLines = diff.split(QLatin1Char('\n'));
        QStringList output;
        int origIndex = 0;
        bool sawHunk = false;

        int i = 0;
        while (i < diffLines.size()) {
            const QString &line = diffLines.at(i);

            if (line.startsWith(QStringLiteral("diff "))
                || line.startsWith(QStringLiteral("index "))
                || line.startsWith(QStringLiteral("--- "))
                || line.startsWith(QStringLiteral("+++ "))) {
                ++i;
                continue;
            }

            const QRegularExpressionMatch match = hunkHeaderRe.match(line);
            if (!match.hasMatch()) {
                if (!sawHunk && line.trimmed().isEmpty()) {
                    ++i;
                    continue;
                }
                return QString();
            }

            sawHunk = true;
            const int oldStart = qMax(0, match.captured(1).toInt() - 1);
            if (oldStart < origIndex || oldStart > origLines.size()) {
                return QString();
            }

            while (origIndex < oldStart) {
                output.append(origLines.at(origIndex++));
            }

            ++i;
            while (i < diffLines.size()) {
                const QString &hunkLine = diffLines.at(i);
                if (hunkLine.startsWith(QStringLiteral("@@ ")) || hunkLine.startsWith(QStringLiteral("diff "))) {
                    break;
                }
                if (hunkLine.startsWith(QStringLiteral("\\ No newline at end of file"))) {
                    ++i;
                    continue;
                }
                if (hunkLine.isEmpty()) {
                    return QString();
                }

                const QChar prefix = hunkLine.at(0);
                const QString body = hunkLine.mid(1);

                if (prefix == QLatin1Char(' ')) {
                    if (origIndex >= origLines.size() || origLines.at(origIndex) != body) {
                        return QString();
                    }
                    output.append(body);
                    ++origIndex;
                } else if (prefix == QLatin1Char('-')) {
                    if (origIndex >= origLines.size() || origLines.at(origIndex) != body) {
                        return QString();
                    }
                    ++origIndex;
                } else if (prefix == QLatin1Char('+')) {
                    output.append(body);
                } else {
                    return QString();
                }
                ++i;
            }
        }

        if (!sawHunk) {
            return QString();
        }

        while (origIndex < origLines.size()) {
            output.append(origLines.at(origIndex++));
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
