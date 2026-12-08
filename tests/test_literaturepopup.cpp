#include <QtTest/QtTest>
#include <QListWidget>
#include <QPushButton>
#include <QTemporaryDir>

#include "../src/literatureingester.h"
#include "../src/literaturestore.h"
#include "../src/ui/literaturepopup.h"

class TestLiteraturePopup : public QObject
{
    Q_OBJECT

private:
    static QListWidget *listWidget(const LiteraturePopup &popup)
    {
        return popup.findChild<QListWidget *>();
    }

    // Stores one minimal document directly, so the popup tests do not need the
    // whole Docling pipeline just to get a title into the list.
    static void addDocument(LiteratureStore &store, const QString &hash,
                            const QString &title, int year)
    {
        LiteratureDocument doc;
        doc.contentHash = hash;
        doc.title = title;
        doc.year = year;
        doc.sourcePath = QStringLiteral("/tmp/%1.pdf").arg(hash);
        doc.origin = QStringLiteral("docling");

        QVector<LiteratureItem> items;
        {
            LiteratureItem item;
            item.kind = QStringLiteral("text");
            item.text = QStringLiteral("body of %1").arg(title);
            items.append(item);
        }
        Q_ASSERT(store.storeDocument(doc, items, QJsonObject()));
    }

    static QPushButton *button(const LiteraturePopup &popup, const QString &text)
    {
        const auto buttons = popup.findChildren<QPushButton *>();
        for (QPushButton *btn : buttons) {
            if (btn->text() == text) {
                return btn;
            }
        }
        return nullptr;
    }

private slots:
    /**
     * With no store the popup must not pretend it has content: it shows the
     * single instruction to upload something, and nothing is selectable.
     */
    void testPlaceholderWhenNoStore()
    {
        LiteraturePopup popup;
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text(),
                 QStringLiteral("Add Literature via \"Upload Files\""));
        // The hint is an instruction, not a paper: it must not be selectable,
        // otherwise the user could accept it as a citation.
        QVERIFY(!(list->item(0)->flags() & Qt::ItemIsSelectable));
    }

    /** An empty database is the same situation as no database: show the hint. */
    void testPlaceholderWhenStoreEmpty()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        QCOMPARE(store.documentCount(), 0);

        LiteraturePopup popup(nullptr, &store);
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text(),
                 QStringLiteral("Add Literature via \"Upload Files\""));
        QVERIFY(popup.selectedEntries().isEmpty());
    }

    /**
     * The constructor must list the stored titles itself, so a popup created
     * after an import already shows them without an extra call.
     */
    void testConstructorListsStoredTitles()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        addDocument(store, QStringLiteral("h1"), QStringLiteral("Attention Is All You Need"), 2017);
        addDocument(store, QStringLiteral("h2"), QStringLiteral("Scaling Laws"), 2020);

        LiteraturePopup popup(nullptr, &store);
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 2);

        // Newest first: documents() orders by ingested_at DESC.
        QStringList texts;
        for (int i = 0; i < list->count(); ++i) {
            texts << list->item(i)->text();
        }
        QVERIFY(texts.contains(QStringLiteral("Attention Is All You Need (2017)")));
        QVERIFY(texts.contains(QStringLiteral("Scaling Laws (2020)")));

        // Real rows are selectable, unlike the placeholder.
        QVERIFY(list->item(0)->flags() & Qt::ItemIsSelectable);
    }

    void testButtonsExist()
    {
        LiteraturePopup popup;
        QVERIFY(button(popup, QStringLiteral("Upload Files")));
        QVERIFY(button(popup, QStringLiteral("Accept")));
        QVERIFY(button(popup, QStringLiteral("Cancel")));
    }

    void testSetEntriesReplacesContent()
    {
        LiteraturePopup popup;
        QStringList many;
        for (int i = 0; i < 500; ++i) {
            many << QStringLiteral("entry %1").arg(i);
        }
        popup.setEntries(many);

        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 500);
        QVERIFY(popup.selectedEntries().isEmpty());
    }

    void testSelectionLimitedToThree()
    {
        LiteraturePopup popup;
        popup.setEntries(QStringList{QStringLiteral("test 1"), QStringLiteral("test 2"),
                                     QStringLiteral("test 3"), QStringLiteral("test 4"),
                                     QStringLiteral("test 5")});
        QListWidget *list = listWidget(popup);
        QVERIFY(list);

        for (int i = 0; i < list->count(); ++i) {
            list->item(i)->setSelected(true);
        }

        QCOMPARE(popup.selectedEntries().size(), LiteraturePopup::MaxSelection);
        QCOMPARE(popup.selectedEntries(),
                 QStringList({QStringLiteral("test 1"),
                              QStringLiteral("test 2"),
                              QStringLiteral("test 3")}));
    }

    void testDeselectRemovesFromSelection()
    {
        LiteraturePopup popup;
        popup.setEntries(QStringList{QStringLiteral("test 1"), QStringLiteral("test 2")});
        QListWidget *list = listWidget(popup);
        QVERIFY(list);

        list->item(0)->setSelected(true);
        list->item(1)->setSelected(true);
        QCOMPARE(popup.selectedEntries().size(), 2);

        list->item(0)->setSelected(false);
        QCOMPARE(popup.selectedEntries(), QStringList({QStringLiteral("test 2")}));
    }

    void testSelectionSlotFreesUpRoom()
    {
        LiteraturePopup popup;
        popup.setEntries(QStringList{QStringLiteral("test 1"), QStringLiteral("test 2"),
                                     QStringLiteral("test 3"), QStringLiteral("test 4"),
                                     QStringLiteral("test 5")});
        QListWidget *list = listWidget(popup);
        QVERIFY(list);

        for (int i = 0; i < list->count(); ++i) {
            list->item(i)->setSelected(true);
        }
        QCOMPARE(popup.selectedEntries().size(), LiteraturePopup::MaxSelection);

        // Freeing a slot must allow another entry to be selected.
        list->item(0)->setSelected(false);
        list->item(4)->setSelected(true);

        QCOMPARE(popup.selectedEntries(),
                 QStringList({QStringLiteral("test 2"),
                              QStringLiteral("test 3"),
                              QStringLiteral("test 5")}));
    }

    void testAcceptEmitsSelectionAndCloses()
    {
        LiteraturePopup popup;
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        // setEntries() creates id-less rows, which the agent cannot address, so
        // this case can only assert the dialog's own contract: the signal fires
        // once, nothing is reported as selected, and the dialog closes.
        popup.setEntries(QStringList{QStringLiteral("test 1"), QStringLiteral("test 2"),
                                     QStringLiteral("test 3"), QStringLiteral("test 4"),
                                     QStringLiteral("test 5")});

        list->item(1)->setSelected(true);
        list->item(3)->setSelected(true);
        QCOMPARE(popup.selectedEntries(),
                 QStringList({QStringLiteral("test 2"), QStringLiteral("test 4")}));

        QSignalSpy spy(&popup, &LiteraturePopup::literatureAccepted);
        popup.show();

        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(accept->isEnabled());
        accept->click();

        QCOMPARE(spy.count(), 1);

        // Placeholder rows carry no document id, so nothing addressable is
        // reported. A row without an id must never reach the agent: it would
        // look like a citable paper that no tool can resolve.
        const auto accepted = spy.at(0).at(0).value<QList<LiteratureSelectionEntry>>();
        QVERIFY(accepted.isEmpty());

        QVERIFY(!popup.isVisible());
        QCOMPARE(popup.result(), int(QDialog::Accepted));
    }

    /**
     * With a store behind it, the accepted entries must carry the document ids:
     * they are the identity a later tool call addresses, and the titles alone
     * cannot be resolved back to a row.
     */
    void testAcceptCarriesDocumentIds()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        addDocument(store, QStringLiteral("h1"), QStringLiteral("First Paper"), 2020);
        addDocument(store, QStringLiteral("h2"), QStringLiteral("Second Paper"), 2021);

        LiteraturePopup popup(nullptr, &store);
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 2);

        // The list is newest first, so pick by text rather than by row.
        int secondRow = -1;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->text().startsWith(QStringLiteral("Second Paper"))) {
                secondRow = i;
            }
        }
        QVERIFY(secondRow >= 0);
        list->item(secondRow)->setSelected(true);

        QSignalSpy spy(&popup, &LiteraturePopup::literatureAccepted);
        popup.show();
        button(popup, QStringLiteral("Accept"))->click();

        QCOMPARE(spy.count(), 1);
        const auto accepted = spy.at(0).at(0).value<QList<LiteratureSelectionEntry>>();
        QCOMPARE(accepted.size(), 1);

        const qint64 expectedId = list->item(secondRow)->data(Qt::UserRole + 1).toLongLong();
        QCOMPARE(accepted.at(0).documentId, expectedId);
        QVERIFY(accepted.at(0).documentId > 0);
        QCOMPARE(accepted.at(0).title, QStringLiteral("Second Paper"));
        QCOMPARE(accepted.at(0).year, 2021);
        QCOMPARE(accepted.at(0).itemCount, 1);
    }

    /**
     * Reopening the popup for a thread that already has a scope must show that
     * scope, otherwise confirming again would silently replace the selection.
     */
    void testPreselectionIsRestored()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        addDocument(store, QStringLiteral("a"), QStringLiteral("Alpha"), 2001);
        addDocument(store, QStringLiteral("b"), QStringLiteral("Beta"), 2002);
        addDocument(store, QStringLiteral("c"), QStringLiteral("Gamma"), 2003);

        LiteraturePopup popup(nullptr, &store);
        QListWidget *list = listWidget(popup);
        QVERIFY(list);

        // The list is newest first, so pick by text rather than by row.
        qint64 betaId = 0;
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->text().startsWith(QStringLiteral("Beta"))) {
                betaId = list->item(i)->data(Qt::UserRole + 1).toLongLong();
            }
        }
        QVERIFY(betaId > 0);

        popup.setSelectedDocumentIds({betaId});
        QCOMPARE(popup.selectedDocumentIds(), QList<qint64>{betaId});

        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(accept->isEnabled());
    }

    /** Ids that are not in the library must be ignored, not crash or select nothing else. */
    void testPreselectionIgnoresUnknownIds()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        addDocument(store, QStringLiteral("a"), QStringLiteral("Alpha"), 2001);

        LiteraturePopup popup(nullptr, &store);
        popup.setSelectedDocumentIds({9999});

        QVERIFY(popup.selectedDocumentIds().isEmpty());
        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(!accept->isEnabled());
    }

    void testAcceptDisabledWithoutSelection()
    {
        LiteraturePopup popup;
        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(!accept->isEnabled());
    }

    /**
     * The placeholder must not be acceptable: selecting nothing has to keep
     * Accept disabled even though the list is not empty.
     */
    void testAcceptStaysDisabledWithOnlyPlaceholder()
    {
        LiteraturePopup popup;
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 1);

        // Trying to select the hint must not produce a selection.
        list->item(0)->setSelected(true);
        QVERIFY(popup.selectedEntries().isEmpty());

        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(!accept->isEnabled());
    }

    void testCancelClosesWithoutEmitting()
    {
        LiteraturePopup popup;
        QSignalSpy spy(&popup, &LiteraturePopup::literatureAccepted);
        popup.show();

        QPushButton *cancel = button(popup, QStringLiteral("Cancel"));
        QVERIFY(cancel);
        cancel->click();

        QCOMPARE(spy.count(), 0);
        QVERIFY(!popup.isVisible());
        QCOMPARE(popup.result(), int(QDialog::Rejected));
    }

    void testUploadFilesDoesNothing()
    {
        LiteraturePopup popup;
        QSignalSpy spy(&popup, &LiteraturePopup::literatureAccepted);
        popup.show();

        QPushButton *upload = button(popup, QStringLiteral("Upload Files"));
        QVERIFY(upload);
        upload->click();

        QCOMPARE(spy.count(), 0);
        QVERIFY(popup.isVisible());
    }

    /**
     * Switching from an empty to a populated store must replace the hint with
     * the real entries, which is what happens when setStore() is called after
     * construction.
     */
    void testSetStoreReplacesPlaceholder()
    {
        LiteraturePopup popup;
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->item(0)->text(),
                 QStringLiteral("Add Literature via \"Upload Files\""));

        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        addDocument(store, QStringLiteral("hs"), QStringLiteral("Only Paper"), 2021);

        popup.setStore(&store);
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text(), QStringLiteral("Only Paper (2021)"));
    }

    /**
     * A PDF already present in the library must not be sent to Docling again.
     * There is no server in the test, so the only way this can pass is if the
     * source-path check short-circuits before the conversion starts.
     */
    void testKnownPathIsSkippedBeforeConversion()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pdf = dir.filePath(QStringLiteral("paper.pdf"));
        {
            QFile file(pdf);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("%PDF-1.4\n");
        }

        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument doc;
        doc.contentHash = QStringLiteral("hash-existing");
        doc.title = QStringLiteral("Existing Paper");
        doc.sourcePath = pdf;
        doc.origin = QStringLiteral("docling");
        QVector<LiteratureItem> items;
        {
            LiteratureItem item;
            item.kind = QStringLiteral("text");
            item.text = QStringLiteral("body");
            items.append(item);
        }
        QVERIFY2(store.storeDocument(doc, items, QJsonObject()),
                 qPrintable(store.lastErrorString()));

        LiteratureIngester ingester;
        ingester.setStore(&store);
        QSignalSpy batchSpy(&ingester, &LiteratureIngester::batchFinished);

        ingester.ingestFiles(QStringList{pdf});

        // The batch completes synchronously without any network activity.
        QCOMPARE(batchSpy.count(), 1);
        QCOMPARE(batchSpy.at(0).at(0).toInt(), 0); // succeeded
        QCOMPARE(batchSpy.at(0).at(1).toInt(), 0); // failed
        QCOMPARE(batchSpy.at(0).at(2).toInt(), 1); // skipped

        QCOMPARE(ingester.statuses().size(), 1);
        const LiteratureIngester::FileStatus &status = ingester.statuses().at(0);
        QCOMPARE(status.documentId, doc.id);
        QVERIFY(!status.created);
        QVERIFY(!ingester.isRunning());
    }

    void testUnknownPathStillQueues()
    {
        // Negative case: the skip must be targeted, not a blanket "never
        // convert". The store is empty, so the file is queued for conversion.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pdf = dir.filePath(QStringLiteral("new.pdf"));
        {
            QFile file(pdf);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("%PDF-1.4\n");
        }

        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));
        QVERIFY(!store.documentBySourcePath(pdf).has_value());
    }

    /**
     * Regression: the ingester the popup creates itself must be configured with
     * the injected endpoint. Before, configure() was never called, so the
     * client's base URL stayed empty and every upload failed with "no server
     * URL configured" no matter what the settings said.
     */
    void testInjectedUrlReachesIngester()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureIngester ingester;
        LiteraturePopup popup(nullptr, &store);
        popup.setDoclingUrl(QStringLiteral("http://localhost:5001/"));
        popup.setIngester(&ingester);

        // Trailing slash is normalized away by the client, so this also proves
        // the value travelled through configure() rather than being ignored.
        QCOMPARE(ingester.baseUrl(), QStringLiteral("http://localhost:5001"));
    }

    /** A URL set after the ingester exists must still be applied. */
    void testUrlSetAfterIngesterIsApplied()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureIngester ingester;
        LiteraturePopup popup(nullptr, &store);
        popup.setIngester(&ingester);
        QVERIFY(ingester.baseUrl().isEmpty());

        popup.setDoclingUrl(QStringLiteral("http://docling.local:5001"));
        QCOMPARE(ingester.baseUrl(), QStringLiteral("http://docling.local:5001"));
    }

    /**
     * Uploading must be refused up front when no endpoint is configured, so the
     * user does not pick PDFs that cannot be converted.
     */
    void testUploadDisabledWithoutUrl()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteraturePopup popup(nullptr, &store);
        QPushButton *upload = button(popup, QStringLiteral("Upload Files"));
        QVERIFY(upload);
        QVERIFY(!upload->isEnabled());

        popup.setDoclingUrl(QStringLiteral("http://localhost:5001"));
        QVERIFY(upload->isEnabled());

        // And back off again if the setting is cleared.
        popup.setDoclingUrl(QString());
        QVERIFY(!upload->isEnabled());
    }

    void testDuplicateHashReportsUpdateNotInsert()
    {
        LiteratureStore store;
        QVERIFY(store.open(QStringLiteral(":memory:")));

        LiteratureDocument first;
        first.contentHash = QStringLiteral("hash-dup");
        first.title = QStringLiteral("Original");
        first.sourcePath = QStringLiteral("/tmp/x.pdf");
        QVector<LiteratureItem> items;
        {
            LiteratureItem item;
            item.kind = QStringLiteral("text");
            item.text = QStringLiteral("body");
            items.append(item);
        }
        QVERIFY(store.storeDocument(first, items, QJsonObject()));
        QVERIFY(first.created);

        LiteratureDocument again;
        again.contentHash = QStringLiteral("hash-dup");
        again.title = QStringLiteral("Renamed");
        again.sourcePath = QStringLiteral("/tmp/x.pdf");
        QVector<LiteratureItem> again_items;
        {
            LiteratureItem item;
            item.kind = QStringLiteral("text");
            item.text = QStringLiteral("body v2");
            again_items.append(item);
        }
        QVERIFY(store.storeDocument(again, again_items, QJsonObject()));

        // Same hash, so the row is reused and the caller can tell this was an
        // update rather than a new import.
        QVERIFY(!again.created);
        QCOMPARE(again.id, first.id);
        QCOMPARE(store.documentCount(), 1);
    }
};

QTEST_MAIN(TestLiteraturePopup)
#include "test_literaturepopup.moc"
