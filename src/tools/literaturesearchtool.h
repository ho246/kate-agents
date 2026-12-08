#ifndef LITERATURESEARCHTOOL_H
#define LITERATURESEARCHTOOL_H

#include "../toolregistry.h"
#include "../literatureselection.h"
#include "../literaturestore.h"

#include <QJsonObject>
#include <QString>

/**
 * Full-text search over the papers the user uploaded.
 *
 * This is the workhorse of the literature tools: the model cannot inline a
 * paper, so it discovers relevant passages here and then asks for more context
 * around the passages it cares about.
 *
 * The tool is read-only and deliberately does not prompt, matching grep and
 * codebase_search: searching text the user themselves put in the library has no
 * side effect worth interrupting them for. Everything is still audited by
 * ToolRegistry.
 *
 * The store is opened per call, on the tool's own worker thread, because
 * LiteratureStore's QSqlDatabase connection is bound to the thread that opened
 * it (see LiteratureToolUtils::openStore).
 */
class LiteratureSearchTool : public AgentTool
{
    Q_OBJECT

public:
    explicit LiteratureSearchTool(const LiteratureScope *scope, QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QJsonObject parametersSchema() const override;
    QJsonObject execute(const QJsonObject &args) override;

    // Read-only: see the class comment.
    bool requiresPermission() const override { return false; }

    // Exposed for tests that want to exercise the result shaping without a
    // database file on disk.
    static QJsonObject formatHit(const LiteratureSearchHit &hit);

private:
    const LiteratureScope *m_scope;
};

#endif // LITERATURESEARCHTOOL_H
