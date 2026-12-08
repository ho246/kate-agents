#include <QCoreApplication>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include "literaturestore.h"

/**
 * Tests for LiteratureStore.
 *
 * Most cases run against ":memory:" to stay fast; the file-based cases use a
 * QTemporaryDir so WAL mode, directory creation and reopening are exercised too.
 */
class TestLiteratureStore : public QObject
{
    Q_OBJECT

private:
    static LiteratureDocument makeDocument(const QString &hash, const QString &title)
    {
        LiteratureDocument doc;
        doc.contentHash = hash;
        doc.title = title;
        doc.authors = QStringLiteral("A. Author, B. Author");
        doc.year = 2024;
        doc.sourcePath = QStringLiteral("/tmp/paper.pdf");
        doc.origin = QStringLiteral("docling");
        doc.schemaVersion = QStringLiteral("1.2.0");
        return doc;
    }

    // Builds a small Docling-like item list: a heading, two paragraphs and a
    // table row, spread over two pages.
    static QVector<LiteratureItem> makeItems()
    {
        QVector<LiteratureItem> items;
        {
            LiteratureItem item;
            item.selfRef = QStringLiteral("#/texts/0");
            item.kind = QStringLiteral("text");
            item.label = QStringLiteral("section_header");
            item.text = QStringLiteral("Introduction");
            item.page = 1;
            item.bboxLeft = 72.0;
            item.bboxTop = 100.0;
            item.bboxRight = 300.0;
            item.bboxBottom = 120.0;
            items.append(item);
        }
        {
            LiteratureItem item;
            item.selfRef = QStringLiteral("#/texts/1");
            item.kind = QStringLiteral("text");
            item.label = QStringLiteral("paragraph");
            item.text = QStringLiteral(
                "The transformer attention mechanism replaced recurrence in "
                "sequence models.");
            item.page = 1;
            item.bboxLeft = 72.0;
            item.bboxTop = 130.0;
            item.bboxRight = 500.0;
            item.bboxBottom = 200.0;
            items.append(item);
        }
        {
            LiteratureItem item;
            item.selfRef = QStringLiteral("#/texts/2");
            item.kind = QStringLiteral("text");
            item.label = QStringLiteral("paragraph");
            item.text = QStringLiteral(
                "Scaling laws for language models follow a power law with "
                "respect to compute.");
            item.page = 2;
            item.bboxLeft = 72.0;
            item.bboxTop = 100.0;
            item.bboxRight = 500.0;
            item.bboxBottom = 160.0;
            items.append(item);
        }
        {
            LiteratureItem item;
            item.selfRef = QStringLiteral("#/tables/0");
            item.kind = QStringLiteral("table");
            item.label = QStringLiteral("table");
            item.text = QStringLiteral("Model | Params | BLEU");
            item.page = 2;
            items.append(item);
        }
        return items;
    }

private slots:
    void initTestCase()
    {
        if (!LiteratureStore::isDriverAvailable()) {
            QSKIP("QSQLITE driver plugin is not installed");
        }
    }

    void driverIsAvailable()
    {
        QVERIFY(LiteratureStore::isDriverAvailable());
        QVERIFY(QSqlDatabase::drivers().contains(QStringLiteral("QSQLITE")));
    }

    void defaultDatabasePathIsUnderAppData()
    {
        const QString path = LiteratureStore::defaultDatabasePath();
        QVERIFY(!path.isEmpty());
        QVERIFY(path.endsWith(QStringLiteral("literature.db")));
        QVERIFY(path.contains(QStringLiteral("kate/agents")));
    }

