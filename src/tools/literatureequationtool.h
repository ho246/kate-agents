#ifndef LITERATUREEQUATIONTOOL_H
#define LITERATUREEQUATIONTOOL_H

#include "../toolregistry.h"
#include "../literatureselection.h"
#include "../literaturestore.h"

#include <QJsonObject>

/**
 * Looks up extracted formulas by number, label or LaTeX fragment.
 *
 * This exists separately from literature_search because full-text search is the
 * wrong instrument for formulas: FTS5 tokenises LaTeX badly, and the store's
 * query cleaning strips the punctuation that makes an equation recognisable.
 * The store already keeps a per-document equation table with the printed number,
 * its parsed numeric value and the sentence that referred to it, so a lookup by
 * "(12)" is exact instead of a guess.
 *
 * Without doc_id the tool searches every paper in scope, which is what makes
 * "where is equation (3)?" answerable across a set of drafts.
 *
 * Three modes share one execute():
 *
 * - @c number: exact lookup by the printed label.
 * - @c latex: substring match, for formulas whose numbering Docling did not
 *   capture.
 * - neither, with a @c doc_id: list the paper's formulas in appearance order.
 *   This is the recovery path after a failed number lookup - the model can see
 *   which labels the paper actually uses instead of guessing again.
 *
 * Passing both selectors is refused; that combination is a caller error, not a
 * fallback.
 */
class LiteratureEquationTool : public AgentTool
{
    Q_OBJECT

public:
    explicit LiteratureEquationTool(const LiteratureScope *scope, QObject *parent = nullptr);

    QString name() const override;
    QString description() const override;
    QJsonObject parametersSchema() const override;
    QJsonObject execute(const QJsonObject &args) override;

    // Read-only: see LiteratureSearchTool.
    bool requiresPermission() const override { return false; }

    // Exposed for tests.
    static QJsonObject formatEquation(const LiteratureEquation &equation,
                                      const QString &docTitle);

private:
    const LiteratureScope *m_scope;
};

#endif // LITERATUREEQUATIONTOOL_H
