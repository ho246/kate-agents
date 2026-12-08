#ifndef LITERATUREPOP_H
#define LITERATUREPOP_H

#include <QDialog>
#include <QString>
#include <QStringList>

#include "literatureselection.h"

#include <memory>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QVBoxLayout;
class LiteratureIngester;
class LiteratureStore;

/**
 * Popup that lets the user pick literature entries and ingest new papers.
 *
 * Two responsibilities, deliberately kept in one dialog because they share the
 * list of documents:
 *
 * - Picking: the user selects up to MaxSelection entries; the selection is
 *   reported through entriesAccepted() when Accept is clicked.
 * - Ingesting: "Upload Files" opens a PDF file dialog and hands the selection
 *   to LiteratureIngester, which converts the papers through Docling and stores
 *   them in the literature database. Progress is shown per file in a second
 *   list, so a slow conversion never blocks the UI.
 *
 * The store is injected by the owner (AgentPanel) rather than opened here, so
 * the popup does not decide where data lives and can be constructed in tests
 * without touching the user's real database.
 */
class LiteraturePopup : public QDialog
{
    Q_OBJECT

public:
    /**
     * @brief Builds the popup and fills the entry list from the store.
     *
     * @param parent Parent widget.
     * @param store Library the popup lists and ingests into. Not owned, may be
     *        null (e.g. in tests), in which case the list falls back to the
     *        "add literature" placeholder instead of querying anything.
     *
     * The titles of all stored papers are loaded here, so a popup created after
     * an import already shows them. When the library holds no papers (or no
     * store was injected) the list shows a hint pointing at "Upload Files"
     * rather than being empty.
     */
    explicit LiteraturePopup(QWidget *parent = nullptr, LiteratureStore *store = nullptr);
    ~LiteraturePopup() override;

    // Maximum number of entries the user is allowed to select.
    static constexpr int MaxSelection = 3;

    /**
     * @brief Injects the store used for listing and ingesting documents.
     *
     * The popup does not take ownership. When no store is set (or it is not
     * open), the database-backed parts are disabled and the list shows the
     * "add literature" placeholder, which keeps the popup usable in isolation.
     */
    void setStore(LiteratureStore *store);
    LiteratureStore *store() const { return m_store; }

    /**
     * @brief Injects the Docling endpoint used for ingestion.
     *
     * Set by the owner from ConfigManager rather than read here, for the same
     * reason as the store: the popup must not go looking for the user's
     * settings on its own. Without a URL ingestion cannot work at all, so
     * "Upload Files" stays disabled instead of failing per file after the user
     * has already picked PDFs.
     */
    void setDoclingUrl(const QString &url);
    QString doclingUrl() const { return m_doclingUrl; }

    /**
     * @brief Injects the ingester. If not set, the popup creates its own.
     */
    void setIngester(LiteratureIngester *ingester);

    /**
     * @brief Replaces the content of the entry list with the given strings.
     *
     * Kept for callers and tests that do not use the database.
     */
    void setEntries(const QStringList &entries);

    /**
     * @brief Loads the document titles from the store into the entry list.
     *
     * Entries are formatted "Title (year)" and carry the document id as item
     * data, so selectedEntries() can be matched back to stored papers. When the
     * store holds no papers the list shows a single non-selectable hint telling
     * the user to add literature via "Upload Files".
     */
    void reloadFromStore();

    // Entries currently selected, in the order the user selected them.
    QStringList selectedEntries() const;

    /**
     * @brief Document ids of the selected entries, in selection order.
     *
     * Placeholder entries contribute nothing.
     */
    QList<qint64> selectedDocumentIds() const;

    /**
     * @brief The selection as scope entries, ready to be handed to the agent.
     *
     * Titles, years and counts are filled from the store when it is available,
     * so the caller gets a self-contained record it can show in the UI and
     * persist without going back to the database.
     */
    QList<LiteratureSelectionEntry> selectedLiteratureEntries() const;

    /**
     * @brief Re-selects papers the owner already had selected.
     *
     * Called by the owner when the popup is opened for a conversation that
     * already has a scope, so reopening it shows the current selection instead
     * of an empty list. Ids that are not in the library are ignored.
     */
    void setSelectedDocumentIds(const QList<qint64> &documentIds);

signals:
    /**
     * @brief Emitted right before the popup closes via the Accept button.
     *
     * Carries the selected papers including their document ids. The older
     * string-only signal was not enough to identify a paper: titles repeat and
     * the display text carries a "(year)" suffix, so parsing an id back out of
     * it was never reliable.
     */
    void literatureAccepted(const QList<LiteratureSelectionEntry> &entries);

private slots:
    void onSelectionChanged();
    void onUploadFilesClicked();
    void onAcceptClicked();
    void onCancelClicked();

    void onIngestStarted(int index);
    void onIngestProgress(int index, const QString &stage, int percent);
    void onIngestBatchFinished(int succeeded, int failed, int skipped);

private:
    void setupUi();
    void setupIngestUi(QVBoxLayout *mainLayout);
    void updateSelectionState();
    void updateUploadState();

    // Creates the ingester lazily, so tests that never ingest do not need one.
    LiteratureIngester *ensureIngester();
    bool storeAvailable() const;
    // Uploading needs both a database to write to and a server to talk to.
    bool ingestAvailable() const;

    // Shows the single "add Literature via Upload Files" hint. Used when the
    // library is empty or no store is available, so the user sees why the list
    // is blank and what to do about it.
    void showEmptyPlaceholder();

    QListWidget *m_listWidget = nullptr;
    QLabel *m_hintLabel = nullptr;
    QPushButton *m_uploadButton = nullptr;
    QPushButton *m_acceptButton = nullptr;
    QPushButton *m_cancelButton = nullptr;

    // Ingestion widgets.
    QListWidget *m_ingestList = nullptr;
    QLabel *m_ingestLabel = nullptr;
    QProgressBar *m_progressBar = nullptr;
    QPushButton *m_cancelIngestButton = nullptr;
    LiteratureIngester *m_ingester = nullptr;
    bool m_ownsIngester = false;

    LiteratureStore *m_store = nullptr;
    // Docling endpoint for the ingestion pipeline, e.g. "http://localhost:5001".
    QString m_doclingUrl;

    // Selected items in selection order. Used to enforce MaxSelection and
    // to report the selection in a stable order.
    QList<QListWidgetItem *> m_selectionOrder;
};

#endif // LITERATUREPOP_H
