#ifndef DOCLINGDOCUMENT_H
#define DOCLINGDOCUMENT_H

#include "literaturestore.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

/**
 * Converts Docling's DoclingDocument JSON into LiteratureStore rows.
 *
 * Kept separate from the store and from the network code so the mapping can be
 * tested against saved JSON fixtures without a running server.
 *
 * Scope: the subset of DoclingDocument this plugin consumes.
 *
 *   {
 *     "schema_name": "DoclingDocument",
 *     "version": "1.2.0",
 *     "name": "2206.01062",
 *     "origin": { "mimetype": "application/pdf", "filename": "paper.pdf" },
 *     "body":  { "children": [ {"$ref": "#/texts/0"}, ... ] },
 *     "texts": [ { "$ref": "#/texts/0", "label": "title", "text": "...",
 *                  "prov": [ {"page_no": 1, "bbox": {...}} ] } ],
 *     "tables":    [ { "$ref": "#/tables/0", "data": {"table_cells": [...]},
 *                      "prov": [...] } ],
 *     "pictures":  [ { "$ref": "#/pictures/0", "prov": [...] } ],
 *     "equations": [ { "$ref": "#/texts/7", "label": "formula", "text":
 *                      "$$ E = mc^2 $$", "prov": [...] } ]
 *   }
 *
 * Unrecognised fields are preserved in the archived raw JSON, so nothing is
 * lost when Docling's schema grows.
 */
class DoclingDocument
{
public:
    /**
     * @brief Parses a single-paper Docling JSON document.
     *
     * @param json Parsed DoclingDocument object (not the docling-serve
     *        envelope; unwrap that with DoclingServeClient first).
     * @param error Set to a human readable reason when parsing fails.
     * @return false when @p json is not a DoclingDocument (no texts/tables
     *         arrays at all) or is empty.
     */
    static bool parse(const QJsonObject &json, DoclingDocument &out, QString *error = nullptr);

    /**
     * @brief Convenience overload parsing raw bytes.
     *
     * @param jsonBytes Either the DoclingDocument itself or the whole
     *        docling-serve response envelope; the envelope is unwrapped
     *        automatically so tests can feed either form.
     */
    static bool parse(const QByteArray &jsonBytes, DoclingDocument &out, QString *error = nullptr);

    /**
     * @brief Extracts the DoclingDocument from a docling-serve response.
     *
     * Accepts @c {"document": {"json_content": {...}}} as returned by
     * /v1/convert/file and also a bare DoclingDocument. Returns an empty object
     * when neither shape is present.
     */
    static QJsonObject unwrapServeResponse(const QJsonObject &response);

    bool isValid() const { return m_valid; }

    LiteratureDocument &document() { return m_document; }
    const LiteratureDocument &document() const { return m_document; }

    QVector<LiteratureItem> &items() { return m_items; }
    const QVector<LiteratureItem> &items() const { return m_items; }

    QVector<LiteratureEquation> &equations() { return m_equations; }
    const QVector<LiteratureEquation> &equations() const { return m_equations; }

    // Full DoclingDocument, for archiving in docs.raw_json.
    const QJsonObject &raw() const { return m_raw; }

    QString errorString() const { return m_errorString; }

    /**
     * @brief Assigns equation numbers from implicit order and explicit labels.
     *
     * Exposed separately from parse() because it is the most subtle piece of
     * the conversion and is easier to test on its own:
     *
     * - An explicit number is taken from the formula text itself ("\tag{12}")
     *   or from a nearby reference ("as shown in Equation (12)").
     * - When none is found, the next number in sequence is used.
     * - After an explicit number the sequence continues from that value, so
     *   papers that skip numbers (or number sections' equations per section)
     *   stay faithful to the source.
     *
     * @param equations Equations in appearance order; numberLabel, number and
     *        explicitNumber are filled in.
     * @param contextTexts Texts that may contain the reference to an equation,
     *        in reading order (paragraphs and captions).
     */
    static void assignEquationNumbers(QVector<LiteratureEquation> &equations,
                                      const QStringList &contextTexts);

    /**
     * @brief Extracts a LaTeX equation number from text.
     *
     * Recognises the common forms: @c \\tag{12}, @c \\tag*{12}, a trailing
     * @c (12) inside the formula, and prose references such as
     * @c "Equation (12)" / @c "Eq. 3" / @c "(4.2)".
     *
     * @param text Text to scan (formula LaTeX or a paragraph).
     * @param found Set to true when a number was recognised.
     * @param label Set to the display label including parentheses, e.g.
     *        "(12)".
     * @return The numeric value, or 0 when nothing was found.
     */
    static double extractEquationNumber(const QString &text, bool *found, QString *label = nullptr);

private:
    bool m_valid = false;
    QString m_errorString;
    QJsonObject m_raw;
    LiteratureDocument m_document;
    QVector<LiteratureItem> m_items;
    QVector<LiteratureEquation> m_equations;
};

#endif // DOCLINGDOCUMENT_H
