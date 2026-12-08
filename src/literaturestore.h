#ifndef LITERATURESTORE_H
#define LITERATURESTORE_H

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

class QJsonObject;
class QSqlDatabase;

/**
 * One structural element of a parsed paper, mirroring a Docling "item".
 *
 * Docling's DoclingDocument JSON keeps a flat @c texts array (plus @c tables
 * and @c pictures) whose entries carry a label, the extracted text and
 * provenance data (page number and bounding box). We preserve that structure
 * instead of flattening everything to plain text, because the provenance is
 * what lets the agent cite "Smith 2024, p. 7" later on.
 */
struct LiteratureItem {
    // Row id inside the items table. 0 means "not stored yet".
    qint64 id = 0;
    qint64 docId = 0;

    // Docling reference of the item itself, e.g. "#/texts/4". Stable for a
    // given document revision and therefore useful for re-ingestion diffing.
    QString selfRef;

    // "text", "table" or "picture".
    QString kind;

    // Docling label: "paragraph", "section_header", "caption", "list_item",
    // "page_footer", "title", ... Uninterpreted on purpose - Docling owns
    // that vocabulary and new labels keep showing up.
    QString label;

    // First page, 1-based. 0 when the backend reported no provenance.
    int page = 0;

    // Bounding box in PDF points (origin top-left, as reported by Docling).
    // All four are 0 when no provenance is available; use hasBBox() to test.
    double bboxLeft = 0.0;
    double bboxTop = 0.0;
    double bboxRight = 0.0;
    double bboxBottom = 0.0;

    QString text;

    // Docling parent reference, e.g. "#/body". Empty when unavailable.
    QString parentRef;

    // Coordinate origin of the bbox values, as reported by Docling
    // ("TOPLEFT" or "BOTTOMLEFT"). Preserved instead of normalised because
    // flipping requires the page height, which Docling does not always send.
    QString coordOrigin;

    // Sort order of the item within the document. Docling's JSON arrays are
    // in reading order; we cache that order so listings do not depend on
    // row ids being inserted in a particular sequence.
    int ordinal = 0;

    bool hasBBox() const
    {
        return bboxRight > bboxLeft && bboxBottom > bboxTop;
    }
};

/**
 * Metadata of one ingested paper.
 *
 * @c contentHash is the primary identity of a document: re-ingesting the same
 * PDF (or the same Docling JSON) must update the existing row instead of
 * creating a duplicate. @c id is the surrogate key used by the items table.
 */
struct LiteratureDocument {
    qint64 id = 0;

    // sha256 hex digest of the source bytes. Unique.
    QString contentHash;

    // Human readable title, usually taken from Docling's title or the file name.
    QString title;

    // Authors, comma separated, as reported by the backend. Best effort.
    QString authors;

    // Publication year, 0 when unknown.
    int year = 0;

    // Original file path (or URL) the document was ingested from.
    QString sourcePath;

    // Name of the backend the data came from, e.g. "docling". Kept so a future
    // importer (or a different converter) can coexist in the same database.
    QString origin;

    // Docling schema version of the stored raw JSON, when known.
    QString schemaVersion;

    QDateTime ingestedAt;

    // Number of items stored for this document. Only filled in by queries that
    // ask for it; 0 otherwise.
    int itemCount = 0;

    // Whether the last storeDocument() call created a new row (true) or updated
    // an existing one with the same content hash (false). Ingestion is an
    // upsert, so a "duplicate" is not an error - but callers still need to know
    // which happened in order to report "Stored" versus "Updated". Only
    // meaningful immediately after storeDocument(); queries leave it false.
    bool created = false;

    bool isValid() const { return id != 0; }
};

/**
 * A single full-text search hit.
 *
 * @c snippet contains the matched passage with the query terms wrapped in the
 * markers passed to LiteratureStore::search(); @c rank is the FTS5 relevance
 * score (lower is better, as in SQLite).
 */
struct LiteratureSearchHit {
    qint64 itemId = 0;
    qint64 docId = 0;
    QString docTitle;
    QString label;
    int page = 0;
    double bboxLeft = 0.0;
    double bboxTop = 0.0;
    double bboxRight = 0.0;
    double bboxBottom = 0.0;
    QString snippet;
    double rank = 0.0;
};

