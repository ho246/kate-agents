#include <QtTest/QtTest>
#include <QListWidget>
#include <QPushButton>

#include "../src/ui/literaturepop.h"

class TestLiteraturePopup : public QObject
{
    Q_OBJECT

private:
    static QListWidget *listWidget(const LiteraturePopup &popup)
    {
        return popup.findChild<QListWidget *>();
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
    void testDefaultEntries()
    {
        LiteraturePopup popup;
        QListWidget *list = listWidget(popup);
        QVERIFY(list);
        QCOMPARE(list->count(), 5);
        QCOMPARE(list->item(0)->text(), QStringLiteral("test 1"));
        QCOMPARE(list->item(4)->text(), QStringLiteral("test 5"));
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

        list->item(1)->setSelected(true);
        list->item(3)->setSelected(true);

        QSignalSpy spy(&popup, &LiteraturePopup::entriesAccepted);
        popup.show();

        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(accept->isEnabled());
        accept->click();

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toStringList(),
                 QStringList({QStringLiteral("test 2"), QStringLiteral("test 4")}));
        QVERIFY(!popup.isVisible());
        QCOMPARE(popup.result(), int(QDialog::Accepted));
    }

    void testAcceptDisabledWithoutSelection()
    {
        LiteraturePopup popup;
        QPushButton *accept = button(popup, QStringLiteral("Accept"));
        QVERIFY(accept);
        QVERIFY(!accept->isEnabled());
    }

    void testCancelClosesWithoutEmitting()
    {
        LiteraturePopup popup;
        QSignalSpy spy(&popup, &LiteraturePopup::entriesAccepted);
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
        QSignalSpy spy(&popup, &LiteraturePopup::entriesAccepted);
        popup.show();

        QPushButton *upload = button(popup, QStringLiteral("Upload Files"));
        QVERIFY(upload);
        upload->click();

        QCOMPARE(spy.count(), 0);
        QVERIFY(popup.isVisible());
    }
};

QTEST_MAIN(TestLiteraturePopup)
#include "test_literaturepopup.moc"
