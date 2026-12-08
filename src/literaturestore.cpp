#include "literaturestore.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QStandardPaths>
#include <QThread>
#include <QTimeZone>
#include <QVariant>

#include <atomic>

namespace {

// Name of the FTS5 shadow table and of the triggers that keep it in sync.
// Kept as constants so migrate() and the probe below cannot drift apart.
constexpr auto FtsTable = "items_fts";

// Monotonic counter making every connection name unique. Two stores in the
// same thread (e.g. a UI store and a store owned by a test) get distinct
// connections, so closing one cannot invalidate the other's handle.
std::atomic<quint64> s_connectionCounter{0};

// Binds an empty/absent string as SQL NULL, so optional Docling fields
// (self_ref, parent_ref) do not become empty strings that look meaningful.
QVariant nullableVariant(const QString &value)
{
    if (value.isEmpty()) {
        return QVariant(QMetaType(QMetaType::QString));
    }
    return QVariant(value);
}

// Reads one column by name, tolerating rows where the column is absent.
QVariant value(const QSqlQuery &query, const QString &column)
{
    const int index = query.record().indexOf(column);
    if (index < 0) {
        return QVariant();
    }
    return query.value(index);
}

// Binds a string to a NOT NULL text column. A default-constructed QString
// binds as SQL NULL, which the constraint rejects, so empty values are coerced
// to an empty (non-null) string instead.
QVariant notNullVariant(const QString &value)
{
    return QVariant(value.isNull() ? QString::fromLatin1("") : value);
}

QString stringValue(const QSqlQuery &query, const QString &column)
{
    return value(query, column).toString();
}

int intValue(const QSqlQuery &query, const QString &column)
{
    return value(query, column).toInt();
}

qint64 longValue(const QSqlQuery &query, const QString &column)
{
    return value(query, column).toLongLong();
}

LiteratureDocument documentFromQuery(const QSqlQuery &query)
{
    LiteratureDocument doc;
    doc.id = longValue(query, QStringLiteral("id"));
    doc.contentHash = stringValue(query, QStringLiteral("content_hash"));
    doc.title = stringValue(query, QStringLiteral("title"));
    doc.authors = stringValue(query, QStringLiteral("authors"));
    doc.year = intValue(query, QStringLiteral("year"));
    doc.sourcePath = stringValue(query, QStringLiteral("source_path"));
    doc.origin = stringValue(query, QStringLiteral("origin"));
    doc.schemaVersion = stringValue(query, QStringLiteral("schema_version"));

    const QVariant ingested = value(query, QStringLiteral("ingested_at"));
    if (ingested.isValid() && !ingested.isNull()) {
        doc.ingestedAt = QDateTime::fromSecsSinceEpoch(ingested.toLongLong(), QTimeZone::UTC);
    }

    doc.itemCount = intValue(query, QStringLiteral("item_count"));
    return doc;
}

LiteratureItem itemFromQuery(const QSqlQuery &query)
{
    LiteratureItem item;
    item.id = longValue(query, QStringLiteral("id"));
    item.docId = longValue(query, QStringLiteral("doc_id"));
    item.selfRef = stringValue(query, QStringLiteral("self_ref"));
    item.kind = stringValue(query, QStringLiteral("kind"));
    item.label = stringValue(query, QStringLiteral("label"));
    item.page = intValue(query, QStringLiteral("page"));
    item.bboxLeft = value(query, QStringLiteral("bbox_left")).toDouble();
    item.bboxTop = value(query, QStringLiteral("bbox_top")).toDouble();
    item.bboxRight = value(query, QStringLiteral("bbox_right")).toDouble();
    item.bboxBottom = value(query, QStringLiteral("bbox_bottom")).toDouble();
    item.text = stringValue(query, QStringLiteral("text"));
    item.parentRef = stringValue(query, QStringLiteral("parent_ref"));
    item.coordOrigin = stringValue(query, QStringLiteral("coord_origin"));
    item.ordinal = intValue(query, QStringLiteral("ordinal"));
    return item;
}

LiteratureEquation equationFromQuery(const QSqlQuery &query)
{
    LiteratureEquation eq;
    eq.id = longValue(query, QStringLiteral("id"));
    eq.docId = longValue(query, QStringLiteral("doc_id"));
    eq.itemId = longValue(query, QStringLiteral("item_id"));
    eq.latex = stringValue(query, QStringLiteral("latex"));
    eq.numberLabel = stringValue(query, QStringLiteral("number_label"));
    eq.number = value(query, QStringLiteral("number")).toDouble();
    eq.explicitNumber = value(query, QStringLiteral("explicit_number")).toInt() != 0;
    eq.page = intValue(query, QStringLiteral("page"));
    eq.bboxLeft = value(query, QStringLiteral("bbox_left")).toDouble();
    eq.bboxTop = value(query, QStringLiteral("bbox_top")).toDouble();
    eq.bboxRight = value(query, QStringLiteral("bbox_right")).toDouble();
    eq.bboxBottom = value(query, QStringLiteral("bbox_bottom")).toDouble();
    eq.selfRef = stringValue(query, QStringLiteral("self_ref"));
    eq.referenceContext = stringValue(query, QStringLiteral("reference_context"));
    return eq;
}

// Builds the "[match]" snippet used by the LIKE fallback, so both backends
// return the same shape to the UI.
QString likeSnippet(const QString &text, const QStringList &terms, int contextChars)
{
    if (text.isEmpty() || terms.isEmpty()) {
        return text;
    }

    // Locate the first term occurrence; the FTS backend also highlights the
    // first match region rather than every term.
    int matchStart = -1;
    int matchLength = 0;
    for (const QString &term : terms) {
        const int index = text.indexOf(term, 0, Qt::CaseInsensitive);
        if (index >= 0 && (matchStart < 0 || index < matchStart)) {
            matchStart = index;
            matchLength = term.size();
        }
    }

    if (matchStart < 0) {
        return text.left(contextChars);
    }

    const int half = contextChars / 2;
    int from = qMax(0, matchStart - half);
    int to = qMin(text.size(), matchStart + matchLength + half);

    // Do not cut words in half at the snippet borders.
    while (from > 0 && !text.at(from - 1).isSpace()) {
        --from;
    }
    while (to < text.size() && !text.at(to).isSpace()) {
        ++to;
    }

    QString snippet = text.mid(from, to - from);
    const int relative = matchStart - from;
    if (relative >= 0 && relative + matchLength <= snippet.size()) {
        snippet.insert(relative + matchLength, QLatin1Char(']'));
        snippet.insert(relative, QLatin1Char('['));
    }

    if (from > 0) {
        snippet.prepend(QStringLiteral("..."));
    }
    if (to < text.size()) {
        snippet.append(QStringLiteral("..."));
    }
    return snippet;
}

} // namespace

LiteratureStore::LiteratureStore() = default;

LiteratureStore::~LiteratureStore()
{
    close();
}

// --- Static helpers --------------------------------------------------------

bool LiteratureStore::isDriverAvailable()
{
    return QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"));
}

QString LiteratureStore::defaultDatabasePath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    // "kate/agents" matches what ThreadStorage uses for conversation threads,
    // so all persistent plugin state lives below the same directory.
    return base + QLatin1String("/kate/agents/literature.db");
}