    void openInMemory()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        QVERIFY(store.isOpen());
        QCOMPARE(store.databasePath(), QStringLiteral(":memory:"));
        QCOMPARE(store.schemaVersion(), LiteratureStore::SchemaVersion);
        QCOMPARE(store.documentCount(), 0);
    }

    void openEmptyPathFails()
    {
        LiteratureStore store;
        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY(!store.open(QString()));
        QVERIFY(!store.isOpen());
        Q_UNUSED(error)
    }

    void openCreatesMissingDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("nested/deeper/literature.db"));

        LiteratureStore store;
        QVERIFY(store.open(path));
        QVERIFY(store.isOpen());
        QVERIFY(QFile::exists(path));
    }

    void migrateIsIdempotent()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        {
            LiteratureStore store;
            QVERIFY(store.open(path));
            QVERIFY(store.migrate());
            QCOMPARE(store.schemaVersion(), LiteratureStore::SchemaVersion);
        }

        // Reopening an existing database must not re-run the migration or
        // fail on the already existing tables.
        LiteratureStore reopened;
        QVERIFY(reopened.open(path));
        QVERIFY(reopened.migrate());
        QCOMPARE(reopened.schemaVersion(), LiteratureStore::SchemaVersion);
    }

    /**
     * Page addressing is the reader's unit ("p. 7"), but the store orders items
     * by a document-wide ordinal, so it needs its own query rather than a
     * client-side filter over every row of the paper.
     */
    void itemsOnPageFiltersByPage()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-page"),
                                              QStringLiteral("Paged"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const QVector<LiteratureItem> pageTwo = store.itemsOnPage(doc.id, 2);
        QCOMPARE(pageTwo.size(), 2);
        for (const LiteratureItem &item : pageTwo) {
            QCOMPARE(item.page, 2);
        }
        // Reading order is ordinal order, whatever the page number.
        QCOMPARE(pageTwo.at(0).text, QStringLiteral("Scaling laws for language models follow "
                                                    "a power law with respect to compute."));
        QCOMPARE(pageTwo.at(1).kind, QStringLiteral("table"));

        QVERIFY(store.itemsOnPage(doc.id, 99).isEmpty());
        QVERIFY(store.lastErrorString().isEmpty());
    }

    /**
     * The window must be centred on the requested ordinal and stay in reading
     * order, which is what turns a search hit into readable context.
     */
    void itemsAroundReturnsAWindowInReadingOrder()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-around"),
                                              QStringLiteral("Around"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const QVector<LiteratureItem> stored = store.items(doc.id);
        QCOMPARE(stored.size(), 4);
        const int centreOrdinal = stored.at(2).ordinal;

        const QVector<LiteratureItem> window = store.itemsAround(doc.id, centreOrdinal, 1, 1);
        QCOMPARE(window.size(), 3);
        QCOMPARE(window.at(0).selfRef, QStringLiteral("#/texts/1"));
        QCOMPARE(window.at(1).selfRef, QStringLiteral("#/texts/2"));
        QCOMPARE(window.at(2).selfRef, QStringLiteral("#/tables/0"));

        // Narrowing to the centre alone must still include it exactly once.
        const QVector<LiteratureItem> onlyCentre = store.itemsAround(doc.id, centreOrdinal, 0, 0);
        QCOMPARE(onlyCentre.size(), 1);
        QCOMPARE(onlyCentre.at(0).selfRef, QStringLiteral("#/texts/2"));
    }

    /** A window at the very start or end must not error, just be short. */
    void itemsAroundClampsAtDocumentEdges()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-edges"),
                                              QStringLiteral("Edges"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const QVector<LiteratureItem> stored = store.items(doc.id);
        const int first = stored.first().ordinal;
        const int last = stored.last().ordinal;

        const QVector<LiteratureItem> atStart = store.itemsAround(doc.id, first, 5, 1);
        QCOMPARE(atStart.size(), 2);
        QCOMPARE(atStart.at(0).selfRef, QStringLiteral("#/texts/0"));

        const QVector<LiteratureItem> atEnd = store.itemsAround(doc.id, last, 1, 5);
        QCOMPARE(atEnd.size(), 2);
        QCOMPARE(atEnd.at(1).selfRef, QStringLiteral("#/tables/0"));
    }

    /**
     * itemsFrom is how a truncated read continues, so the ordinal it is given
     * must be inclusive - otherwise one item is silently skipped per page.
     */
    void itemsFromIsInclusive()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-from"),
                                              QStringLiteral("From"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const QVector<LiteratureItem> stored = store.items(doc.id);
        const int secondOrdinal = stored.at(1).ordinal;

        const QVector<LiteratureItem> fromSecond = store.itemsFrom(doc.id, secondOrdinal, 2);
        QCOMPARE(fromSecond.size(), 2);
        QCOMPARE(fromSecond.at(0).selfRef, QStringLiteral("#/texts/1"));
        QCOMPARE(fromSecond.at(1).selfRef, QStringLiteral("#/texts/2"));

        // Past the end is empty, not an error.
        QVERIFY(store.itemsFrom(doc.id, 9999, 0).isEmpty());
        QVERIFY(store.lastErrorString().isEmpty());
    }

    void searchBackendIsReported()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        // Either backend is acceptable; the store must pick one.
        QVERIFY(store.searchBackend() == LiteratureStore::SearchBackend::Fts5
                || store.searchBackend() == LiteratureStore::SearchBackend::Like);
    }

    void storeDocumentRoundTrip()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-1"),
                                              QStringLiteral("Attention Is All You Need"));
        QVector<LiteratureItem> items = makeItems();
        const QJsonObject raw{{QStringLiteral("schema_name"), QStringLiteral("DoclingDocument")}};

        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY2(store.storeDocument(doc, items, raw, &error),
                 qPrintable(store.lastErrorString()));
        QCOMPARE(error, LiteratureStore::Error::None);

        QVERIFY(doc.id > 0);
        QCOMPARE(store.documentCount(), 1);
        QCOMPARE(store.lastErrorString(), QString());

        for (const LiteratureItem &item : items) {
            QVERIFY(item.id > 0);
            QCOMPARE(item.docId, doc.id);
        }

        // Ordinals are filled in when the caller leaves them at zero.
        QCOMPARE(items.at(0).ordinal, 0);
        QCOMPARE(items.at(1).ordinal, 1);
        QCOMPARE(items.at(3).ordinal, 3);

        const auto loaded = store.document(doc.id);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->title, doc.title);
        QCOMPARE(loaded->authors, doc.authors);
        QCOMPARE(loaded->year, 2024);
        QCOMPARE(loaded->origin, QStringLiteral("docling"));
        QCOMPARE(loaded->schemaVersion, QStringLiteral("1.2.0"));
        QVERIFY(loaded->ingestedAt.isValid());

        // Raw JSON is archived compressed and comes back inflated.
        const QByteArray archived = store.rawJson(doc.id);
        QVERIFY(!archived.isEmpty());
        QVERIFY(archived.contains("DoclingDocument"));

        const QVector<LiteratureItem> loadedItems = store.items(doc.id);
        QCOMPARE(loadedItems.size(), 4);
        QCOMPARE(loadedItems.at(0).label, QStringLiteral("section_header"));
        QCOMPARE(loadedItems.at(0).text, QStringLiteral("Introduction"));
        QCOMPARE(loadedItems.at(1).page, 1);
        QCOMPARE(loadedItems.at(2).page, 2);
        QCOMPARE(loadedItems.at(2).kind, QStringLiteral("text"));
        QCOMPARE(loadedItems.at(3).kind, QStringLiteral("table"));

        // Provenance survives the round trip, which is what makes citations
        // like "page 1, top-left 72/100" possible later.
        QVERIFY(loadedItems.at(1).hasBBox());
        QCOMPARE(loadedItems.at(1).bboxLeft, 72.0);
        QCOMPARE(loadedItems.at(1).bboxTop, 130.0);
        QVERIFY(!loadedItems.at(3).hasBBox());
    }

    void storeDocumentRequiresHash()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QString(), QStringLiteral("No Hash"));
        QVector<LiteratureItem> items = makeItems();
        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY(!store.storeDocument(doc, items, QJsonObject(), &error));
        QCOMPARE(error, LiteratureStore::Error::InvalidArgument);
        // Read the message before any other call: every public method resets
        // lastErrorString(), so it only describes the immediately preceding
        // operation.
        QVERIFY(!store.lastErrorString().isEmpty());
        QCOMPARE(store.documentCount(), 0);
    }

    void reingestIsIdempotent()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument first = makeDocument(QStringLiteral("hash-same"),
                                                QStringLiteral("First Title"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(first, items, QJsonObject()));
        const qint64 docId = first.id;

        // Same hash, updated metadata, fewer items: the document must be
        // updated in place instead of duplicated.
        LiteratureDocument second = makeDocument(QStringLiteral("hash-same"),
                                                 QStringLiteral("Updated Title"));
        second.year = 2025;
        QVector<LiteratureItem> fewer = makeItems();
        fewer.removeLast();

        QVERIFY2(store.storeDocument(second, fewer, QJsonObject()),
                 qPrintable(store.lastErrorString()));

        QCOMPARE(second.id, docId);
        QCOMPARE(store.documentCount(), 1);
        QCOMPARE(store.items(docId).size(), 3);

        const auto loaded = store.document(docId);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->title, QStringLiteral("Updated Title"));
        QCOMPARE(loaded->year, 2025);
    }

    void createdReportsInsertVersusUpdate()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument first = makeDocument(QStringLiteral("hash-created"),
                                                QStringLiteral("First"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY2(store.storeDocument(first, items, QJsonObject()),
                 qPrintable(store.lastErrorString()));
        // A new hash must report an insert.
        QVERIFY(first.created);

        // Same hash again: the row is updated in place, not inserted.
        LiteratureDocument second = makeDocument(QStringLiteral("hash-created"),
                                                 QStringLiteral("Second"));
        QVector<LiteratureItem> more = makeItems();
        QVERIFY2(store.storeDocument(second, more, QJsonObject()),
                 qPrintable(store.lastErrorString()));
        QVERIFY(!second.created);
        QCOMPARE(second.id, first.id);
        QCOMPARE(store.documentCount(), 1);

        // The flag is about the call, not the row: a different document still
        // reports an insert.
        LiteratureDocument third = makeDocument(QStringLiteral("hash-other"),
                                                QStringLiteral("Third"));
        QVector<LiteratureItem> other = makeItems();
        QVERIFY(store.storeDocument(third, other, QJsonObject()));
        QVERIFY(third.created);
        QCOMPARE(store.documentCount(), 2);

        // Updating is not an error: the error code stays None so callers do not
        // mistake idempotency for a failure.
        LiteratureStore::Error error = LiteratureStore::Error::DuplicateDocument;
        LiteratureDocument fourth = makeDocument(QStringLiteral("hash-created"),
                                                 QStringLiteral("Fourth"));
        QVector<LiteratureItem> again = makeItems();
        QVERIFY(store.storeDocument(fourth, again, QJsonObject(), &error));
        QCOMPARE(error, LiteratureStore::Error::None);
        QVERIFY(!fourth.created);
    }

    void documentBySourcePath()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-path"),
                                              QStringLiteral("Path Paper"));
        doc.sourcePath = QStringLiteral("/tmp/papers/attention.pdf");
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const auto found = store.documentBySourcePath(QStringLiteral("/tmp/papers/attention.pdf"));
        QVERIFY(found.has_value());
        QCOMPARE(found->id, doc.id);
        QCOMPARE(found->title, QStringLiteral("Path Paper"));

        // Unknown path: nothing, and no error (an empty result is a normal
        // answer to "have I seen this file?").
        QVERIFY(!store.documentBySourcePath(QStringLiteral("/tmp/papers/unknown.pdf"))
                     .has_value());
        QCOMPARE(store.lastErrorString(), QString());

        // An empty path must never match, even though rows ingested without one
        // all share the '' default. Otherwise every pathless document would be
        // reported as a match for every empty query.
        LiteratureDocument noPath = makeDocument(QStringLiteral("hash-nopath"),
                                                 QStringLiteral("No Path"));
        noPath.sourcePath = QString();
        QVector<LiteratureItem> more = makeItems();
        QVERIFY(store.storeDocument(noPath, more, QJsonObject()));
        QVERIFY(!store.documentBySourcePath(QString()).has_value());
        QVERIFY(!store.documentBySourcePath(QStringLiteral("   ")).has_value());
    }

    void documentBySourcePathMatchesEquivalentSpellings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real = dir.filePath(QStringLiteral("paper.pdf"));
        {
            QFile file(real);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("%PDF-1.4\n");
        }

        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-canon"), QStringLiteral("Canonical"));
        doc.sourcePath = real;
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        // A path with a redundant "." component must resolve to the stored row,
        // because that is how the same file can be handed to us twice.
        QString messy = dir.path() + QStringLiteral("/./paper.pdf");
        const auto found = store.documentBySourcePath(messy);
        QVERIFY2(found.has_value(), qPrintable(messy));
        QCOMPARE(found->id, doc.id);

        // A symlink to the same file counts as the same paper: storeDocument()
        // would overwrite the source path anyway, so treating it as new would
        // only cause a pointless re-conversion.
        const QString link = dir.filePath(QStringLiteral("link.pdf"));
        if (QFile::link(real, link)) {
            const auto viaLink = store.documentBySourcePath(link);
            QVERIFY(viaLink.has_value());
            QCOMPARE(viaLink->id, doc.id);
        }
    }

    void sourcePathIndexExists()
    {
        // The lookup must be index-backed, not a scan: that is the whole point
        // of the v3 migration. Verified through EXPLAIN QUERY PLAN rather than
        // by trusting sqlite_master, so a wrong index definition (e.g. one that
        // cannot serve the IN-list) is caught.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        LiteratureStore store;
        QVERIFY(store.open(path));
        QCOMPARE(store.schemaVersion(), LiteratureStore::SchemaVersion);
        QCOMPARE(LiteratureStore::SchemaVersion, 4);

        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("plan-probe"));
            db.setDatabaseName(path);
            QVERIFY(db.open());

            QSqlQuery query(db);
            QVERIFY(query.exec(QStringLiteral(
                "EXPLAIN QUERY PLAN SELECT * FROM docs WHERE source_path IN ('a','b','c')")));
            QStringList plan;
            while (query.next()) {
                plan.append(query.value(3).toString());
            }
            const QString joined = plan.join(QLatin1Char('|'));
            QVERIFY2(joined.contains(QStringLiteral("idx_docs_source_path")),
                     qPrintable(joined));

            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("plan-probe"));
    }

    void upgradeFromVersion2AddsSourcePathIndex()
    {
        // Existing installations have a v2 database. Opening it must upgrade in
        // place: keep the rows, create the index, and bump the version.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("v2-setup"));
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery query(db);
            // The v2 schema, written out literally: this test must not depend on
            // LiteratureStore::migrate() to produce its own input.
            const QStringList statements{
                QStringLiteral(
                    "CREATE TABLE docs (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " content_hash TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '',"
                    " authors TEXT NOT NULL DEFAULT '', year INTEGER NOT NULL DEFAULT 0,"
                    " source_path TEXT NOT NULL DEFAULT '', origin TEXT NOT NULL DEFAULT '',"
                    " schema_version TEXT NOT NULL DEFAULT '',"
                    " ingested_at INTEGER NOT NULL DEFAULT 0, raw_json BLOB)"),
                QStringLiteral(
                    "CREATE TABLE items (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                    " self_ref TEXT, kind TEXT NOT NULL DEFAULT '',"
                    " label TEXT NOT NULL DEFAULT '', page INTEGER NOT NULL DEFAULT 0,"
                    " bbox_left REAL NOT NULL DEFAULT 0, bbox_top REAL NOT NULL DEFAULT 0,"
                    " bbox_right REAL NOT NULL DEFAULT 0, bbox_bottom REAL NOT NULL DEFAULT 0,"
                    " text TEXT NOT NULL DEFAULT '', parent_ref TEXT,"
                    " ordinal INTEGER NOT NULL DEFAULT 0,"
                    " coord_origin TEXT NOT NULL DEFAULT '',"
                    " item_type TEXT NOT NULL DEFAULT 'text')"),
                QStringLiteral(
                    "CREATE TABLE equations (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                    " item_id INTEGER REFERENCES items(id) ON DELETE CASCADE,"
                    " latex TEXT NOT NULL DEFAULT '',"
                    " number_label TEXT NOT NULL DEFAULT '',"
                    " number REAL NOT NULL DEFAULT 0,"
                    " explicit_number INTEGER NOT NULL DEFAULT 0,"
                    " page INTEGER NOT NULL DEFAULT 0,"
                    " bbox_left REAL NOT NULL DEFAULT 0, bbox_top REAL NOT NULL DEFAULT 0,"
                    " bbox_right REAL NOT NULL DEFAULT 0, bbox_bottom REAL NOT NULL DEFAULT 0,"
                    " self_ref TEXT, reference_context TEXT NOT NULL DEFAULT '',"
                    " ordinal INTEGER NOT NULL DEFAULT 0,"
                    " UNIQUE(doc_id, number_label))"),
                QStringLiteral("PRAGMA user_version=2"),
                QStringLiteral(
                    "INSERT INTO docs (content_hash, title, source_path)"
                    " VALUES ('legacy-hash', 'Legacy Paper', '/tmp/legacy.pdf')"),
            };
            for (const QString &sql : statements) {
                QVERIFY2(query.exec(sql), qPrintable(sql + QStringLiteral(": ")
                                                   + query.lastError().text()));
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("v2-setup"));

        LiteratureStore store;
        QVERIFY2(store.open(path), qPrintable(store.lastErrorString()));
        QCOMPARE(store.schemaVersion(), 4);

        // The pre-existing row survived the upgrade and is now reachable through
        // the new lookup, which is what makes the skip work for old libraries.
        QCOMPARE(store.documentCount(), 1);
        const auto legacy = store.documentBySourcePath(QStringLiteral("/tmp/legacy.pdf"));
        QVERIFY(legacy.has_value());
        QCOMPARE(legacy->title, QStringLiteral("Legacy Paper"));
    }

    void searchBackendBehaviourIsConsistent()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-backend"),
                                              QStringLiteral("Backend"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        // The two backends differ observably: FTS5 matches whole tokens, so a
        // substring of "transformer" does not match; LIKE matches substrings,
        // so it does. This pins down which implementation is live instead of
        // silently accepting whatever happens to be configured.
        const int prefixHits = store.search(QStringLiteral("transform")).size();
        const int exactHits = store.search(QStringLiteral("transformer")).size();
        QCOMPARE(exactHits, 1);

        switch (store.searchBackend()) {
        case LiteratureStore::SearchBackend::Fts5:
            QCOMPARE(prefixHits, 0);
            break;
        case LiteratureStore::SearchBackend::Like:
            QCOMPARE(prefixHits, 1);
            break;
        case LiteratureStore::SearchBackend::None:
            QFAIL("no search backend selected after open()");
        }
    }

    void duplicateEquationLabelsAreStoredNotRejected()
    {
        // Regression: equations used to carry UNIQUE(doc_id, number_label), so a
        // paper that prints the same number twice (restated formula, equation
        // detected both in body and appendix) failed to store *at all* with a
        // "UNIQUE constraint failed" error. A duplicate is expected input and
        // must be resolved, not abort the ingestion.
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-dup-eq"),
                                              QStringLiteral("Duplicates"));
        QVector<LiteratureItem> items = makeItems();

        QVector<LiteratureEquation> equations(3);
        equations[0].latex = QStringLiteral("a = b");
        equations[0].numberLabel = QStringLiteral("(5)");
        equations[0].number = 5.0;
        equations[0].explicitNumber = true;

        // Same \tag number, reported twice by the enrichment.
        equations[1].latex = QStringLiteral("c = d");
        equations[1].numberLabel = QStringLiteral("(5)");
        equations[1].number = 5.0;
        equations[1].explicitNumber = true;

        // A third repeat goes past the named suffixes.
        equations[2].latex = QStringLiteral("e = f");
        equations[2].numberLabel = QStringLiteral("(5)");
        equations[2].number = 5.0;
        equations[2].explicitNumber = true;

        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY2(store.storeDocument(doc, items, equations, QJsonObject(), &error),
                 qPrintable(store.lastErrorString()));
        QCOMPARE(error, LiteratureStore::Error::None);

        // Nothing was lost: all three rows made it into the transaction.
        QCOMPARE(store.equationCount(doc.id), 3);

        const QVector<LiteratureEquation> stored = store.equations(doc.id);
        QCOMPARE(stored.size(), 3);
        // The first claim on a label keeps it verbatim.
        QCOMPARE(stored.at(0).numberLabel, QStringLiteral("(5)"));
        QCOMPARE(stored.at(1).numberLabel, QStringLiteral("(5 bis)"));
        QCOMPARE(stored.at(2).numberLabel, QStringLiteral("(5 ter)"));

        // The printed number survives disambiguation, so lookup by number still
        // finds the equation instead of failing on the decorated label.
        for (const LiteratureEquation &eq : stored) {
            QCOMPARE(eq.number, 5.0);
        }

        // The caller's vector reports the labels actually written, so a caller
        // that cites eq.numberLabel does not claim a label the row lacks.
        QCOMPARE(equations.at(1).numberLabel, QStringLiteral("(5 bis)"));

        // Labels stay addressable one by one.
        const auto byLabel = store.equation(doc.id, QStringLiteral("5 bis"));
        QVERIFY(byLabel.has_value());
        QCOMPARE(byLabel->latex, QStringLiteral("c = d"));
        QVERIFY(store.equation(doc.id, QStringLiteral("(5 ter)")).has_value());
    }

    void distinctNumberLabelSuffixes()
    {
        // Shape of the disambiguation, independent of the database.
        QStringList taken;
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("(2)"), taken),
                 QStringLiteral("(2)"));
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("(2)"), taken),
                 QStringLiteral("(2 bis)"));
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("(2)"), taken),
                 QStringLiteral("(2 ter)"));
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("(2)"), taken),
                 QStringLiteral("(2 quater)"));
        // Beyond the named suffixes a counter takes over, still inside the
        // parentheses so the label reads like a printed equation number.
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("(2)"), taken),
                 QStringLiteral("(2 2)"));

        // Labels without parentheses keep their shape too.
        QStringList bare;
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("A.1"), bare),
                 QStringLiteral("A.1"));
        QCOMPARE(LiteratureStore::distinctNumberLabel(QStringLiteral("A.1"), bare),
                 QStringLiteral("A.1 bis"));

        // An empty request is passed through rather than turned into a suffix.
        QStringList unused;
        QCOMPARE(LiteratureStore::distinctNumberLabel(QString(), unused), QString());
    }

    void reingestResolvesSectionRenumbering()
    {
        // A partial re-ingestion that renumbers a section from (1) again must
        // overwrite the previous equations instead of colliding with them.
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-renumber"),
                                              QStringLiteral("Renumbered"));
        QVector<LiteratureItem> items = makeItems();

        QVector<LiteratureEquation> first(2);
        first[0].latex = QStringLiteral("x = 1");
        first[0].numberLabel = QStringLiteral("(1)");
        first[0].number = 1.0;
        first[1].latex = QStringLiteral("y = 2");
        first[1].numberLabel = QStringLiteral("(2)");
        first[1].number = 2.0;
        QVERIFY2(store.storeDocument(doc, items, first, QJsonObject()),
                 qPrintable(store.lastErrorString()));
        QCOMPARE(store.equationCount(doc.id), 2);

        QVector<LiteratureItem> itemsAgain = makeItems();
        QVector<LiteratureEquation> second(2);
        second[0].latex = QStringLiteral("x = 1");
        second[0].numberLabel = QStringLiteral("(1)");
        second[0].number = 1.0;
        second[1].latex = QStringLiteral("y = 2");
        second[1].numberLabel = QStringLiteral("(1)");
        second[1].number = 1.0;
        QVERIFY2(store.storeDocument(doc, itemsAgain, second, QJsonObject()),
                 qPrintable(store.lastErrorString()));

        // The previous rows were replaced, and the repeat inside the new batch
        // was disambiguated rather than dropped.
        QCOMPARE(store.equationCount(doc.id), 2);
        const QVector<LiteratureEquation> stored = store.equations(doc.id);
        QCOMPARE(stored.at(0).latex, QStringLiteral("x = 1"));
        QCOMPARE(stored.at(1).numberLabel, QStringLiteral("(1 bis)"));
    }

    void upgradeFromVersion3DropsEquationLabelUniqueness()
    {
        // v3 databases carry UNIQUE(doc_id, number_label). The upgrade must
        // rebuild the table without losing the equations already stored, and
        // afterwards accept a duplicate label.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                        QStringLiteral("v3-setup"));
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery query(db);
            const QStringList statements{
                QStringLiteral(
                    "CREATE TABLE docs (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " content_hash TEXT NOT NULL UNIQUE, title TEXT NOT NULL DEFAULT '',"
                    " authors TEXT NOT NULL DEFAULT '', year INTEGER NOT NULL DEFAULT 0,"
                    " source_path TEXT NOT NULL DEFAULT '', origin TEXT NOT NULL DEFAULT '',"
                    " schema_version TEXT NOT NULL DEFAULT '',"
                    " ingested_at INTEGER NOT NULL DEFAULT 0, raw_json BLOB)"),
                QStringLiteral(
                    "CREATE TABLE items (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                    " self_ref TEXT, kind TEXT NOT NULL DEFAULT '',"
                    " label TEXT NOT NULL DEFAULT '', page INTEGER NOT NULL DEFAULT 0,"
                    " bbox_left REAL NOT NULL DEFAULT 0, bbox_top REAL NOT NULL DEFAULT 0,"
                    " bbox_right REAL NOT NULL DEFAULT 0, bbox_bottom REAL NOT NULL DEFAULT 0,"
                    " text TEXT NOT NULL DEFAULT '', parent_ref TEXT,"
                    " ordinal INTEGER NOT NULL DEFAULT 0,"
                    " coord_origin TEXT NOT NULL DEFAULT '',"
                    " item_type TEXT NOT NULL DEFAULT 'text')"),
                QStringLiteral(
                    "CREATE TABLE equations (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                    " doc_id INTEGER NOT NULL REFERENCES docs(id) ON DELETE CASCADE,"
                    " item_id INTEGER REFERENCES items(id) ON DELETE CASCADE,"
                    " latex TEXT NOT NULL DEFAULT '',"
                    " number_label TEXT NOT NULL DEFAULT '',"
                    " number REAL NOT NULL DEFAULT 0,"
                    " explicit_number INTEGER NOT NULL DEFAULT 0,"
                    " page INTEGER NOT NULL DEFAULT 0,"
                    " bbox_left REAL NOT NULL DEFAULT 0, bbox_top REAL NOT NULL DEFAULT 0,"
                    " bbox_right REAL NOT NULL DEFAULT 0, bbox_bottom REAL NOT NULL DEFAULT 0,"
                    " self_ref TEXT, reference_context TEXT NOT NULL DEFAULT '',"
                    " ordinal INTEGER NOT NULL DEFAULT 0,"
                    " UNIQUE(doc_id, number_label))"),
                QStringLiteral(
                    "CREATE INDEX idx_equations_doc_number ON equations(doc_id, number)"),
                QStringLiteral(
                    "CREATE INDEX idx_equations_doc_ordinal ON equations(doc_id, ordinal)"),
                QStringLiteral("CREATE INDEX idx_docs_source_path ON docs(source_path)"),
                QStringLiteral("PRAGMA user_version=3"),
                QStringLiteral(
                    "INSERT INTO docs (content_hash, title, source_path)"
                    " VALUES ('legacy-hash', 'Legacy Paper', '/tmp/legacy.pdf')"),
                QStringLiteral(
                    "INSERT INTO equations (doc_id, latex, number_label, number)"
                    " VALUES (1, 'a = b', '(7)', 7)"),
            };
            for (const QString &sql : statements) {
                QVERIFY2(query.exec(sql), qPrintable(sql + QStringLiteral(": ")
                                                   + query.lastError().text()));
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("v3-setup"));

        LiteratureStore store;
        QVERIFY2(store.open(path), qPrintable(store.lastErrorString()));
        QCOMPARE(store.schemaVersion(), 4);

        // The pre-existing equation survived the rebuild.
        QCOMPARE(store.equationCount(1), 1);
        QCOMPARE(store.equation(1, QStringLiteral("(7)"))->latex, QStringLiteral("a = b"));

        // And the constraint that used to abort ingestion is gone.
        QVector<LiteratureItem> items = makeItems();
        QVector<LiteratureEquation> equations(2);
        equations[0].latex = QStringLiteral("a = b");
        equations[0].numberLabel = QStringLiteral("(7)");
        equations[0].number = 7.0;
        equations[1].latex = QStringLiteral("c = d");
        equations[1].numberLabel = QStringLiteral("(7)");
        equations[1].number = 7.0;

        LiteratureDocument doc = makeDocument(QStringLiteral("legacy-hash"),
                                              QStringLiteral("Legacy Paper"));
        QVERIFY2(store.storeDocument(doc, items, equations, QJsonObject()),
                 qPrintable(store.lastErrorString()));
        QCOMPARE(store.equationCount(doc.id), 2);
    }

    void textWithEmbeddedNulRoundTrips()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-nul"), QStringLiteral("NUL"));
        QVector<LiteratureItem> items = makeItems();
        // Extracted PDF text occasionally contains control characters; they
        // must not truncate the stored value or break the insert.
        items[2].text = QString::fromLatin1("before\0after", 12);

        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY2(store.storeDocument(doc, items, QJsonObject(), &error),
                 qPrintable(store.lastErrorString()));
        QCOMPARE(error, LiteratureStore::Error::None);
        QCOMPARE(store.items(doc.id).size(), 4);
        QCOMPARE(store.items(doc.id).at(2).text, items[2].text);
    }

    void failedStoreDocumentLeavesNothingBehind()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        // Force the insert phase to fail after the docs row was written: a
        // second document reusing an id already taken cannot happen, so instead
        // store a valid document and verify that a subsequent invalid call
        // leaves the first one untouched (no partial overwrite).
        LiteratureDocument good = makeDocument(QStringLiteral("hash-good"),
                                               QStringLiteral("Good"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(good, items, QJsonObject()));
        const qint64 docId = good.id;

        LiteratureDocument invalid; // empty hash -> rejected before any write
        QVector<LiteratureItem> more = makeItems();
        LiteratureStore::Error error = LiteratureStore::Error::None;
        QVERIFY(!store.storeDocument(invalid, more, QJsonObject(), &error));
        QCOMPARE(error, LiteratureStore::Error::InvalidArgument);

        QCOMPARE(store.documentCount(), 1);
        QCOMPARE(store.items(docId).size(), 4);
        const auto loaded = store.document(docId);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->title, QStringLiteral("Good"));
    }

    void documentsListsNewestFirst()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        QVector<qint64> ids;
        for (int i = 0; i < 3; ++i) {
            LiteratureDocument doc = makeDocument(QStringLiteral("hash-%1").arg(i),
                                                  QStringLiteral("Doc %1").arg(i));
            QVector<LiteratureItem> items = makeItems();
            QVERIFY(store.storeDocument(doc, items, QJsonObject()));
            ids.append(doc.id);
        }

        const QVector<LiteratureDocument> all = store.documents(0, true);
        QCOMPARE(all.size(), 3);
        // Most recent ingestion first; within the same second the id decides.
        QCOMPARE(all.first().id, ids.last());
        for (const LiteratureDocument &doc : all) {
            QCOMPARE(doc.itemCount, 4);
        }

        const QVector<LiteratureDocument> limited = store.documents(2);
        QCOMPARE(limited.size(), 2);
        // Without withItemCounts the count is not populated.
        QCOMPARE(limited.first().itemCount, 0);
    }

    void removeDocumentCascades()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-del"),
                                              QStringLiteral("To Delete"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));
        const qint64 itemId = items.first().id;

        QVERIFY(store.item(itemId).has_value());
        QVERIFY(store.removeDocument(doc.id));
        QCOMPARE(store.documentCount(), 0);
        // The cascade must take the items with it.
        QVERIFY(store.items(doc.id).isEmpty());
        QVERIFY(!store.item(itemId).has_value());
        // Deleting twice reports "nothing removed" rather than an error.
        QVERIFY(!store.removeDocument(doc.id));
    }

    void searchFindsItems()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-search"),
                                              QStringLiteral("Attention Paper"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        const QVector<LiteratureSearchHit> hits = store.search(QStringLiteral("attention"));
        QCOMPARE(hits.size(), 1);
        QCOMPARE(hits.first().docId, doc.id);
        QCOMPARE(hits.first().docTitle, QStringLiteral("Attention Paper"));
        QCOMPARE(hits.first().page, 1);
        QVERIFY(hits.first().snippet.contains(QStringLiteral("attention"),
                                              Qt::CaseInsensitive));
        QVERIFY(hits.first().snippet.contains(QLatin1Char('[')));
        QVERIFY(hits.first().itemId > 0);

        // A word that does not occur anywhere yields nothing.
        QVERIFY(store.search(QStringLiteral("diffusion")).isEmpty());
        // An empty query is not an error, just no hits.
        QVERIFY(store.search(QString()).isEmpty());
        QVERIFY(store.lastErrorString().isEmpty());
    }

    void searchIsCaseInsensitive()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-case"), QStringLiteral("Case"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        QCOMPARE(store.search(QStringLiteral("TRANSFORMER")).size(), 1);
        QCOMPARE(store.search(QStringLiteral("transformer")).size(), 1);
    }

    void searchRespectsDocumentFilterAndLimit()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument first = makeDocument(QStringLiteral("hash-a"), QStringLiteral("A"));
        QVector<LiteratureItem> itemsA = makeItems();
        QVERIFY(store.storeDocument(first, itemsA, QJsonObject()));

        LiteratureDocument second = makeDocument(QStringLiteral("hash-b"), QStringLiteral("B"));
        QVector<LiteratureItem> itemsB = makeItems();
        QVERIFY(store.storeDocument(second, itemsB, QJsonObject()));

        // "attention" occurs in both documents.
        const QVector<LiteratureSearchHit> all = store.search(QStringLiteral("attention"));
        QCOMPARE(all.size(), 2);

        const QVector<LiteratureSearchHit> onlySecond =
            store.search(QStringLiteral("attention"), 10, second.id);
        QCOMPARE(onlySecond.size(), 1);
        QCOMPARE(onlySecond.first().docId, second.id);

        QCOMPARE(store.search(QStringLiteral("attention"), 1).size(), 1);
    }

    void searchHandlesHostileInput()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-hostile"),
                                              QStringLiteral("Hostile"));
        QVector<LiteratureItem> items = makeItems();
        items[1].text = QStringLiteral("Accuracy improved by 10-20% on 3:1 ratios (p<0.05).");
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));

        // These are all FTS5 operators or syntax errors if passed through raw.
        const QStringList hostile{
            QStringLiteral("10-20%"),
            QStringLiteral("3:1"),
            QStringLiteral("*"),
            QStringLiteral("\""),
            QStringLiteral("AND"),
            QStringLiteral("NEAR(a b)"),
            QStringLiteral("-"),
            QStringLiteral("^index"),
            QStringLiteral("(unbalanced"),
            QStringLiteral("OR OR OR"),
        };
        for (const QString &query : hostile) {
            // Must never fail or crash; the result set may be empty.
            const QVector<LiteratureSearchHit> hits = store.search(query);
            QVERIFY2(store.lastErrorString().isEmpty(),
                     qPrintable(query + QStringLiteral(" -> ") + store.lastErrorString()));
            Q_UNUSED(hits)
        }

        // Punctuation must not just be swallowed: the term still has to match.
        // "10-20%" is cleaned to "10-20", which both backends find in the text.
        QCOMPARE(store.search(QStringLiteral("10-20%")).size(), 1);
        QCOMPARE(store.search(QStringLiteral("10-20")).size(), 1);
        // A quoted phrase of a real term still finds its item.
        QVERIFY(!store.search(QStringLiteral("\"accuracy\"")).isEmpty());
    }

    void toFtsQueryQuotesEveryTerm()
    {
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("foo bar")),
                 QStringLiteral("\"foo\" AND \"bar\""));
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("  foo   bar  ")),
                 QStringLiteral("\"foo\" AND \"bar\""));
        // Double quotes are FTS5 syntax, so they are stripped rather than
        // escaped: a pasted "attention" searches for attention.
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("\"attention\"")),
                 QStringLiteral("\"attention\""));
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("say \"hi\"")),
                 QStringLiteral("\"say\" AND \"hi\""));
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("")), QString());
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("   ")), QString());
        // Operator-like input is neutralised by the quoting.
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("a* OR b")),
                 QStringLiteral("\"a\" AND \"OR\" AND \"b\""));
        // Punctuation at the edges is dropped, interior punctuation is kept
        // (and quoted, so it stays literal).
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("10-20%")),
                 QStringLiteral("\"10-20\""));
        QCOMPARE(LiteratureStore::toFtsQuery(QStringLiteral("(unbalanced")),
                 QStringLiteral("\"unbalanced\""));
    }

    void searchTermsNormaliseInput()
    {
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("foo bar")),
                 QStringList({QStringLiteral("foo"), QStringLiteral("bar")}));
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("  \"attention\",  ")),
                 QStringList({QStringLiteral("attention")}));
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("3:1")),
                 QStringList({QStringLiteral("3:1")}));
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("   ")), QStringList());
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("\"\"")), QStringList());
        QCOMPARE(LiteratureStore::searchTerms(QStringLiteral("***")), QStringList());
    }

    void reingestKeepsFtsIndexConsistent()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-fts"), QStringLiteral("FTS"));
        QVector<LiteratureItem> items = makeItems();
        items[1].text = QStringLiteral("obsolete phrasing about quaternions");
        QVERIFY(store.storeDocument(doc, items, QJsonObject()));
        QCOMPARE(store.search(QStringLiteral("quaternions")).size(), 1);

        // Replace the items: the old text must disappear from the index, not
        // linger as a stale FTS row pointing at a deleted item.
        QVector<LiteratureItem> replacement = makeItems();
        replacement[1].text = QStringLiteral("fresh phrasing about octonions");
        QVERIFY(store.storeDocument(doc, replacement, QJsonObject()));

        QVERIFY2(store.search(QStringLiteral("quaternions")).isEmpty(),
                 "stale FTS rows survived re-ingestion");
        QCOMPARE(store.search(QStringLiteral("octonions")).size(), 1);
        QCOMPARE(store.items(doc.id).size(), 4);
    }

    void reopeningFileKeepsData()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        qint64 docId = 0;
        {
            LiteratureStore store;
            QVERIFY(store.open(path));
            LiteratureDocument doc = makeDocument(QStringLiteral("hash-persist"),
                                                  QStringLiteral("Persisted"));
            QVector<LiteratureItem> items = makeItems();
            QVERIFY(store.storeDocument(doc, items, QJsonObject()));
            docId = doc.id;
        }

        LiteratureStore reopened;
        QVERIFY(reopened.open(path));
        QCOMPARE(reopened.documentCount(), 1);
        const auto loaded = reopened.document(docId);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->title, QStringLiteral("Persisted"));
        QCOMPARE(reopened.items(docId).size(), 4);
        QCOMPARE(reopened.search(QStringLiteral("attention")).size(), 1);
    }

    void twoStoresOnSameFileCoexist()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("literature.db"));

        // Both stores use the same file but own separate connections, so
        // closing one must not invalidate the other.
        LiteratureStore writer;
        LiteratureStore reader;
        QVERIFY(writer.open(path));
        QVERIFY(reader.open(path));

        LiteratureDocument doc = makeDocument(QStringLiteral("hash-two"), QStringLiteral("Shared"));
        QVector<LiteratureItem> items = makeItems();
        QVERIFY(writer.storeDocument(doc, items, QJsonObject()));

        QCOMPARE(reader.documentCount(), 1);

        writer.close();
        QVERIFY(reader.isOpen());
        QCOMPARE(reader.documentCount(), 1);
        QVERIFY(reader.document(doc.id).has_value());
    }

    void operationsWithoutOpenFailGracefully()
    {
        LiteratureStore store;
        QVERIFY(!store.isOpen());
        QCOMPARE(store.schemaVersion(), -1);
        QCOMPARE(store.documentCount(), 0);
        QVERIFY(!store.document(1).has_value());
        QVERIFY(!store.documentByHash(QStringLiteral("x")).has_value());
        QVERIFY(store.documents().isEmpty());
        QVERIFY(store.items(1).isEmpty());
        QVERIFY(!store.item(1).has_value());
        QVERIFY(store.rawJson(1).isEmpty());
        QVERIFY(store.search(QStringLiteral("anything")).isEmpty());
        QVERIFY(!store.removeDocument(1));
        QVERIFY(!store.migrate());

        QVector<LiteratureItem> items = makeItems();
        LiteratureDocument doc = makeDocument(QStringLiteral("hash"), QStringLiteral("Title"));
        QVERIFY(!store.storeDocument(doc, items, QJsonObject()));
        QCOMPARE(doc.id, qint64(0));
    }

    void closeIsIdempotent()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        store.close();
        QVERIFY(!store.isOpen());
        store.close(); // must not warn or crash
        QVERIFY(!store.isOpen());
        // The store can be reopened after closing.
        QVERIFY(store.open(QStringLiteral(":memory:")));
        QVERIFY(store.isOpen());
    }
};

QTEST_MAIN(TestLiteratureStore)
#include "test_literaturestore.moc"