/**
 * One equation extracted by Docling's formula enrichment.
 *
 * Docling's @c do_formula_enrichment converts every detected formula into
 * LaTeX and attaches it to the item as @c text. Because the LaTeX alone does
 * not tell a reader *which* equation it is, we additionally assign number
 * labels per document:
 *
 * - Implicit numbers follow the order of appearance ("(1)", "(2)", ...), which
 *   is what a paper printed without explicit numbering uses.
 * - Explicit numbers are recovered from the equation's own text or from the
 *   caption/sentence next to it ("Equation (12)", "Eq. 3", "(4.2)"). When one
 *   is found it replaces the implicit value and subsequent implicit numbers
 *   continue from that point, so a document that numbers its equations
 *   "(1)...(2)...(3)" and then jumps to "(5)" is recorded faithfully.
 *
 * @c numberLabel is the display form including parentheses, e.g. "(12)";
 * @c number is the parsed numeric value (12) used for lookups. Documents with
 * sub-numbering ("(4.2)") keep the full text in @c numberLabel and store 4.2
 * in @c number.
 */
struct LiteratureEquation {
    qint64 id = 0;
    qint64 docId = 0;

    // Item the formula belongs to (items.kind == "formula").
    qint64 itemId = 0;

    // LaTeX source, exactly as returned by Docling.
    QString latex;

    // Display label with parentheses, e.g. "(12)".
    //
    // Unique per document, because this label is the key callers look equations
    // up by. Two formulas that claim the same printed number are therefore
    // disambiguated rather than rejected; see distinctNumberLabel().
    QString numberLabel;

    // Parsed numeric value, e.g. 12.0 for "(12)" and 4.2 for "(4.2)".
    // Not unique: a disambiguated label such as "(5 bis)" keeps the number 5.
    double number = 0.0;

    // True when the number was found in the document, false when it was
    // assigned from the order of appearance.
    bool explicitNumber = false;

    int page = 0;
    double bboxLeft = 0.0;
    double bboxTop = 0.0;
    double bboxRight = 0.0;
    double bboxBottom = 0.0;

    // Item reference of the formula, e.g. "#/texts/7".
    QString selfRef;

    // Surrounding mention, e.g. "as shown in Equation (12)". Empty when the
    // number came from the formula's own text or from the position alone.
    QString referenceContext;
};

/**
 * SQLite-backed store for paper data extracted by Docling.
 *
 * Design notes:
 *
 * - The store is deliberately *not* a QObject and has no signal. It is a plain
 *   data-access object, so a worker thread can own one instance without
 *   fighting thread affinity. Higher layers (the literature popup, the agent
 *   loop) are expected to wrap it in their own QObject facade if they want
 *   signals.
 *
 * - Every connection is opened on first use and is bound to the thread that
 *   used it first: QSqlDatabase connections must not cross threads. Callers
 *   that ingest from a QtConcurrent task must therefore construct a separate
 *   LiteratureStore inside that task (or call close() before handing the store
 *   to another thread - see close()).
 *
 * - The QSQLITE driver is treated as optional. isDriverAvailable() lets the
 *   UI fall back to something else instead of failing to start when the
 *   runtime plugin is missing.
 *
 * - The schema version lives in PRAGMA user_version, which SQLite stores in
 *   the database header. migrate() runs on open() and upgrades older
 *   databases in place, adding only additive changes.
 *
 * - Full-text search uses FTS5 when the driver supports it and falls back to
 *   LIKE scans otherwise (searchBackend() reports which). The triggers that
 *   keep the FTS index in sync are only created when FTS5 is available.
 */
class LiteratureStore
{
public:
    enum class Error {
        None,
        DriverUnavailable,
        NotOpen,
        ConnectionFailed,
        SchemaFailed,
        InvalidArgument,
        // Retained for source compatibility and assigned no meaning: re-ingesting
        // an already known document is an idempotent update, not a failure. Use
        // LiteratureDocument::created to tell "inserted" from "updated".
        DuplicateDocument,
        QueryFailed,
        Unsupported,
    };

    enum class SearchBackend {
        None,
        Fts5,
        Like,
    };

    // Schema version this build expects. Bump when adding a migration step.
    // v2 added: items.coord_origin and items.item_type, plus the equations
    // table for Docling's formula enrichment output.
    // v3 added: an index on docs.source_path, so "have I already ingested this
    // file?" can be answered before paying for a conversion.
    // v4 removed the UNIQUE(doc_id, number_label) constraint from equations:
    // a duplicate label aborted the whole ingestion instead of being resolved.
    static constexpr int SchemaVersion = 4;

    // Maximum number of selectable entries the popup allows; exposed here so
    // the data layer can validate requests without duplicating the constant.
    static constexpr int DefaultSearchLimit = 50;

