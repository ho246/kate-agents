#ifndef BATCHEDEDITSTOOL_H
#define BATCHEDEDITSTOOL_H

#include "../toolregistry.h"
#include "../projectsandbox.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

class BatchedEditTool : public AgentTool
{
    Q_OBJECT

    ProjectSandbox *m_sandbox;

public:
    explicit BatchedEditTool(QObject *parent = nullptr, ProjectSandbox *sandbox = nullptr);
    QString name() const override;
    QString description() const override;
    QJsonObject parametersSchema() const override;
    QJsonObject execute(const QJsonObject &args) override;
    bool requiresPermission() const override;
};

#endif // BATCHEDEDITSTOOL_H