QString LiteratureStore::errorToString(const QSqlDatabase &db)
{
    const QSqlError error = db.lastError();
    if (!error.isValid()) {
        return QString();
    }
    const QString text = error.text();
    const QString driverText = error.driverText();
    if (driverText.isEmpty() || text.contains(driverText)) {
        return text;
    }
    return text + QLatin1String(" (") + driverText + QLatin1Char(')');
}

QStringList LiteratureStore::searchTerms(const QString &userInput)
{
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    // Punctuation that users commonly paste around a search term. FTS5 would
    // read some of these as operators, and they carry no meaning in a plain
    // term search, so they are trimmed from both ends of every term.
    static const QRegularExpression edgePunctuation(
        QStringLiteral("^[\\p{P}\\p{S}]+|[\\p{P}\\p{S}]+$"));

    QString cleaned = userInput;
    // Double quotes are FTS5 syntax, not content; dropping them means a pasted
    // "attention" is searched as attention.
    cleaned.remove(QLatin1Char('"'));

    QStringList terms;
    const QStringList raw = cleaned.split(whitespace, Qt::SkipEmptyParts);
    terms.reserve(raw.size());
    for (const QString &term : raw) {
        QString trimmed = term;
        trimmed.remove(edgePunctuation);
        if (!trimmed.isEmpty()) {
            terms.append(trimmed);
        }
    }
    return terms;
}

QString LiteratureStore::toFtsQuery(const QString &userInput)
{
    const QStringList terms = searchTerms(userInput);

    QStringList quoted;
    quoted.reserve(terms.size());
    for (const QString &term : terms) {
        // FTS5 double-quoted strings escape an embedded quote by doubling it.
        // Quoting every term also neutralises the FTS5 operators (AND, OR,
        // NOT, NEAR, *, ^, :, -), so user input like "10-20%" cannot turn
        // into a syntax error or an unintended prefix search.
        QString escaped = term;
        escaped.replace(QLatin1Char('"'), QLatin1String("\"\""));
        quoted.append(QLatin1Char('"') + escaped + QLatin1Char('"'));
    }
    return quoted.join(QLatin1String(" AND "));
}

QString LiteratureStore::distinctNumberLabel(const QString &requested, QStringList &taken)
{
    if (requested.isEmpty()) {
        return requested;
    }
    if (!taken.contains(requested)) {
        taken.append(requested);
        return requested;
    }

    // The printed number has to stay recognisable, because it is how a reader
    // (and the citation text the agent writes) refers to the formula. Suffixes
    // are appended inside the parentheses: "(5)" becomes "(5 bis)".
    static const QStringList suffixes{
        QStringLiteral("bis"), QStringLiteral("ter"), QStringLiteral("quater")};

    const auto wrap = [&requested](const QString &suffix) {
        // Keep the original shape: insert before the closing parenthesis when
        // the label has one, otherwise append. That turns "(5)" into "(5 bis)"
        // and a bare "5" into "5 bis" without misplacing the closing bracket.
        if (requested.endsWith(QLatin1Char(')'))) {
            QString label = requested;
            label.chop(1);
            if (!label.endsWith(QLatin1Char(' '))) {
                label += QLatin1Char(' ');
            }
            return label + suffix + QLatin1Char(')');
        }
        return requested + QLatin1Char(' ') + suffix;
    };

    for (const QString &suffix : suffixes) {
        const QString candidate = wrap(suffix);
        if (!taken.contains(candidate)) {
            taken.append(candidate);
            return candidate;
        }
    }

    // More repeats than there are words for: fall back to a counter, starting
    // one past the highest already in use so labels stay ordered by appearance.
    for (int index = 2;; ++index) {
        const QString candidate = wrap(QString::number(index));
        if (!taken.contains(candidate)) {
            taken.append(candidate);
            return candidate;
        }
    }
}

QString LiteratureStore::makeConnectionName(const QString &databasePath)
{
    // Qt allows one connection per name per thread and warns loudly when a
    // connection is used from a different thread than the one that opened it.
    // Encoding the thread id plus a unique instance counter keeps stores
    // independent, both within a thread and across worker threads that open
    // the same file.
    const auto threadId = reinterpret_cast<quintptr>(QThread::currentThreadId());
    const quint64 instance = ++s_connectionCounter;
    return QStringLiteral("kate-agents-literature-%1-%2-%3")
        .arg(threadId)
        .arg(instance)
        .arg(qHash(databasePath));
}

// --- Error handling --------------------------------------------------------

void LiteratureStore::setError(Error error, const QString &message) const
{
    m_lastError = error;
    m_lastErrorString = message;
}

void LiteratureStore::clearError() const
{
    m_lastError = Error::None;
    m_lastErrorString.clear();
}

// --- Lifecycle -------------------------------------------------------------

bool LiteratureStore::open(const QString &databasePath)
{
    clearError();

    if (databasePath.isEmpty()) {
        setError(Error::InvalidArgument, QStringLiteral("Empty database path"));
        return false;
    }

    if (!isDriverAvailable()) {
        setError(Error::DriverUnavailable,
                 QStringLiteral("The QSQLITE driver plugin is not installed; "
                                "available drivers: %1")
                     .arg(QSqlDatabase::drivers().join(QLatin1String(", "))));
        return false;
    }

    const bool inMemory = (databasePath == QLatin1String(":memory:"));
    if (!inMemory) {
        const QFileInfo info(databasePath);
        const QString dir = info.absolutePath();
        if (!QDir().mkpath(dir)) {
            setError(Error::ConnectionFailed,
                     QStringLiteral("Cannot create directory %1").arg(dir));
            return false;
        }
    }

    if (isOpen() && m_databasePath == databasePath) {
        return true;
    }

    // Switching databases on an existing instance: drop the old connection
    // first so the file handle is released.
    if (!m_connectionName.isEmpty()) {
        close();
    }

    m_databasePath = databasePath;
    m_connectionName = makeConnectionName(databasePath);

    // A stale connection can exist if a previous store with the same name was
    // destroyed without removing it; be defensive rather than leaking handles.
    if (QSqlDatabase::contains(m_connectionName)) {
        QSqlDatabase::removeDatabase(m_connectionName);
    }

    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
        db.setDatabaseName(inMemory ? QStringLiteral(":memory:") : QFileInfo(databasePath).absoluteFilePath());
        if (!db.open()) {
            setError(Error::ConnectionFailed, errorToString(db));
            QSqlDatabase::removeDatabase(m_connectionName);
            m_connectionName.clear();
            m_databasePath.clear();
            return false;
        }

        // Durability and concurrency defaults. WAL is ignored for in-memory
        // databases (SQLite reports "memory"), so no special casing is needed.
        // QSqlDatabase::exec() is deprecated, so pragmas go through QSqlQuery.
        QSqlQuery pragma(db);
        pragma.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
        pragma.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));
        pragma.exec(QStringLiteral("PRAGMA foreign_keys=ON"));
        // Busy timeout makes a concurrent reader wait instead of failing with
        // SQLITE_BUSY while an ingestion transaction is in flight.
        pragma.exec(QStringLiteral("PRAGMA busy_timeout=5000"));
    }

    if (!migrate()) {
        close();
        return false;
    }

    // Cache which full-text implementation this database ended up with, so
    // search() does not have to probe sqlite_master on every call.
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
        QSqlQuery query(db);
        query.prepare(QStringLiteral("SELECT name FROM sqlite_master "
                                     "WHERE type='table' AND name=?"));
        query.addBindValue(QString::fromLatin1(FtsTable));
        if (query.exec() && query.next()) {
            m_searchBackend = SearchBackend::Fts5;
        } else {
            m_searchBackend = SearchBackend::Like;
        }
    }

    return true;
}