    LiteratureStore();
    ~LiteratureStore();

    LiteratureStore(const LiteratureStore &) = delete;
    LiteratureStore &operator=(const LiteratureStore &) = delete;

    /**
     * @brief Checks whether the Qt SQLite driver plugin is available at runtime.
     *
     * Builds that link Qt6::Sql still fail at runtime when the QSQLITE plugin
     * is not installed. Call this before offering literature features.
     */
    static bool isDriverAvailable();

    /**
     * @brief Default database location below QStandardPaths::AppDataLocation.
     *
     * The directory is not created by this function; open() creates it.
     */
    static QString defaultDatabasePath();

    /**
     * @brief Opens (and. if necessary, creates and migrates) the database.
     *
     * @param databasePath Absolute path, or @c ":memory:" for a throw-away
     *        in-memory database (used by the tests).
     * @return true on success.
     */
    bool open(const QString &databasePath);
    bool open() { return open(defaultDatabasePath()); }

    /**
     * @brief Closes the connection and drops it from QSqlDatabase.
     *
     * Call this before a store instance is moved to another thread; a
     * connection belongs to the thread that opened it and Qt warns (or
     * misbehaves) when it is used elsewhere.
     *
     * Every store instance owns its own connection (the connection name is
     * unique per instance), so destroying one store never pulls the database
     * handle out from under another store that points at the same file. The
     * destructor calls this automatically.
     */
    void close();

    bool isOpen() const;
    QString databasePath() const;

    /**
     * @brief Brings the schema to SchemaVersion.
     *
     * Called automatically by open(); public so tests can drive the migration
     * against a hand-built database.
     */
    bool migrate();

    int schemaVersion() const;

    /**
     * @brief Which full-text implementation the current database uses.
     */
    SearchBackend searchBackend() const;

    // --- Documents ---------------------------------------------------------

    /**
     * @brief Stores a document and replaces the items previously stored for it.
     *
     * The document is identified by @c document.contentHash. Ingesting the
     * same hash twice updates the metadata and rewrites the item rows, so
     * re-running the Docling conversion is idempotent.
     *
     * The whole operation runs in one transaction: either the document and all
     * its items are written, or nothing is.
     *
     * @param document Document metadata. @c id is updated with the stored id,
     *        and @c created reports whether a new row was inserted or an
     *        existing one (same content hash) was updated.
     * @param items Items in reading order. Their @c docId, @c id and @c ordinal
     *        members are filled in on success.
     * @param rawJson Unmodified Docling JSON, archived for later re-parsing.
     *        Pass an empty object to skip archiving.
     * @param error Set to the failure reason, if any.
     */
    bool storeDocument(LiteratureDocument &document,
                       QVector<LiteratureItem> &items,
                       const QJsonObject &rawJson,
                       Error *error = nullptr);

    /**
     * @brief Same as above, additionally storing extracted equations.
     *
     * Equations are linked by @c LiteratureEquation::itemId, so @c items must
     * contain the formula items the equations refer to (the ids are assigned
     * during the insert). Items whose @c kind is "formula" are re-typed to
     * "formula" automatically; see LiteratureItem::itemType.
     *
     * Existing equations of the document are removed first, so this is safe to
     * call repeatedly for the same content hash.
     *
     * Labels need not be unique: repeated numbers are the normal case for
     * formulas Docling reports twice or for a partial re-ingestion that
     * renumbers a section, so a duplicate is disambiguated through
     * distinctNumberLabel() instead of failing the insert. The labels of
     * @c equations are updated with the values actually stored.
     */
    bool storeDocument(LiteratureDocument &document,
                       QVector<LiteratureItem> &items,
                       QVector<LiteratureEquation> &equations,
                       const QJsonObject &rawJson,
                       Error *error = nullptr);

    /**
     * @brief Loads one document by its surrogate key.
     */
    std::optional<LiteratureDocument> document(qint64 id) const;

    /**
     * @brief Looks a document up by content hash.
     */
    std::optional<LiteratureDocument> documentByHash(const QString &contentHash) const;

