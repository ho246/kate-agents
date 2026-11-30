#ifndef DIAGNOSTICSTOOL_H
#define DIAGNOSTICSTOOL_H

#include "../toolregistry.h"
#include <KLocalizedString>
#include <KTextEditor/Document>
#include <KTextEditor/MainWindow>
#include <QPointer>

class DiagnosticsTool : public AgentTool
{
    Q_OBJECT

public:
    explicit DiagnosticsTool(QObject *parent = nullptr) : AgentTool(parent) {}

    QString name() const override { return "diagnostics"; }
    QString description() const override {
        return i18n("Get code errors and warnings for an optional file path or open documents");
    }

    void setMainWindow(KTextEditor::MainWindow *mw) {
        m_mainWindow = mw;
    }

    QJsonObject parametersSchema() const override {
        QJsonObject schema;
        schema["type"] = "object";
        QJsonObject properties;

        QJsonObject filePathProp;
        filePathProp["type"] = "string";
        filePathProp["description"] = i18n("Path to the file to get diagnostics for (optional, defaults to open documents)");
        properties["file_path"] = filePathProp;

        schema["properties"] = properties;
        return schema;
    }

    QJsonObject execute(const QJsonObject &args) override {
        const QString filePath = args["file_path"].toString().trimmed();
        QJsonObject response{
            {"error", i18n("Diagnostics API not available in this KTextEditor version")},
            {"success", false}
        };
        if (!filePath.isEmpty()) {
            response["file_path"] = filePath;
        }
        return response;
    }

    bool requiresPermission() const override { return false; }

private:
    QPointer<KTextEditor::MainWindow> m_mainWindow;
};

#endif
