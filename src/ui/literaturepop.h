#ifndef LITERATUREPOP_H
#define LITERATUREPOP_H

#include <QDialog>
#include <QStringList>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;

/**
 * Popup that lets the user pick literature entries.
 *
 * The entry list is a placeholder for now (fixed "test" lines) but is
 * designed to hold many more entries later on, hence the scrolling list
 * view. The user may select up to MaxSelection entries; the selection is
 * reported through entriesAccepted() when the Accept button is clicked.
 */
class LiteraturePopup : public QDialog
{
    Q_OBJECT

public:
    explicit LiteraturePopup(QWidget *parent = nullptr);
    ~LiteraturePopup() override;

    // Maximum number of entries the user is allowed to select.
    static constexpr int MaxSelection = 3;

    // Replaces the content of the entry list.
    void setEntries(const QStringList &entries);

    // Entries currently selected, in the order the user selected them.
    QStringList selectedEntries() const;

signals:
    // Emitted right before the popup closes via the Accept button.
    void entriesAccepted(const QStringList &entries);

private slots:
    void onSelectionChanged();
    void onUploadFilesClicked();
    void onAcceptClicked();
    void onCancelClicked();

private:
    void setupUi();
    void updateSelectionState();

    QListWidget *m_listWidget = nullptr;
    QLabel *m_hintLabel = nullptr;
    QPushButton *m_uploadButton = nullptr;
    QPushButton *m_acceptButton = nullptr;
    QPushButton *m_cancelButton = nullptr;

    // Selected items in selection order. Used to enforce MaxSelection and
    // to report the selection in a stable order.
    QList<QListWidgetItem *> m_selectionOrder;
};

#endif // LITERATUREPOP_H
