#ifndef WRITEFILETOOL_H
#define WRITEFILETOOL_H

#include "../toolregistry.h"
#include "../ui/diffpreviewdialog.h"
#include "../projectsandbox.h"
#include <KLocalizedString>
#include <QApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>
#include <QThread>

/**
 * Creates a file that does not exist yet.
 *
 * Counterpart to edit_file, not a superset of it: edit_file/apply_diff/
 * batched_edits all resolve through ProjectSandbox::resolveExistingPath() and
 * refuse a missing target, so nothing in the plugin could create a file.
 *
 * Two invariants shape execute():
 *   I1 - every sandbox/limit check runs before the first filesystem mutation.
 *   I2 - nothing is mutated before the user accepts the diff preview; that is
 *        why parent-directory creation cannot happen while resolving the path.
 */
class WriteFileTool : public AgentTool
{
    Q_OBJECT

    ProjectSandbox *m_sandbox;

public:
    explicit WriteFileTool(QObject *parent = nullptr, ProjectSandbox *sandbox = nullptr)
        : AgentTool(parent), m_sandbox(sandbox) {}

    QString name() const override { return QStringLiteral("write_file"); }

    QString description() const override {
        return QStringLiteral("Create a NEW file and write content into it. "
                              "Fails if the file already exists unless overwrite=true - "
                              "use edit_file or apply_diff to change existing files instead. "
                              "Always shows a diff preview for user confirmation.");
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;

        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Path of the file to create (project-relative or absolute)");
        properties["path"] = pathProp;

        QJsonObject contentProp;
        contentProp["type"] = "string";
        contentProp["description"] = i18n("Full file content to write (UTF-8)");
        properties["content"] = contentProp;

        QJsonObject overwriteProp;
        overwriteProp["type"] = "boolean";
        overwriteProp["description"] = i18n("If true, replace an existing file (a backup is created)");
        overwriteProp["default"] = false;
        properties["overwrite"] = overwriteProp;

        QJsonObject parentProp;
        parentProp["type"] = "boolean";
        parentProp["description"] = i18n("If true, create missing parent directories");
        parentProp["default"] = false;
        properties["create_parent_dirs"] = parentProp;

        schema["properties"] = properties;
        schema["required"] = QJsonArray{"path", "content"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        static constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024; // 2 MiB

        const QString path = args["path"].toString().trimmed();
        const bool overwrite = args["overwrite"].toBool(false);
        const bool createParents = args["create_parent_dirs"].toBool(false);

        if (path.isEmpty() || path.contains(QChar::Null)) {
            return makeError(i18n("File path cannot be empty"));
        }

        // Distinguish "content omitted" from "content intentionally empty":
        // both arrive as an empty QString here.
        if (!args.contains(QStringLiteral("content"))) {
            return makeError(i18n("Content is required"));
        }
        const QString content = args["content"].toString();

        if (content.contains(QChar::Null)) {
            return makeError(i18n("Content contains a NUL byte - binary content is not supported"));
        }

        const qsizetype byteCount = content.toUtf8().size();
        if (byteCount > kMaxFileBytes) {
            return makeError(i18n("Content exceeds maximum file size (%1 bytes): %2 bytes",
                                  kMaxFileBytes, byteCount));
        }

        if (!m_sandbox) {
            return makeError(i18n("No project sandbox available"));
        }
        if (m_sandbox->projectRoot().isEmpty()) {
            return makeError(i18n("No project directory is open"));
        }

        QString resolvedPath;
        QString resolveError;
        if (!resolveForCreate(path, createParents, &resolvedPath, &resolveError)) {
            return makeError(resolveError);
        }

        // isSymLink() before exists(): a dangling symlink reports exists()==false
        // and must still be refused rather than replaced.
        const QFileInfo info(resolvedPath);
        if (info.isSymLink()) {
            return makeError(i18n("Refusing to write through a symbolic link: %1", resolvedPath));
        }

        const bool existed = info.exists();
        if (existed && !info.isFile()) {
            return makeError(i18n("A directory or special file already exists at path: %1", resolvedPath));
        }
        if (existed && !overwrite) {
            return makeError(i18n("File already exists: %1 - use edit_file to modify it, or pass overwrite=true",
                                  resolvedPath));
        }
        if (existed && content.isEmpty()) {
            return makeError(i18n("Refusing to truncate an existing file to empty content: %1", resolvedPath));
        }

        const QDir parentDir = QFileInfo(resolvedPath).absoluteDir();
        const bool parentExists = parentDir.exists();

        // I2: nothing has been created, copied or written yet.
        if (!requestPreview(resolvedPath, content)) {
            return makeError(i18n("Write rejected by user"));
        }

        // Backup only when something is being replaced; a fresh create has
        // nothing to preserve. Unlike edit_file/apply_diff we abort if the
        // backup cannot be made - overwriting without a fallback would be
        // silent data loss.
        QString backupPath;
        if (existed) {
            const QString candidate = resolvedPath + QStringLiteral(".bak.")
                + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
            QString safeBackupPath;
            if (!m_sandbox->resolveNewPath(candidate, &safeBackupPath)) {
                return makeError(i18n("Backup path is outside the project directory: %1", candidate));
            }
            if (!QFile::copy(resolvedPath, safeBackupPath)) {
                return makeError(i18n("Failed to create a backup before overwrite: %1", safeBackupPath));
            }
            backupPath = safeBackupPath;
        }

        if (!parentExists) {
            if (!QDir().mkpath(parentDir.absolutePath())) {
                return makeError(i18n("Failed to create parent directory: %1", parentDir.absolutePath()));
            }
            // TOCTOU guard: now that the parents exist, canonicalisation is
            // possible, so containment can be re-proven. A symlink swapped in
            // between resolving and creating would fail here. We keep writing
            // to the previewed path string so the user gets what they saw.
            QString revalidated;
            if (!m_sandbox->resolveNewPath(resolvedPath, &revalidated)) {
                return makeError(i18n("Path left the project directory while creating parent directories: %1",
                                      resolvedPath));
            }
        }

        QString writeError;
        if (!writeAtomically(resolvedPath, content, &writeError)) {
            return makeError(writeError);
        }

        const int lineCount = content.isEmpty()
            ? 0
            : static_cast<int>(content.count(QLatin1Char('\n')) + 1);

        return QJsonObject{
            {"success", true},
            {"path", resolvedPath},
            {"bytes", static_cast<qint64>(byteCount)},
            {"lines", lineCount},
            {"created", !existed},
            {"overwritten", existed},
            {"backup", backupPath}
        };
    }

    bool requiresPermission() const override { return true; }

    // Shows a modal DiffPreviewDialog; see EditFileTool::requiresGuiThread().
    bool requiresGuiThread() const override { return true; }

private:
    static QJsonObject makeError(const QString &error)
    {
        return QJsonObject{
            {"success", false},
            {"error", error}
        };
    }

    // ProjectSandbox::resolveNewPath() canonicalises the parent directory, so it
    // fails - with a misleading "outside the project" message - when that
    // directory does not exist yet. This distinguishes "not created yet" from
    // "deliberately outside the project" using only the sandbox's public API:
    // walk up to the nearest existing ancestor, prove *that* is inside the
    // root, then re-append the remaining segments.
    bool resolveForCreate(const QString &inputPath, bool createParents,
                          QString *resolvedOut, QString *errorOut) const
    {
        if (m_sandbox->resolveNewPath(inputPath, resolvedOut)) {
            return true;
        }

        const QString root = m_sandbox->projectRoot();
        const QString absolute = QDir::isAbsolutePath(inputPath)
            ? QDir::cleanPath(inputPath)
            : QDir(root).absoluteFilePath(inputPath);

        const QString fileName = QFileInfo(absolute).fileName();
        if (absolute.isEmpty() || fileName.isEmpty()
            || fileName == QLatin1String(".") || fileName == QLatin1String("..")) {
            if (errorOut) {
                *errorOut = i18n("Invalid file path: %1", inputPath);
            }
            return false;
        }

        QString ancestor = QFileInfo(absolute).absolutePath();
        while (!ancestor.isEmpty() && !QFileInfo::exists(ancestor)) {
            const QString next = QFileInfo(ancestor).absolutePath();
            if (next == ancestor) {
                ancestor.clear();
                break;
            }
            ancestor = next;
        }

        QString resolvedAncestor;
        if (ancestor.isEmpty() || !m_sandbox->resolveExistingPath(ancestor, &resolvedAncestor)) {
            if (errorOut) {
                *errorOut = i18n("Path is outside the project directory: %1", inputPath);
            }
            return false;
        }

        const QString remainder = QDir(resolvedAncestor).relativeFilePath(absolute);
        // Compare against "../" rather than a bare ".." prefix: a legitimate
        // directory literally named "..foo" would otherwise be rejected as
        // being outside the project.
        if (remainder.isEmpty() || remainder == QLatin1String(".")
            || remainder == QLatin1String("..")
            || remainder.startsWith(QStringLiteral("../"))) {
            if (errorOut) {
                *errorOut = i18n("Path is outside the project directory: %1", inputPath);
            }
            return false;
        }

        if (!createParents) {
            if (errorOut) {
                *errorOut = i18n("Parent directory does not exist: %1 - set create_parent_dirs=true "
                                 "or call create_directory first", inputPath);
            }
            return false;
        }

        if (resolvedOut) {
            *resolvedOut = QDir(resolvedAncestor).filePath(remainder);
        }
        return true;
    }

    // DiffPreviewDialog must run on the GUI thread. This tool declares
    // requiresGuiThread(), so ToolRegistry executes it synchronously on the
    // GUI thread and the dialog runs directly; the marshalling below is only a
    // defensive fallback for direct calls from elsewhere. An empty "original"
    // renders as an all-added diff.
    bool requestPreview(const QString &resolvedPath, const QString &content) const
    {
        int dialogResult = QDialog::Rejected;
        auto showDialog = [&]() {
            DiffPreviewDialog dlg(resolvedPath, QString(), content);
            dialogResult = dlg.exec();
        };

        if (!qApp || QThread::currentThread() == qApp->thread()) {
            showDialog();
        } else if (!QMetaObject::invokeMethod(qApp, showDialog, Qt::BlockingQueuedConnection)) {
            return false;   // fail closed
        }

        return dialogResult == QDialog::Accepted;
    }

    bool writeAtomically(const QString &resolvedPath, const QString &content, QString *errorOut) const
    {
        QSaveFile saveFile(resolvedPath);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            if (errorOut) {
                *errorOut = i18n("Cannot open file for writing (%1): %2",
                                 saveFile.errorString(), resolvedPath);
            }
            return false;
        }

        QTextStream out(&saveFile);
        out.setEncoding(QStringConverter::Utf8);
        out << content;
        out.flush();

        if (out.status() != QTextStream::Ok || !saveFile.commit()) {
            if (errorOut) {
                *errorOut = i18n("Failed to write file: %1", resolvedPath);
            }
            return false;
        }

        return true;
    }
};

#endif // WRITEFILETOOL_H