void LiteratureStore::close()
{
    if (m_connectionName.isEmpty()) {
        m_databasePath.clear();
        m_searchBackend = SearchBackend::None;
        return;
    }

    const QString name = m_connectionName;
    {
        // The QSqlDatabase handle must be out of scope before removeDatabase(),
        // otherwise Qt logs "connection is still in use".
        QSqlDatabase db = QSqlDatabase::database(name, false);
        if (db.isOpen()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);

    m_connectionName.clear();
    m_databasePath.clear();
    m_searchBackend = SearchBackend::None;
}

bool LiteratureStore::isOpen() const
{
    if (m_connectionName.isEmpty()) {
        return false;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    return db.isValid() && db.isOpen();
}

QString LiteratureStore::databasePath() const
{
    return m_databasePath;
}

bool LiteratureStore::ensureOpen() const
{
    if (isOpen()) {
        return true;
    }
    setError(Error::NotOpen, QStringLiteral("LiteratureStore is not open"));
    return false;
}

bool LiteratureStore::exec(QSqlDatabase &db, const QString &sql) const
{
    QSqlQuery query(db);
    if (!query.exec(sql)) {
        setError(Error::SchemaFailed,
                 QStringLiteral("%1: %2").arg(query.lastError().text(), sql));
        return false;
    }
    return true;
}

// --- Schema ----------------------------------------------------------------

bool LiteratureStore::migrate()
{
    if (!ensureOpen()) {
        return false;
    }
    clearError();

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    int version = 0;
    {
        QSqlQuery query(db);
        if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
            setError(Error::SchemaFailed,
                     QStringLiteral("Cannot read schema version: %1")
                         .arg(query.lastError().text()));
            return false;
        }
        version = query.value(0).toInt();
    }

    if (version > SchemaVersion) {
        setError(Error::Unsupported,
                 QStringLiteral("Database schema version %1 is newer than the "
                                "supported version %2")
                     .arg(version)
                     .arg(SchemaVersion));
        return false;
    }

    if (version == SchemaVersion) {
        return true;
    }

    // Probe FTS5 before creating the schema: the shadow table and its triggers
    // are only valid when the SQLite build has FTS5 compiled in. A distro
    // sqlite without it still gets a working (slower) LIKE-based search.
    bool hasFts5 = false;
    {
        QSqlQuery probe(db);
        hasFts5 = probe.exec(QStringLiteral("CREATE VIRTUAL TABLE temp.fts_probe USING fts5(x)"));
        if (hasFts5) {
            probe.exec(QStringLiteral("DROP TABLE temp.fts_probe"));
        }
    }

    if (!db.transaction()) {
        setError(Error::SchemaFailed,
                 QStringLiteral("Cannot start migration transaction: %1")
                     .arg(db.lastError().text()));
        return false;
    }

    const auto fail = [this, &db](const QString &what) {
        db.rollback();
        setError(Error::SchemaFailed, what);
        return false;
    };

    if (version < 1) {
        // Documents are keyed by a content hash so re-ingesting the same paper
        // updates the existing row instead of duplicating it.
        if (!exec(db, QStringLiteral(
                          "CREATE TABLE IF NOT EXISTS docs ("
                          "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                          "  content_hash TEXT NOT NULL UNIQUE,"
                          "  title TEXT NOT NULL DEFAULT '',"
                          "  authors TEXT NOT NULL DEFAULT '',"
                          "  year INTEGER NOT NULL DEFAULT 0,"
                          "  source_path TEXT NOT NULL DEFAULT '',"
                          "  origin TEXT NOT NULL DEFAULT '',"
                          "  schema_version TEXT NOT NULL DEFAULT '',"
                          "  ingested_at INTEGER NOT NULL DEFAULT 0,"
                          "  raw_json BLOB"
                          ")"))) {
            return fail(m_lastErrorString);
        }

        // One row per Docling item (text/table/picture). Page and bounding box
        // are kept so the agent can cite a location in the PDF later on.
        if (!exec(db, QStringLiteral(
                          "CREATE TABLE IF NOT EXISTS items ("
                          "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                          "  doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                          "  self_ref TEXT,"
                          "  kind TEXT NOT NULL DEFAULT '',"
                          "  label TEXT NOT NULL DEFAULT '',"
                          "  page INTEGER NOT NULL DEFAULT 0,"
                          "  bbox_left REAL NOT NULL DEFAULT 0,"
                          "  bbox_top REAL NOT NULL DEFAULT 0,"
                          "  bbox_right REAL NOT NULL DEFAULT 0,"
                          "  bbox_bottom REAL NOT NULL DEFAULT 0,"
                          "  text TEXT NOT NULL DEFAULT '',"
                          "  parent_ref TEXT,"
                          "  ordinal INTEGER NOT NULL DEFAULT 0"
                          ")"))) {
            return fail(m_lastErrorString);
        }

        // Reading order lookups dominate: every list view and every "show me
        // the paper body" query uses (doc_id, ordinal).
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_items_doc_ordinal "
                          "ON items(doc_id, ordinal)"))) {
            return fail(m_lastErrorString);
        }

        if (hasFts5) {
            // External-content FTS5 table: the indexed text is not duplicated,
            // items.text remains the single source of truth.
            if (!exec(db, QStringLiteral(
                              "CREATE VIRTUAL TABLE IF NOT EXISTS items_fts USING fts5("
                              "  text,"
                              "  content='items',"
                              "  content_rowid='id'"
                              ")"))) {
                return fail(m_lastErrorString);
            }

            // Triggers keep the index in sync for every write path, including
            // the DELETE that storeDocument() issues when re-ingesting a paper.
            if (!exec(db, QStringLiteral(
                              "CREATE TRIGGER IF NOT EXISTS items_ai AFTER INSERT ON items BEGIN "
                              "  INSERT INTO items_fts(rowid, text) VALUES (new.id, new.text);"
                              "END"))) {
                return fail(m_lastErrorString);
            }
            if (!exec(db, QStringLiteral(
                              "CREATE TRIGGER IF NOT EXISTS items_ad AFTER DELETE ON items BEGIN "
                              "  INSERT INTO items_fts(items_fts, rowid, text) "
                              "  VALUES ('delete', old.id, old.text);"
                              "END"))) {
                return fail(m_lastErrorString);
            }
            if (!exec(db, QStringLiteral(
                              "CREATE TRIGGER IF NOT EXISTS items_au AFTER UPDATE ON items BEGIN "
                              "  INSERT INTO items_fts(items_fts, rowid, text) "
                              "  VALUES ('delete', old.id, old.text);"
                              "  INSERT INTO items_fts(rowid, text) VALUES (new.id, new.text);"
                              "END"))) {
                return fail(m_lastErrorString);
            }
        }
    }

    if (version < 2) {
        // v2: formula support. Docling's do_formula_enrichment returns formulas
        // as items tagged "formula", whose text is the LaTeX source. Equations
        // get their own table because callers look them up by number, which is
        // meaningless for ordinary paragraphs.
        //
        // ALTER TABLE ... ADD COLUMN is the only schema change SQLite allows
        // without a table rebuild, and it is exactly what these two additions
        // need. ADD COLUMN fails on an existing column, so it is guarded by the
        // version check rather than IF NOT EXISTS (which it does not support).
        if (!exec(db, QStringLiteral(
                          "ALTER TABLE items ADD COLUMN coord_origin TEXT NOT NULL DEFAULT ''"))) {
            return fail(m_lastErrorString);
        }
        if (!exec(db, QStringLiteral(
                          "ALTER TABLE items ADD COLUMN item_type TEXT NOT NULL DEFAULT 'text'"))) {
            return fail(m_lastErrorString);
        }

        if (!exec(db, QStringLiteral(
                          "CREATE TABLE IF NOT EXISTS equations ("
                          "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                          "  doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                          "  item_id INTEGER REFERENCES items(id) ON DELETE CASCADE,"
                          "  latex TEXT NOT NULL DEFAULT '',"
                          "  number_label TEXT NOT NULL DEFAULT '',"
                          "  number REAL NOT NULL DEFAULT 0,"
                          "  explicit_number INTEGER NOT NULL DEFAULT 0,"
                          "  page INTEGER NOT NULL DEFAULT 0,"
                          "  bbox_left REAL NOT NULL DEFAULT 0,"
                          "  bbox_top REAL NOT NULL DEFAULT 0,"
                          "  bbox_right REAL NOT NULL DEFAULT 0,"
                          "  bbox_bottom REAL NOT NULL DEFAULT 0,"
                          "  self_ref TEXT,"
                          "  reference_context TEXT NOT NULL DEFAULT '',"
                          "  ordinal INTEGER NOT NULL DEFAULT 0"
                          ")"))) {
            return fail(m_lastErrorString);
        }

        // The lookup the user asked for: "give me equation (12) of this paper".
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_equations_doc_number "
                          "ON equations(doc_id, number)"))) {
            return fail(m_lastErrorString);
        }
        // Appearance order, used for listings and for the implicit numbering.
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_equations_doc_ordinal "
                          "ON equations(doc_id, ordinal)"))) {
            return fail(m_lastErrorString);
        }
    }

    if (version < 4) {
        // v4: drop UNIQUE(doc_id, number_label) from equations.
        //
        // The constraint assumed a paper never prints the same equation number
        // twice. That assumption is wrong often enough to matter: Docling emits
        // the same \tag number for restated formulas and for equations its
        // enrichment detects in two places (body and appendix), and a partial
        // re-ingestion renumbers a section from (1). With the index in place a
        // single such duplicate aborted the whole ingestion transaction, so the
        // paper - not just the offending equation - failed to store.
        //
        // Uniqueness is now enforced at the API boundary instead, where a
        // collision can be resolved into a distinct label ("(5 bis)") rather
        // than rejected; see distinctNumberLabel(). Label lookups keep an index
        // of their own, created below.
        //
        // SQLite cannot drop a constraint, so this is the documented table
        // rebuild: create the replacement, copy the rows, swap. Rows that
        // violate the old constraint cannot exist, so the copy is total.
        if (!exec(db, QStringLiteral(
                          "CREATE TABLE equations_v4 ("
                          "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                          "  doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                          "  item_id INTEGER REFERENCES items(id) ON DELETE CASCADE,"
                          "  latex TEXT NOT NULL DEFAULT '',"
                          "  number_label TEXT NOT NULL DEFAULT '',"
                          "  number REAL NOT NULL DEFAULT 0,"
                          "  explicit_number INTEGER NOT NULL DEFAULT 0,"
                          "  page INTEGER NOT NULL DEFAULT 0,"
                          "  bbox_left REAL NOT NULL DEFAULT 0,"
                          "  bbox_top REAL NOT NULL DEFAULT 0,"
                          "  bbox_right REAL NOT NULL DEFAULT 0,"
                          "  bbox_bottom REAL NOT NULL DEFAULT 0,"
                          "  self_ref TEXT,"
                          "  reference_context TEXT NOT NULL DEFAULT '',"
                          "  ordinal INTEGER NOT NULL DEFAULT 0"
                          ")"))) {
            return fail(m_lastErrorString);
        }
        if (!exec(db, QStringLiteral(
                          "INSERT INTO equations_v4 (id, doc_id, item_id, latex,"
                          "  number_label, number, explicit_number, page,"
                          "  bbox_left, bbox_top, bbox_right, bbox_bottom, self_ref,"
                          "  reference_context, ordinal)"
                          " SELECT id, doc_id, item_id, latex, number_label, number,"
                          "  explicit_number, page, bbox_left, bbox_top, bbox_right,"
                          "  bbox_bottom, self_ref, reference_context, ordinal"
                          " FROM equations"))) {
            return fail(m_lastErrorString);
        }
        if (!exec(db, QStringLiteral("DROP TABLE equations"))) {
            return fail(m_lastErrorString);
        }
        if (!exec(db, QStringLiteral("ALTER TABLE equations_v4 RENAME TO equations"))) {
            return fail(m_lastErrorString);
        }
        // The old indexes belonged to the dropped table and went with it.
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_equations_doc_number "
                          "ON equations(doc_id, number)"))) {
            return fail(m_lastErrorString);
        }
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_equations_doc_ordinal "
                          "ON equations(doc_id, ordinal)"))) {
            return fail(m_lastErrorString);
        }
        // Label lookups ("equation (12)") previously rode on the UNIQUE index.
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_equations_doc_label "
                          "ON equations(doc_id, number_label)"))) {
            return fail(m_lastErrorString);
        }
    }

    if (version < 3) {
        // v3: "have I already ingested this file?" is the only question that can
        // be answered before conversion, because the content hash is computed
        // from what Docling extracted. Without an index that lookup is a full
        // scan of docs; with one it is what lets the ingester skip a re-convert.
        //
        // Deliberately not UNIQUE: the same paper legitimately lives in several
        // directories, and a unique constraint would make the second ingestion
        // of a copy fail instead of updating the existing row.
        //
        // A full (not partial) index on purpose: SQLite cannot use a partial
        // index for the "source_path IN (...)" lookup unless the statement
        // repeats the index predicate, and the rows that share the '' default
        // are few, so there is nothing to gain from excluding them.
        if (!exec(db, QStringLiteral(
                          "CREATE INDEX IF NOT EXISTS idx_docs_source_path "
                          "ON docs(source_path)"))) {
            return fail(m_lastErrorString);
        }
    }

    // PRAGMA user_version takes a literal, not a bound parameter.
    if (!exec(db, QStringLiteral("PRAGMA user_version=%1").arg(SchemaVersion))) {
        return fail(m_lastErrorString);
    }

    if (!db.commit()) {
        db.rollback();
        setError(Error::SchemaFailed,
                 QStringLiteral("Cannot commit migration: %1").arg(db.lastError().text()));
        return false;
    }

    m_searchBackend = hasFts5 ? SearchBackend::Fts5 : SearchBackend::Like;
    return true;
}

