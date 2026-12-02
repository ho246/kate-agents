#include "batchededitstool.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>
#include <KLocalizedString>

BatchedEditTool::BatchedEditTool(QObject *parent, ProjectSandbox *sandbox)
    : AgentTool(parent), m_sandbox(sandbox)
{
}

QString BatchedEditTool::name() const
{
    return QStringLiteral("batched_edits");
}

QString BatchedEditTool::description() const
{
    return i18n(
        "Apply multiple file edits in a single batch. "
        "Each edit specifies a file path, an old string to find, and a new string to replace it with. "
        "All edits are applied atomically - if any edit fails, none are applied. "
        "Use this for coordinated multi-file changes like refactoring or updating configurations."
    );
}

QJsonObject BatchedEditTool::parametersSchema() const
{
    QJsonObject occurrenceObj;
    occurrenceObj["type"] = "integer";
    occurrenceObj["description"] = "Which occurrence to replace (0=first, -1=all). Default: 0";
    occurrenceObj["default"] = 0;
    
    QJsonObject fileObj;
    fileObj["type"] = "string";
    fileObj["description"] = "Path to the file to edit (relative or absolute)";
    
    QJsonObject oldStringObj;
    oldStringObj["type"] = "string";
    oldStringObj["description"] = "Text to find in the file";
    
    QJsonObject newStringObj;
    newStringObj["type"] = "string";
    newStringObj["description"] = "Text to replace oldString with";
    
    QJsonObject editsItemProps;
    editsItemProps["file"] = fileObj;
    editsItemProps["oldString"] = oldStringObj;
    editsItemProps["newString"] = newStringObj;
    editsItemProps["occurrence"] = occurrenceObj;
    
    QJsonObject editsItem;
    editsItem["type"] = "object";
    editsItem["properties"] = editsItemProps;
    QJsonArray requiredEditFields;
    requiredEditFields.append("file");
    requiredEditFields.append("oldString");
    requiredEditFields.append("newString");
    editsItem["required"] = requiredEditFields;
    
    QJsonObject editsProp;
    editsProp["type"] = "array";
    editsProp["description"] = "List of file edits to apply";
    editsProp["items"] = editsItem;
    
    QJsonObject properties;
    properties["edits"] = editsProp;
    
    QJsonObject schema;
    schema["type"] = "object";
    schema["properties"] = properties;
    QJsonArray requiredFields;
    requiredFields.append("edits");
    schema["required"] = requiredFields;
    
    return schema;
}

static QJsonObject makeError(const QString &error)
{
    QJsonObject obj;
    obj["success"] = false;
    obj["error"] = error;
    return obj;
}

static QJsonObject makeSuccess(const QString &message, const QVector<QString> &files)
{
    QJsonObject obj;
    obj["success"] = true;
    obj["message"] = message;
    QJsonArray arr;
    for (const QString &f : files) {
        arr.append(f);
    }
    obj["files"] = arr;
    return obj;
}

namespace {
bool applySingleEdit(QString &content, const QString &oldString, const QString &newString, int occurrence)
{
    if (occurrence < -1 || oldString.isEmpty()) {
        return false;
    }

    if (occurrence == -1) {
        if (!content.contains(oldString)) {
            return false;
        }
        content.replace(oldString, newString);
        return true;
    }

    int pos = content.indexOf(oldString);
    int matchIndex = 0;
    while (pos != -1) {
        if (matchIndex == occurrence) {
            content.replace(pos, oldString.size(), newString);
            return true;
        }
        pos = content.indexOf(oldString, pos + qMax(1, oldString.size()));
        ++matchIndex;
    }

    return false;
}
} // namespace

QJsonObject BatchedEditTool::execute(const QJsonObject &args)
{
    QJsonArray edits = args["edits"].toArray();
    
    if (edits.isEmpty()) {
        return makeError(i18n("No edits provided"));
    }
    
    struct FileState {
        QString originalContent;
        QString workingContent;
    };

    QHash<QString, FileState> fileStates;
    QStringList fileOrder;

    for (const QJsonValue &editVal : edits) {
        if (!editVal.isObject()) {
            return makeError(i18n("Invalid edit entry: expected an object"));
        }

        const QJsonObject edit = editVal.toObject();
        const QString filePath = edit[QStringLiteral("file")].toString().trimmed();
        const QString oldString = edit[QStringLiteral("oldString")].toString();
        const QString newString = edit[QStringLiteral("newString")].toString();
        const int occurrence = edit[QStringLiteral("occurrence")].toInt(0);

        if (filePath.isEmpty() || oldString.isEmpty()) {
            return makeError(i18n("Invalid edit: file and oldString are required"));
        }

        if (occurrence < -1) {
            return makeError(i18n("Invalid occurrence index (%1) for %2", occurrence, filePath));
        }

        QString fullPath;
        if (!m_sandbox->resolveExistingPath(filePath, &fullPath)) {
            return QJsonObject{
                {"error", i18n("Path is outside the project directory: %1", filePath)},
                {"success", false}
            };
        }
        // if (!QDir::isAbsolutePath(fullPath)) {
        //     fullPath = QDir::current().absoluteFilePath(filePath);
        // }
        // fullPath = QDir::cleanPath(fullPath);

        const QFileInfo info(fullPath);
        if (!info.exists() || !info.isFile()) {
            return makeError(i18n("File does not exist or is not a regular file: %1", fullPath));
        }

        if (!fileStates.contains(fullPath)) {
            QFile file(fullPath);
            if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                return makeError(i18n("Cannot read file: %1", fullPath));
            }
            QTextStream in(&file);
            in.setEncoding(QStringConverter::Utf8);
            const QString content = in.readAll();
            file.close();

            fileStates.insert(fullPath, FileState{content, content});
            fileOrder.append(fullPath);
        }

        FileState &state = fileStates[fullPath];
        if (!applySingleEdit(state.workingContent, oldString, newString, occurrence)) {
            return makeError(i18n("Could not apply edit (occurrence %1) for text in %2", occurrence, fullPath));
        }
    }

    QStringList modifiedFiles;
    for (const QString &path : fileOrder) {
        const FileState &state = fileStates[path];
        if (state.workingContent == state.originalContent) {
            continue;
        }

        QSaveFile saveFile(path);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return makeError(i18n("Cannot open file for writing: %1", path));
        }

        QTextStream out(&saveFile);
        out.setEncoding(QStringConverter::Utf8);
        out << state.workingContent;
        out.flush();

        if (out.status() != QTextStream::Ok || !saveFile.commit()) {
            return makeError(i18n("Failed to write to file: %1", path));
        }

        modifiedFiles.append(path);
    }

    const QString msg = i18n("Successfully applied %1 edits across %2 modified files",
                             edits.size(), modifiedFiles.size());
    return makeSuccess(msg, modifiedFiles);
}

bool BatchedEditTool::requiresPermission() const { return true; }
