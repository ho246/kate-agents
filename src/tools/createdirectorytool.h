#ifndef CREATEDIRECTORYTOOL_H
#define CREATEDIRECTORYTOOL_H


#include "../toolregistry.h"
#include <KLocalizedString>
#include <QDir>
#include <QFileInfo>

class CreateDirectoryTool : public AgentTool
{
    Q_OBJECT

public:
    explicit CreateDirectoryTool(QObject *parent = nullptr) : AgentTool(parent) {}

    QString name() const override { return "create_directory"; }

    QString description() const override {
        return i18n("Create a new directory - takes path, creates parent dirs if needed");
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;
        
        QJsonObject pathProp;
        pathProp["type"] = "string";
        pathProp["description"] = i18n("Path of the directory to create");
        properties["path"] = pathProp;
        
        schema["properties"] = properties;
        schema["required"] = QJsonArray{"path"};
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        const QString path = args["path"].toString().trimmed();
        if (path.isEmpty() || path.contains(QChar::Null)) {
            return QJsonObject{
                {"success", false},
                {"error", i18n("Directory path cannot be empty")}
            };
        }

        const QFileInfo info(path);
        if (info.exists()) {
            if (info.isDir()) {
                return QJsonObject{
                    {"success", true},
                    {"already_exists", true},
                    {"message", i18n("Directory already exists: %1", path)},
                    {"path", info.absoluteFilePath()}
                };
            }
            return QJsonObject{
                {"success", false},
                {"error", i18n("A non-directory entry already exists at path: %1", path)}
            };
        }
        
        QDir dir;
        if (!dir.mkpath(path)) {
            return QJsonObject{
                {"success", false},
                {"error", i18n("Failed to create directory: %1", path)}
            };
        }

        const QString absPath = QFileInfo(path).absoluteFilePath();
        return QJsonObject{
            {"success", true},
            {"already_exists", false},
            {"message", i18n("Directory created successfully: %1", absPath)},
            {"path", absPath}
        };
    }

    bool requiresPermission() const override { return true; }
};

#endif