int LiteratureStore::schemaVersion() const
{
    if (!ensureOpen()) {
        return -1;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("PRAGMA user_version")) || !query.next()) {
        return -1;
    }
    return query.value(0).toInt();
}

LiteratureStore::SearchBackend LiteratureStore::searchBackend() const
{
    return m_searchBackend;
}

// --- Documents -------------------------------------------------------------

bool LiteratureStore::storeDocument(LiteratureDocument &document,
                                    QVector<LiteratureItem> &items,
                                    const QJsonObject &rawJson,
                                    Error *error)
{
    QVector<LiteratureEquation> noEquations;
    return storeDocument(document, items, noEquations, rawJson, error);
}

bool LiteratureStore::storeDocument(LiteratureDocument &document,
                                    QVector<LiteratureItem> &items,
                                    QVector<LiteratureEquation> &equations,
                                    const QJsonObject &rawJson,
                                    Error *error)
{
    const auto finish = [this, error](bool ok) {
        if (error) {
            *error = ok ? Error::None : m_lastError;
        }
        return ok;
    };

    clearError();

    if (!ensureOpen()) {
        return finish(false);
    }
    if (document.contentHash.trimmed().isEmpty()) {
        setError(Error::InvalidArgument,
                 QStringLiteral("LiteratureDocument::contentHash must be set"));
        return finish(false);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    if (!db.transaction()) {
        setError(Error::QueryFailed,
                 QStringLiteral("Cannot start transaction: %1").arg(db.lastError().text()));
        return finish(false);
    }

    // Upsert on the content hash: re-processing a paper rewrites its metadata
    // and its items but keeps the surrogate id, so anything referencing
    // docs.id (a cached snippet, a chat citation) stays valid.
    //
    // Whether this is an insert or an update is determined up front rather than
    // from the UPSERT's change count: SQLite reports "rows modified", which is
    // also 1 for an update, so it cannot distinguish the two. Probing inside the
    // transaction is race free for this store, because a LiteratureStore owns
    // its SQLite connection and one instance is used from one thread.
    bool created = false;
    {
        QSqlQuery probe(db);
        probe.prepare(QStringLiteral("SELECT 1 FROM docs WHERE content_hash = ?"));
        probe.addBindValue(document.contentHash);
        if (!probe.exec()) {
            db.rollback();
            setError(Error::QueryFailed, probe.lastError().text());
            return finish(false);
        }
        created = !probe.next();
    }

    {
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "INSERT INTO docs (content_hash, title, authors, year, source_path,"
            "                  origin, schema_version, ingested_at, raw_json)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)"
            " ON CONFLICT(content_hash) DO UPDATE SET"
            "   title=excluded.title,"
            "   authors=excluded.authors,"
            "   year=excluded.year,"
            "   source_path=excluded.source_path,"
            "   origin=excluded.origin,"
            "   schema_version=excluded.schema_version,"
            "   ingested_at=excluded.ingested_at,"
            "   raw_json=excluded.raw_json"));
        query.addBindValue(document.contentHash);
        // Every text column of docs is NOT NULL, and a default-constructed
        // QString binds as SQL NULL - which the schema rejects. Docling does not
        // always supply authors/origin/schema_version, so coerce them.
        query.addBindValue(notNullVariant(document.title));
        query.addBindValue(notNullVariant(document.authors));
        query.addBindValue(document.year);
        query.addBindValue(notNullVariant(document.sourcePath));
        query.addBindValue(notNullVariant(document.origin));
        query.addBindValue(notNullVariant(document.schemaVersion));
        query.addBindValue(QDateTime::currentDateTimeUtc().toSecsSinceEpoch());

        if (rawJson.isEmpty()) {
            query.addBindValue(QVariant(QMetaType(QMetaType::QByteArray)));
        } else {
            // Stored compressed: Docling output is verbose JSON and can easily
            // reach tens of megabytes for a long paper.
            query.addBindValue(qCompress(QJsonDocument(rawJson).toJson(QJsonDocument::Compact)));
        }

        if (!query.exec()) {
            db.rollback();
            setError(Error::QueryFailed, query.lastError().text());
            return finish(false);
        }
    }

    qint64 docId = document.id;
    {
        QSqlQuery query(db);
        query.prepare(QStringLiteral("SELECT id FROM docs WHERE content_hash = ?"));
        query.addBindValue(document.contentHash);
        if (!query.exec() || !query.next()) {
            db.rollback();
            setError(Error::QueryFailed,
                     QStringLiteral("Cannot resolve document id: %1")
                         .arg(query.lastError().text()));
            return finish(false);
        }
        docId = query.value(0).toLongLong();
    }

    // Replace the previous items. The delete triggers drop the matching FTS
    // rows, so a re-ingestion cannot leave stale index entries behind.
    {
        QSqlQuery query(db);
        query.prepare(QStringLiteral("DELETE FROM items WHERE doc_id = ?"));
        query.addBindValue(docId);
        if (!query.exec()) {
            db.rollback();
            setError(Error::QueryFailed, query.lastError().text());
            return finish(false);
        }
    }

    {
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "INSERT INTO items (doc_id, self_ref, kind, label, page,"
            "                   bbox_left, bbox_top, bbox_right, bbox_bottom,"
            "                   text, parent_ref, ordinal, coord_origin, item_type)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));

        for (int i = 0; i < items.size(); ++i) {
            LiteratureItem &item = items[i];

            query.addBindValue(docId);
            query.addBindValue(nullableVariant(item.selfRef));
            query.addBindValue(notNullVariant(item.kind));
            query.addBindValue(notNullVariant(item.label));
            query.addBindValue(item.page);
            query.addBindValue(item.bboxLeft);
            query.addBindValue(item.bboxTop);
            query.addBindValue(item.bboxRight);
            query.addBindValue(item.bboxBottom);
            query.addBindValue(notNullVariant(item.text));
            query.addBindValue(nullableVariant(item.parentRef));
            // Callers are not required to number their items; fall back to the
            // position in the vector, which is Docling's reading order.
            query.addBindValue(item.ordinal != 0 ? item.ordinal : i);
            query.addBindValue(notNullVariant(item.coordOrigin));
            // Keep item_type in step with kind so the two can never disagree
            // for rows written through this path.
            query.addBindValue(item.kind == QLatin1String("formula")
                                   ? QStringLiteral("formula")
                                   : QStringLiteral("text"));

            if (!query.exec()) {
                db.rollback();
                setError(Error::QueryFailed,
                         QStringLiteral("Cannot insert item %1: %2")
                             .arg(i)
                             .arg(query.lastError().text()));
                return finish(false);
            }

            item.id = query.lastInsertId().toLongLong();
            item.docId = docId;
            if (item.ordinal == 0) {
                item.ordinal = i;
            }
        }
    }

    // Replace any equations from a previous ingestion of the same paper, then
    // write the new ones. Doing this after the items means the linked item ids
    // are already known.
    if (!equations.isEmpty()) {
        QSqlQuery cleanup(db);
        cleanup.prepare(QStringLiteral("DELETE FROM equations WHERE doc_id = ?"));
        cleanup.addBindValue(docId);
        if (!cleanup.exec()) {
            db.rollback();
            setError(Error::QueryFailed, cleanup.lastError().text());
            return finish(false);
        }
    }

    {
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "INSERT INTO equations (doc_id, item_id, latex, number_label, number,"
            "                       explicit_number, page, bbox_left, bbox_top,"
            "                       bbox_right, bbox_bottom, self_ref,"
            "                       reference_context, ordinal)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));

        // Labels already handed out for this document. Docling repeats numbers
        // (restated formulas, enrichment finding the same equation twice) and a
        // partial re-ingestion renumbers a section, so a duplicate is expected
        // input, not a caller error. It used to abort the whole transaction -
        // losing the paper - so duplicates are resolved here instead.
        //
        // Seeded empty because the previous rows were just deleted inside this
        // same transaction; the vector then tracks what this call is writing.
        QStringList usedLabels;
        usedLabels.reserve(equations.size());

        for (int i = 0; i < equations.size(); ++i) {
            LiteratureEquation &eq = equations[i];

            // Equations are always stored with a label; callers that leave it
            // empty get the position-based fallback so lookups stay possible.
            const QString requested = eq.numberLabel.isEmpty()
                ? QStringLiteral("(%1)").arg(i + 1)
                : eq.numberLabel;
            const QString label = distinctNumberLabel(requested, usedLabels);

            query.addBindValue(docId);
            query.addBindValue(eq.itemId > 0 ? QVariant(eq.itemId)
                                             : QVariant(QMetaType(QMetaType::LongLong)));
            query.addBindValue(notNullVariant(eq.latex));
            query.addBindValue(notNullVariant(label));
            query.addBindValue(eq.number != 0.0 ? eq.number : double(i + 1));
            query.addBindValue(eq.explicitNumber ? 1 : 0);
            query.addBindValue(eq.page);
            query.addBindValue(eq.bboxLeft);
            query.addBindValue(eq.bboxTop);
            query.addBindValue(eq.bboxRight);
            query.addBindValue(eq.bboxBottom);
            query.addBindValue(nullableVariant(eq.selfRef));
            query.addBindValue(notNullVariant(eq.referenceContext));
            query.addBindValue(i);

            if (!query.exec()) {
                db.rollback();
                setError(Error::QueryFailed,
                         QStringLiteral("Cannot insert equation %1 (%2): %3")
                             .arg(i)
                             .arg(label)
                             .arg(query.lastError().text()));
                return finish(false);
            }

            eq.id = query.lastInsertId().toLongLong();
            eq.docId = docId;
            // Report the label that was actually stored, so a caller that logs
            // or cites eq.numberLabel does not claim a label the row lacks.
            eq.numberLabel = label;
            if (eq.number == 0.0) {
                eq.number = double(i + 1);
            }
        }
    }

    if (!db.commit()) {
        const QString message = db.lastError().text();
        db.rollback();
        setError(Error::QueryFailed, QStringLiteral("Commit failed: %1").arg(message));
        return finish(false);
    }

    // Only publish the ids once the data is durable.
    document.id = docId;
    document.created = created;
    if (document.ingestedAt.isNull()) {
        document.ingestedAt = QDateTime::currentDateTimeUtc();
    }
    return finish(true);
}