    /**
     * @brief Looks a document up by the file path it was ingested from.
     *
     * This is the only identity check available *before* conversion: the
     * content hash covers the extracted text and therefore cannot be computed
     * until Docling has processed the file. Callers that are about to convert a
     * PDF can use this to recognise a re-drop of an already ingested file and
     * skip the (expensive) round trip.
     *
     * The comparison is tolerant: the argument and the stored value are matched
     * literally, as an absolute path, and as a canonical path, so the same file
     * is found whether it was stored via a relative path, a symlink or a path
     * containing @c . components. Symlinked *copies* still count as the same
     * file, which is the intent - a second copy of a paper is a duplicate, and
     * storeDocument() would overwrite the source path anyway.
     *
     * @return The document, or std::nullopt when no row was ingested from that
     *         path. An empty path never matches, because rows ingested without
     *         one share the empty default.
     */
    std::optional<LiteratureDocument> documentBySourcePath(const QString &sourcePath) const;

    /**
     * @brief Lists documents, most recently ingested first.
     *
     * @param limit Maximum number of rows, <= 0 for no limit.
     * @param withItemCounts Set to true to populate itemCount (costs a join).
     */
    QVector<LiteratureDocument> documents(int limit = 0, bool withItemCounts = false) const;

    /**
     * @brief Number of stored documents.
     */
    int documentCount() const;

    bool removeDocument(qint64 id);

    // --- Items -------------------------------------------------------------

    /**
     * @brief Items of one document in reading order.
     *
     * @param docId Document whose items to load.
     * @param limit Maximum number of rows, <= 0 for no limit.
     */
    QVector<LiteratureItem> items(qint64 docId, int limit = 0) const;

    /**
     * @brief Loads a single item by id.
     */
    std::optional<LiteratureItem> item(qint64 itemId) const;

    /**
     * @brief Items on one page of a document, in reading order.
     *
     * A page is the addressing scheme a reader (and a citation like "p. 7") uses,
     * but the store orders items by @c ordinal, which is document-wide. Filtering
     * client-side would mean loading every row of the paper - text included -
     * only to discard all but one page of it.
     *
     * @param docId Document to read.
     * @param page 1-based page number, as reported by Docling.
     * @return The items on that page; empty when the page has none or the
     *         document has no provenance for it. Callers should distinguish that
     *         from a failed query with lastErrorString().
     */
    QVector<LiteratureItem> itemsOnPage(qint64 docId, int page) const;

    /**
     * @brief Items around a given position in reading order.
     *
     * This is what turns a search hit into readable context: the hit identifies
     * one item, and the caller wants the paragraph before and after it.
     *
     * @param docId Document to read.
     * @param ordinal Position to centre on, from LiteratureItem::ordinal.
     * @param before Number of preceding items to include.
     * @param after Number of following items to include.
     * @return The window in reading order, including the item at @c ordinal
     *         itself when one exists. Ordinals need not be contiguous: the
     *         neighbours are selected by ordering rather than by arithmetic on
     *         ordinal, so a document with gaps still returns a full window.
     */
    QVector<LiteratureItem> itemsAround(qint64 docId, int ordinal, int before, int after) const;

    /**
     * @brief Items at or after a position in reading order.
     *
     * The sequential-reading primitive, and how a truncated read continues: pass
     * the @c next_ordinal of the previous response to get the next slice.
     *
     * @param docId Document to read.
     * @param fromOrdinal First ordinal to include; <= 0 starts at the beginning.
     * @param limit Maximum number of items, <= 0 for no limit.
     */
    QVector<LiteratureItem> itemsFrom(qint64 docId, int fromOrdinal, int limit = 0) const;

    /**
     * @brief Raw Docling JSON stored for a document, if any.
     */
    QByteArray rawJson(qint64 docId) const;

    // --- Equations ---------------------------------------------------------

    /**
     * @brief Equations of a document in appearance order.
     */
    QVector<LiteratureEquation> equations(qint64 docId) const;

    /**
     * @brief Looks an equation up by its display label.
     *
     * @param docId Document to search in.
     * @param numberLabel Label as displayed, e.g. "(12)". Parentheses and
     *        surrounding whitespace are optional, so "12" works as well.
     * @return The equation, or std::nullopt when the document has no such
     *         label. An empty optional therefore means "this paper has no
     *         equation (12)", which callers should distinguish from "the
     *         document could not be loaded".
     *
     * A paper that genuinely prints the same number twice cannot be resolved
     * from the label alone; the first occurrence in reading order is returned
     * and the later one is stored under a disambiguated label ("(5 bis)"),
     * which can be looked up literally. @sa distinctNumberLabel
     */
    std::optional<LiteratureEquation> equation(qint64 docId, const QString &numberLabel) const;

