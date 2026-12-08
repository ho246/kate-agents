#ifndef LITERATUREREADTOOL_H
#define LITERATUREREADTOOL_H

#include "../toolregistry.h"
#include "../literatureselection.h"
#include "../literaturestore.h"

#include <QJsonObject>
#include <QString>

/**
 * Reads the extracted text of the papers the user uploaded.
 *
 * literature_search answers "where is this discussed?" and returns a clamped
 * snippet around a keyword match. That is enough to locate a passage, but not to
 * *read* it: the model cannot ask for the paragraph after a hit, the table under
 * a caption, or page 7. This tool is that missing half, and it is what the
 * item_id / doc_id fields of every other literature result are for.
 *
 * Three addressing modes, because three different things are known at call time:
 *
 * - @c item_id (with optional @c before / @c after): the id a search hit or an
 *   equation already returned, expanded to its neighbours in reading order.
 * - @c doc_id + @c page: everything on one page, in reading order.
 * - @c doc_id + @c from_ordinal: sequential reading, and how a truncated read
 *   continues (@c next_ordinal of the previous response).
 *
 * No mode returns the whole paper. A 100-page document at full length would
 * consume the context window in a single call, which is the failure the existing
 * per-hit and per-response ceilings in the other tools exist to prevent; here the
 * budget is a character ceiling enforced while items are accumulated.
 *
 * Read-only, and scoped exactly like literature_search: only the papers selected
 * for the conversation unless scope="library" says otherwise.
 */
class LiteratureReadTool : public AgentTool
{
    Q_OBJECT

public:
    explicit LiteratureReadTool(const LiteratureScope *scope, QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QJsonObject parametersSchema() const override;
    QJsonObject execute(const QJsonObject &args) override;

    // Read-only: see LiteratureSearchTool.
    bool requiresPermission() const override { return false; }

    // Exposed for tests that want to exercise the result shaping without going
    // through execute()'s argument handling.
    static QJsonObject formatItem(const LiteratureItem &item);

private:
    const LiteratureScope *m_scope;
};

#endif // LITERATUREREADTOOL_H