std::optional<LiteratureDocument> LiteratureStore::document(qint64 id) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT * FROM docs WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return documentFromQuery(query);
}

std::optional<LiteratureDocument> LiteratureStore::documentByHash(const QString &contentHash) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT * FROM docs WHERE content_hash = ?"));
    query.addBindValue(contentHash);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return documentFromQuery(query);
}

std::optional<LiteratureDocument> LiteratureStore::documentBySourcePath(
    const QString &sourcePath) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    // Every row ingested without a path shares source_path = '', so an empty
    // argument must never match one of them.
    if (sourcePath.trimmed().isEmpty()) {
        return std::nullopt;
    }

    // Build the set of spellings under which the same file may have been
    // stored. Conversion is expensive, so this lookup errs on the side of
    // matching: a false positive just means an already known paper is reported
    // as known, while a false negative would re-convert it.
    QStringList candidates{sourcePath};
    const QString absolute = QDir::cleanPath(
        QFileInfo(sourcePath).isAbsolute() ? sourcePath
                                           : QDir::current().absoluteFilePath(sourcePath));
    if (!candidates.contains(absolute)) {
        candidates.append(absolute);
    }
    // canonicalFilePath resolves symlinks and removes "..", but returns an empty
    // string when the file no longer exists; a deleted PDF still counts as
    // already ingested, so the other spellings must stand on their own.
    const QString canonical = QFileInfo(sourcePath).canonicalFilePath();
    if (!canonical.isEmpty() && !candidates.contains(canonical)) {
        candidates.append(canonical);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM docs WHERE source_path IN (?, ?, ?) "
        "ORDER BY ingested_at DESC LIMIT 1"));
    for (int i = 0; i < 3; ++i) {
        query.addBindValue(i < candidates.size() ? candidates.at(i) : QString());
    }

    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return documentFromQuery(query);
}

