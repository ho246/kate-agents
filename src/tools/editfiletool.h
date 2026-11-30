#ifndef EDITFILETOOL_H
#define EDITFILETOOL_H

#include "../toolregistry.h"
#include "../ui/diffpreviewdialog.h"
#include <KLocalizedString>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringConverter>
#include <QTextStream>

class EditFileTool : public AgentTool
{
    Q_OBJECT

public:
    explicit EditFileTool(QObject *parent = nullptr) : AgentTool(parent) {}

    QString name() const override { return "edit_file"; }
    QString description() const override {
        return i18n("Edit a file - specify file path, old text to find, and new text to replace it with");
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;
        
        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Path of the file to edit");
        properties["path"] = pathProp;
        
        QJsonObject oldTextProp;
        oldTextProp["type"] = "string";
        oldTextProp["description"] = i18n("Existing text to find");
        properties["old_text"] = oldTextProp;
        
        QJsonObject newTextProp;
        newTextProp["type"] = "string";
        newTextProp["description"] = i18n("New text to insert");
        properties["new_text"] = newTextProp;
        
        QJsonObject replaceAllProp;
        replaceAllProp["type"] = "boolean";
        replaceAllProp["description"] = i18n("If true, replace all occurrences");
        replaceAllProp["default"] = false;
        properties["replace_all"] = replaceAllProp;
        
        schema["properties"] = properties;
        schema["required"] = QJsonArray{"path", "old_text", "new_text"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        static constexpr qint64 kMaxFileBytes = 2 * 1024 * 1024; // 2 MiB

        const QString path = args["path"].toString().trimmed();
        const QString oldText = args["old_text"].toString();
        const QString newText = args["new_text"].toString();
        const bool replaceAll = args["replace_all"].toBool(false);

        if (path.isEmpty()) {
            return QJsonObject{
                {"error", i18n("File path cannot be empty")},
                {"success", false}
            };
        }

        if (oldText.isEmpty()) {
            return QJsonObject{
                {"error", i18n("old_text cannot be empty")},
                {"success", false}
            };
        }

        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            return QJsonObject{
                {"error", i18n("File does not exist or is not a regular file: %1", path)},
                {"success", false}
            };
        }

        if (info.size() > kMaxFileBytes) {
            return QJsonObject{
                {"error", i18n("File exceeds maximum editable size (%1 bytes): %2", kMaxFileBytes, path)},
                {"success", false}
            };
        }

        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return QJsonObject{
                {"error", i18n("Cannot open file (%1): %2", file.errorString(), path)},
                {"success", false}
            };
        }

        QTextStream in(&file);
        in.setEncoding(QStringConverter::Utf8);
        const QString content = in.readAll();
        file.close();

        if (content.isEmpty()) {
            return QJsonObject{
                {"warning", i18n("File is empty - refusing to overwrite an empty file")},
                {"success", false}
            };
        }

        const int count = content.count(oldText);
        if (count == 0) {
            return QJsonObject{
                {"error", i18n("Text to replace not found in file")},
                {"success", false}
            };
        }

        if (!replaceAll && count > 1) {
            return QJsonObject{
                {"warning", i18n("Found %1 occurrences. Use replace_all=true to replace all.", count)},
                {"success", false}
            };
        }

        QString newContent = content;
        if (replaceAll) {
            newContent.replace(oldText, newText, Qt::CaseSensitive);
        } else {
            const int idx = newContent.indexOf(oldText, 0, Qt::CaseSensitive);
            newContent.replace(idx, oldText.size(), newText);
        }

        // Ensure UI dialog runs on the GUI thread if invoked from a worker thread
        int dialogResult = QDialog::Rejected;
        auto showDialog = [&]() {
            DiffPreviewDialog dlg(path, content, newContent);
            dialogResult = dlg.exec();
        };
        if (QThread::currentThread() == qApp->thread()) {
            showDialog();
        } else {
            QMetaObject::invokeMethod(qApp, showDialog, Qt::BlockingQueuedConnection);
        }

        if (dialogResult != QDialog::Accepted) {
            return QJsonObject{
                {"error", i18n("Edit rejected by user")},
                {"success", false}
            };
        }

        const QString backupPath = path + QStringLiteral(".bak.")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        const bool backupOk = QFile::copy(path, backupPath);

        QSaveFile saveFile(path);
        if (!saveFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return QJsonObject{
                {"error", i18n("Cannot open file for writing (%1): %2", saveFile.errorString(), path)},
                {"success", false}
            };
        }

        QTextStream out(&saveFile);
        out.setEncoding(QStringConverter::Utf8);
        out << newContent;
        out.flush();

        if (out.status() != QTextStream::Ok || !saveFile.commit()) {
            return QJsonObject{
                {"error", i18n("Failed to write updated content to file: %1", path)},
                {"success", false}
            };
        }

        return QJsonObject{
            {"success", true},
            {"path", path},
            {"replacements", replaceAll ? count : 1},
            {"backup", backupOk ? backupPath : QString()}
        };
    }

    bool requiresPermission() const override { return true; }
};

#endif