    /**
     * @brief Looks an equation up by its numeric value.
     *
     * Useful for sub-numbered documents where the caller knows the value but
     * not the formatting: 4.2 finds "(4.2)" and "(Eq. 4.2)".
     */
    std::optional<LiteratureEquation> equationByNumber(qint64 docId, double number) const;

    /**
     * @brief All equations of a document matching a LaTeX substring.
     *
     * A convenience for "which equation is this?" lookups and for the agent's
     * search tool; the substring is matched case-insensitively and treated
     * literally (no LaTeX escaping needed).
     */
    QVector<LiteratureEquation> equationsMatchingLatex(qint64 docId,
                                                       const QString &latexFragment,
                                                       int limit = 20) const;

    /**
     * @brief Number of equations stored for a document.
     */
    int equationCount(qint64 docId) const;

    // --- Search ------------------------------------------------------------

    /**
     * @brief Full-text search over item text.
     *
     * On FTS5 databases @c query is interpreted as an FTS5 match expression,
     * so callers must escape user input (see toFtsQuery()). On the LIKE
     * fallback all whitespace-separated terms have to occur in the text.
     *
     * @param query Search expression. Empty query yields no hits.
     * @param limit Maximum number of hits, <= 0 for DefaultSearchLimit.
     * @param docId Restrict to a single document when != 0.
     * @param contextChars Approximate snippet length around the match.
     */
    QVector<LiteratureSearchHit> search(const QString &query,
                                        int limit = DefaultSearchLimit,
                                        qint64 docId = 0,
                                        int contextChars = 120) const;

    /**
     * @brief Returns a label that is not yet in @c taken, and registers it.
     *
     * The equations table identifies a formula by its printed label, so two
     * formulas of one document must never share one. Collisions are real and
     * are not an error: Docling reports the same @c \\tag number for restated
     * equations and for formulas its enrichment detects twice, and a partial
     * re-ingestion renumbers a section from (1) again.
     *
     * The first caller to ask for "(5)" keeps it; later ones get "(5 bis)",
     * then "(5 ter)", then a numbered suffix, so the printed number stays
     * recognisable and lookups by number keep working through equationByNumber().
     *
     * @param requested Label as it should be displayed.
     * @param taken Labels already used in this document; updated in place.
     * @return @c requested when it is still free, otherwise the disambiguated
     *         form. Never empty unless @c requested is empty.
     */
    static QString distinctNumberLabel(const QString &requested, QStringList &taken);

    /**
     * @brief Turns arbitrary user input into a safe FTS5 query.
     *
     * Quoting, stripping and AND-ing happens in two steps. cleanSearchQuery()
     * first removes the characters users type by accident (quotes, trailing
     * punctuation) and collapses whitespace; every remaining term is then
     * double-quoted with embedded quotes doubled, and the terms are ANDed.
     *
     * Together this keeps characters such as @c * , @c - , @c : and parentheses
     * from being read as FTS5 operators (and from making SQLite report a
     * syntax error on input like "10-20%"), while still letting a user paste
     * @c "\"attention\"" and get results.
     *
     * Returns an empty string when nothing searchable is left, which callers
     * should treat as "no query" rather than as an error.
     */
    static QString toFtsQuery(const QString &userInput);

    /**
     * @brief Normalises raw user input for searching.
     *
     * Strips double quotes (they are syntax to FTS5), trims punctuation from
     * the ends of each term and collapses runs of whitespace, so
     * @c {  "attention",  } becomes @c "attention". Exposed separately so the
     * LIKE fallback and the FTS5 path agree on what the terms are.
     */
    static QStringList searchTerms(const QString &userInput);

    // --- Diagnostics -------------------------------------------------------

    /**
     * @brief Reason of the most recent failure.
     *
     * Empty after a successful call. This is not thread safe; it is meant for
     * error reporting on the thread that uses the store.
     */
    QString lastErrorString() const { return m_lastErrorString; }

    /**
     * @brief Wraps a bare SQLite error code into a readable message.
     */
    static QString errorToString(const QSqlDatabase &db);

private:
    bool ensureOpen() const;
    bool exec(QSqlDatabase &db, const QString &sql) const;
    void setError(Error error, const QString &message) const;
    void clearError() const;

    static QString makeConnectionName(const QString &databasePath);

    QString m_databasePath;
    QString m_connectionName;
    SearchBackend m_searchBackend = SearchBackend::None;

    // Mutable so the const query helpers can report failures.
    mutable Error m_lastError = Error::None;
    mutable QString m_lastErrorString;
};

#endif // LITERATURESTORE_H