QVector<LiteratureDocument> LiteratureStore::documents(int limit, bool withItemCounts) const
{
    clearError();
    QVector<LiteratureDocument> result;
    if (!ensureOpen()) {
        return result;
    }

    QString sql;
    if (withItemCounts) {
        // A correlated subquery keeps this a single pass over docs while still
        // returning documents that have no items at all (count 0).
        sql = QStringLiteral(
            "SELECT docs.*, "
            "  (SELECT COUNT(*) FROM items WHERE items.doc_id = docs.id) AS item_count "
            "FROM docs ORDER BY ingested_at DESC, id DESC");
    } else {
        sql = QStringLiteral(
            "SELECT docs.*, 0 AS item_count FROM docs "
            "ORDER BY ingested_at DESC, id DESC");
    }
    if (limit > 0) {
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(sql)) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    result.reserve(qMax(0, query.size()));
    while (query.next()) {
        result.append(documentFromQuery(query));
    }
    return result;
}

int LiteratureStore::documentCount() const
{
    clearError();
    if (!ensureOpen()) {
        return 0;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM docs")) || !query.next()) {
        setError(Error::QueryFailed, query.lastError().text());
        return 0;
    }
    return query.value(0).toInt();
}

bool LiteratureStore::removeDocument(qint64 id)
{
    clearError();
    if (!ensureOpen()) {
        return false;
    }
    if (id <= 0) {
        setError(Error::InvalidArgument, QStringLiteral("Invalid document id"));
        return false;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    // The items are removed by the ON DELETE CASCADE clause; the delete
    // triggers take care of the FTS index.
    query.prepare(QStringLiteral("DELETE FROM docs WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return false;
    }
    return query.numRowsAffected() > 0;
}

// --- Items -----------------------------------------------------------------

QVector<LiteratureItem> LiteratureStore::items(qint64 docId, int limit) const
{
    clearError();
    QVector<LiteratureItem> result;
    if (!ensureOpen()) {
        return result;
    }

    QString sql = QStringLiteral(
        "SELECT * FROM items WHERE doc_id = ? ORDER BY ordinal, id");
    if (limit > 0) {
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(sql);
    query.addBindValue(docId);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    while (query.next()) {
        result.append(itemFromQuery(query));
    }
    return result;
}

std::optional<LiteratureItem> LiteratureStore::item(qint64 itemId) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT * FROM items WHERE id = ?"));
    query.addBindValue(itemId);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return itemFromQuery(query);
}

QVector<LiteratureItem> LiteratureStore::itemsOnPage(qint64 docId, int page) const
{
    clearError();
    QVector<LiteratureItem> result;
    if (!ensureOpen()) {
        return result;
    }
    if (docId <= 0 || page <= 0) {
        setError(Error::InvalidArgument, QStringLiteral("itemsOnPage() needs a document and a positive page"));
        return result;
    }

    // Ordered by ordinal rather than by bbox: Docling's reading order is what a
    // reader follows, and bbox order differs for multi-column layouts.
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM items WHERE doc_id = ? AND page = ? ORDER BY ordinal, id"));
    query.addBindValue(docId);
    query.addBindValue(page);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    while (query.next()) {
        result.append(itemFromQuery(query));
    }
    return result;
}

QVector<LiteratureItem> LiteratureStore::itemsAround(qint64 docId, int ordinal,
                                                    int before, int after) const
{
    clearError();
    QVector<LiteratureItem> result;
    if (!ensureOpen()) {
        return result;
    }
    if (docId <= 0) {
        setError(Error::InvalidArgument, QStringLiteral("itemsAround() needs a document"));
        return result;
    }

    const int preceding = qMax(0, before);
    const int following = qMax(0, after);

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    // The centre and its predecessors come from one query: "ordinal <= ?" with a
    // DESC ordering and a LIMIT keeps the closest neighbours rather than the
    // first ones in the document. Results arrive newest-first and are reversed
    // for reading order. Selecting by ordering instead of by arithmetic on
    // ordinal keeps the window full when the document has gaps (skipped items,
    // partial ingestion).
    {
        QSqlQuery earlier(db);
        earlier.prepare(QStringLiteral(
            "SELECT * FROM items WHERE doc_id = ? AND ordinal <= ? "
            "ORDER BY ordinal DESC, id DESC LIMIT %1").arg(preceding + 1));
        earlier.addBindValue(docId);
        earlier.addBindValue(ordinal);
        if (!earlier.exec()) {
            setError(Error::QueryFailed, earlier.lastError().text());
            return result;
        }
        while (earlier.next()) {
            result.prepend(itemFromQuery(earlier));
        }
    }

    // Successors use a strict ">": the centre was already collected above, so
    // anything sharing its ordinal must not be added twice.
    if (following > 0) {
        QSqlQuery later(db);
        later.prepare(QStringLiteral(
            "SELECT * FROM items WHERE doc_id = ? AND ordinal > ? "
            "ORDER BY ordinal, id LIMIT %1").arg(following));
        later.addBindValue(docId);
        later.addBindValue(ordinal);
        if (!later.exec()) {
            setError(Error::QueryFailed, later.lastError().text());
            return result;
        }
        while (later.next()) {
            result.append(itemFromQuery(later));
        }
    }

    return result;
}

QVector<LiteratureItem> LiteratureStore::itemsFrom(qint64 docId, int fromOrdinal, int limit) const
{
    clearError();
    QVector<LiteratureItem> result;
    if (!ensureOpen()) {
        return result;
    }
    if (docId <= 0) {
        setError(Error::InvalidArgument, QStringLiteral("itemsFrom() needs a document"));
        return result;
    }

    QString sql = QStringLiteral(
        "SELECT * FROM items WHERE doc_id = ? AND ordinal >= ? ORDER BY ordinal, id");
    if (limit > 0) {
        sql += QStringLiteral(" LIMIT %1").arg(limit);
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(sql);
    query.addBindValue(docId);
    query.addBindValue(qMax(0, fromOrdinal));
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    while (query.next()) {
        result.append(itemFromQuery(query));
    }
    return result;
}

QByteArray LiteratureStore::rawJson(qint64 docId) const
{
    clearError();
    if (!ensureOpen()) {
        return QByteArray();
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT raw_json FROM docs WHERE id = ?"));
    query.addBindValue(docId);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return QByteArray();
    }
    if (!query.next()) {
        return QByteArray();
    }

    const QByteArray stored = query.value(0).toByteArray();
    if (stored.isEmpty()) {
        return QByteArray();
    }
    const QByteArray inflated = qUncompress(stored);
    // qUncompress returns an empty array for data that was never compressed.
    return inflated.isEmpty() ? stored : inflated;
}

// --- Search ----------------------------------------------------------------

QVector<LiteratureSearchHit> LiteratureStore::search(const QString &query,
                                                     int limit,
                                                     qint64 docId,
                                                     int contextChars) const
{
    clearError();
    QVector<LiteratureSearchHit> result;

    if (!ensureOpen()) {
        return result;
    }

    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return result;
    }

    // Both backends derive their terms the same way, so a query either works
    // on both or on neither.
    const QStringList terms = searchTerms(trimmed);
    if (terms.isEmpty()) {
        return result;
    }

    const int effectiveLimit = limit > 0 ? limit : DefaultSearchLimit;
    const int context = qMax(16, contextChars);
    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    if (m_searchBackend == SearchBackend::Fts5) {
        QString sql = QStringLiteral(
            "SELECT i.id AS item_id, i.doc_id AS doc_id, d.title AS doc_title,"
            "       i.label AS label, i.page AS page,"
            "       i.bbox_left AS bbox_left, i.bbox_top AS bbox_top,"
            "       i.bbox_right AS bbox_right, i.bbox_bottom AS bbox_bottom,"
            "       snippet(items_fts, 0, '[', ']', '...', %1) AS snippet,"
            "       bm25(items_fts) AS rank "
            "FROM items_fts "
            "JOIN items i ON i.id = items_fts.rowid "
            "JOIN docs d ON d.id = i.doc_id "
            "WHERE items_fts MATCH ?");
        if (docId > 0) {
            sql += QStringLiteral(" AND i.doc_id = ?");
        }
        // bm25() is negative and lower is better, so ascending order returns
        // the most relevant rows first.
        sql += QStringLiteral(" ORDER BY rank LIMIT %1").arg(effectiveLimit);

        QSqlQuery ftsQuery(db);
        ftsQuery.prepare(sql.arg(context / 8)); // snippet() counts tokens, not characters
        ftsQuery.addBindValue(toFtsQuery(trimmed));
        if (docId > 0) {
            ftsQuery.addBindValue(docId);
        }

        if (ftsQuery.exec()) {
            while (ftsQuery.next()) {
                LiteratureSearchHit hit;
                hit.itemId = longValue(ftsQuery, QStringLiteral("item_id"));
                hit.docId = longValue(ftsQuery, QStringLiteral("doc_id"));
                hit.docTitle = stringValue(ftsQuery, QStringLiteral("doc_title"));
                hit.label = stringValue(ftsQuery, QStringLiteral("label"));
                hit.page = intValue(ftsQuery, QStringLiteral("page"));
                hit.bboxLeft = value(ftsQuery, QStringLiteral("bbox_left")).toDouble();
                hit.bboxTop = value(ftsQuery, QStringLiteral("bbox_top")).toDouble();
                hit.bboxRight = value(ftsQuery, QStringLiteral("bbox_right")).toDouble();
                hit.bboxBottom = value(ftsQuery, QStringLiteral("bbox_bottom")).toDouble();
                hit.snippet = stringValue(ftsQuery, QStringLiteral("snippet"));
                hit.rank = value(ftsQuery, QStringLiteral("rank")).toDouble();
                result.append(hit);
            }
            return result;
        }

        // A malformed MATCH expression should not take the feature down; fall
        // through to the LIKE scan, which accepts any user input.
        qWarning() << "LiteratureStore: FTS5 query failed, falling back to LIKE:"
                   << ftsQuery.lastError().text();
    }

    // --- LIKE fallback -----------------------------------------------------
    // Every whitespace-separated term must occur (case-insensitive contains).
    QString sql = QStringLiteral(
        "SELECT i.id AS item_id, i.doc_id AS doc_id, d.title AS doc_title,"
        "       i.label AS label, i.page AS page,"
        "       i.bbox_left AS bbox_left, i.bbox_top AS bbox_top,"
        "       i.bbox_right AS bbox_right, i.bbox_bottom AS bbox_bottom,"
        "       i.text AS text "
        "FROM items i JOIN docs d ON d.id = i.doc_id WHERE ");
    QStringList conditions;
    conditions.reserve(terms.size());
    for (int i = 0; i < terms.size(); ++i) {
        conditions.append(QStringLiteral("i.text LIKE ? ESCAPE '\\'"));
    }
    sql += conditions.join(QLatin1String(" AND "));
    if (docId > 0) {
        sql += QStringLiteral(" AND i.doc_id = ?");
    }
    sql += QStringLiteral(" ORDER BY i.doc_id, i.ordinal LIMIT %1").arg(effectiveLimit);

    QSqlQuery likeQuery(db);
    likeQuery.prepare(sql);
    for (const QString &term : terms) {
        QString escaped = term;
        escaped.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
        escaped.replace(QLatin1Char('%'), QLatin1String("\\%"));
        escaped.replace(QLatin1Char('_'), QLatin1String("\\_"));
        likeQuery.addBindValue(QLatin1Char('%') + escaped + QLatin1Char('%'));
    }
    if (docId > 0) {
        likeQuery.addBindValue(docId);
    }

    if (!likeQuery.exec()) {
        setError(Error::QueryFailed, likeQuery.lastError().text());
        return result;
    }

    while (likeQuery.next()) {
        LiteratureSearchHit hit;
        hit.itemId = longValue(likeQuery, QStringLiteral("item_id"));
        hit.docId = longValue(likeQuery, QStringLiteral("doc_id"));
        hit.docTitle = stringValue(likeQuery, QStringLiteral("doc_title"));
        hit.label = stringValue(likeQuery, QStringLiteral("label"));
        hit.page = intValue(likeQuery, QStringLiteral("page"));
        hit.bboxLeft = value(likeQuery, QStringLiteral("bbox_left")).toDouble();
        hit.bboxTop = value(likeQuery, QStringLiteral("bbox_top")).toDouble();
        hit.bboxRight = value(likeQuery, QStringLiteral("bbox_right")).toDouble();
        hit.bboxBottom = value(likeQuery, QStringLiteral("bbox_bottom")).toDouble();
        hit.snippet = likeSnippet(stringValue(likeQuery, QStringLiteral("text")), terms, context);
        hit.rank = 0.0;
        result.append(hit);
    }
    return result;
}

// --- Equations -------------------------------------------------------------

QVector<LiteratureEquation> LiteratureStore::equations(qint64 docId) const
{
    clearError();
    QVector<LiteratureEquation> result;
    if (!ensureOpen()) {
        return result;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM equations WHERE doc_id = ? ORDER BY ordinal, id"));
    query.addBindValue(docId);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    while (query.next()) {
        result.append(equationFromQuery(query));
    }
    return result;
}

std::optional<LiteratureEquation> LiteratureStore::equation(qint64 docId,
                                                            const QString &numberLabel) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    // Accept "12", "(12)", " (12) " and "12)" alike: the parentheses are
    // presentation, not identity. The stored label keeps them for display.
    QString normalised = numberLabel.trimmed();
    normalised.remove(QLatin1Char('('));
    normalised.remove(QLatin1Char(')'));
    normalised = normalised.trimmed();

    if (normalised.isEmpty()) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);

    // Fast path: exact numeric match. "(12)" and "12" both become 12.0, and
    // this also handles "(4.2)" style sub-numbering.
    bool numeric = false;
    const double asNumber = normalised.toDouble(&numeric);
    if (numeric) {
        QSqlQuery query(db);
        query.prepare(QStringLiteral(
            "SELECT * FROM equations WHERE doc_id = ? AND number = ? "
            "ORDER BY ordinal LIMIT 1"));
        query.addBindValue(docId);
        query.addBindValue(asNumber);
        if (query.exec() && query.next()) {
            return equationFromQuery(query);
        }
    }

    // Slow path: the label may carry non-numeric decoration ("A.1", "(iii)").
    // Compare the cleaned form so both sides are treated consistently.
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM equations WHERE doc_id = ? "
        "AND TRIM(REPLACE(REPLACE(number_label, '(', ''), ')', '')) = ? "
        "ORDER BY ordinal LIMIT 1"));
    query.addBindValue(docId);
    query.addBindValue(normalised);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return equationFromQuery(query);
}

std::optional<LiteratureEquation> LiteratureStore::equationByNumber(qint64 docId,
                                                                    double number) const
{
    clearError();
    if (!ensureOpen()) {
        return std::nullopt;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM equations WHERE doc_id = ? AND number = ? "
        "ORDER BY ordinal LIMIT 1"));
    query.addBindValue(docId);
    query.addBindValue(number);
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return std::nullopt;
    }
    if (!query.next()) {
        return std::nullopt;
    }
    return equationFromQuery(query);
}

QVector<LiteratureEquation> LiteratureStore::equationsMatchingLatex(
    qint64 docId, const QString &latexFragment, int limit) const
{
    clearError();
    QVector<LiteratureEquation> result;
    if (!ensureOpen()) {
        return result;
    }

    const QString fragment = latexFragment.trimmed();
    if (fragment.isEmpty()) {
        return result;
    }

    const int effectiveLimit = limit > 0 ? limit : 20;

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT * FROM equations WHERE doc_id = ? "
        "AND latex LIKE ? ESCAPE '\\' ORDER BY ordinal LIMIT %1")
                      .arg(effectiveLimit));

    // Treat the fragment literally: LaTeX is full of %, _ and \ which are
    // LIKE wildcards or escape characters.
    QString escaped = fragment;
    escaped.replace(QLatin1Char('\\'), QLatin1String("\\\\"));
    escaped.replace(QLatin1Char('%'), QLatin1String("\\%"));
    escaped.replace(QLatin1Char('_'), QLatin1String("\\_"));

    query.addBindValue(docId);
    query.addBindValue(QLatin1Char('%') + escaped + QLatin1Char('%'));
    if (!query.exec()) {
        setError(Error::QueryFailed, query.lastError().text());
        return result;
    }

    while (query.next()) {
        result.append(equationFromQuery(query));
    }
    return result;
}

int LiteratureStore::equationCount(qint64 docId) const
{
    clearError();
    if (!ensureOpen()) {
        return 0;
    }

    QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM equations WHERE doc_id = ?"));
    query.addBindValue(docId);
    if (!query.exec() || !query.next()) {
        setError(Error::QueryFailed, query.lastError().text());
        return 0;
    }
    return query.value(0).toInt();
}
