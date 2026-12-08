#include "literaturepopup.h"
#include "literatureingester.h"
#include "literaturestore.h"

#include <KLocalizedString>

#include <QHash>

#include <QAbstractItemView>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace {

// Item data role storing the literature document id, so a selection can be
// mapped back to a stored paper without parsing the display text.
constexpr int DocumentIdRole = Qt::UserRole + 1;

QString displayTextForDocument(const LiteratureDocument &doc)
{
    if (doc.year > 0) {
        return QStringLiteral("%1 (%2)").arg(doc.title, QString::number(doc.year));
    }
    return doc.title;
}

} // namespace

LiteraturePopup::LiteraturePopup(QWidget *parent, LiteratureStore *store)
    : QDialog(parent)
    , m_store(store)
{
    // QSignalSpy and queued connections need the type registered; the selection
    // entry is a plain struct, so Qt cannot infer this on its own.
    qRegisterMetaType<QList<LiteratureSelectionEntry>>("QList<LiteratureSelectionEntry>");

    setupUi();

    // Fill the list from the library. setStore() also handles the status of the
    // upload button, so a caller that only passes a store in the constructor
    // gets the same state as one that calls setStore() afterwards.
    if (storeAvailable()) {
        reloadFromStore();
        updateUploadState();
    } else {
        // No database reachable: keep the popup usable for picking nothing and
        // tell the user how to get content in.
        showEmptyPlaceholder();
    }
}

LiteraturePopup::~LiteraturePopup()
{
    if (m_ownsIngester) {
        delete m_ingester;
    }
}

void LiteraturePopup::setupUi()
{
    setWindowTitle(i18n("Literature"));
    setModal(true);
    resize(420, 380);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(8);

    m_listWidget = new QListWidget(this);
    // MultiSelection makes a plain click toggle an entry, which is the most
    // convenient behaviour for picking a handful of lines.
    m_listWidget->setSelectionMode(QAbstractItemView::MultiSelection);
    m_listWidget->setUniformItemSizes(true);
    m_listWidget->setAlternatingRowColors(true);
    m_listWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    mainLayout->addWidget(m_listWidget, 1);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setWordWrap(true);
    mainLayout->addWidget(m_hintLabel);

    setupIngestUi(mainLayout);

    auto *buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(8);

    m_uploadButton = new QPushButton(i18n("Upload Files"), this);
    m_acceptButton = new QPushButton(i18n("Accept"), this);
    m_cancelButton = new QPushButton(i18n("Cancel"), this);

    m_acceptButton->setDefault(true);

    buttonLayout->addWidget(m_uploadButton);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(m_acceptButton);
    buttonLayout->addWidget(m_cancelButton);

    mainLayout->addLayout(buttonLayout);

    connect(m_listWidget, &QListWidget::itemSelectionChanged,
            this, &LiteraturePopup::onSelectionChanged);
    connect(m_uploadButton, &QPushButton::clicked,
            this, &LiteraturePopup::onUploadFilesClicked);
    connect(m_acceptButton, &QPushButton::clicked,
            this, &LiteraturePopup::onAcceptClicked);
    connect(m_cancelButton, &QPushButton::clicked,
            this, &LiteraturePopup::onCancelClicked);

    updateSelectionState();
    updateUploadState();
}

void LiteraturePopup::setupIngestUi(QVBoxLayout *mainLayout)
{
    // Hidden until the first upload, so the dialog stays compact for the
    // common case of just picking a paper.
    m_ingestLabel = new QLabel(i18n("Importing papers"), this);
    m_ingestLabel->setVisible(false);
    mainLayout->addWidget(m_ingestLabel);

    m_ingestList = new QListWidget(this);
    m_ingestList->setUniformItemSizes(true);
    m_ingestList->setAlternatingRowColors(true);
    m_ingestList->setMaximumHeight(120);
    // Progress rows are read-only; keep the list from taking focus.
    m_ingestList->setFocusPolicy(Qt::NoFocus);
    m_ingestList->setSelectionMode(QAbstractItemView::NoSelection);
    m_ingestList->setVisible(false);
    mainLayout->addWidget(m_ingestList);

    auto *progressLayout = new QHBoxLayout();
    progressLayout->setContentsMargins(0, 0, 0, 0);
    progressLayout->setSpacing(8);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setTextVisible(true);
    m_progressBar->setVisible(false);
    progressLayout->addWidget(m_progressBar, 1);

    m_cancelIngestButton = new QPushButton(i18n("Stop"), this);
    m_cancelIngestButton->setVisible(false);
    progressLayout->addWidget(m_cancelIngestButton);

    mainLayout->addLayout(progressLayout);

    connect(m_cancelIngestButton, &QPushButton::clicked, this, [this]() {
        if (m_ingester) {
            m_ingester->cancel();
        }
    });
}

void LiteraturePopup::setStore(LiteratureStore *store)
{
    m_store = store;
    if (m_ingester) {
        m_ingester->setStore(m_store);
    }
    updateUploadState();
    if (storeAvailable()) {
        reloadFromStore();
    } else {
        showEmptyPlaceholder();
    }
}

void LiteraturePopup::setDoclingUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    if (m_doclingUrl == trimmed) {
        return;
    }
    m_doclingUrl = trimmed;

    // An already-created ingester keeps its client, so the endpoint has to be
    // pushed again: the user may well fix the URL while the popup is open.
    if (m_ingester) {
        m_ingester->configure(m_doclingUrl, /*formulaEnrichment=*/true);
    }
    updateUploadState();
}

void LiteraturePopup::setIngester(LiteratureIngester *ingester)
{
    if (m_ownsIngester) {
        delete m_ingester;
        m_ownsIngester = false;
    }
    m_ingester = ingester;
    // An injected ingester is configured the same way as our own, so callers do
    // not have to know about the two-step (store + endpoint) setup.
    if (m_ingester) {
        if (m_store) {
            m_ingester->setStore(m_store);
        }
        m_ingester->configure(m_doclingUrl, /*formulaEnrichment=*/true);
    }
    updateUploadState();
}

LiteratureIngester *LiteraturePopup::ensureIngester()
{
    if (m_ingester) {
        return m_ingester;
    }

    // Lazily created so a popup used only for picking papers never starts a
    // network manager.
    m_ingester = new LiteratureIngester(this);
    m_ownsIngester = true;

    if (m_store) {
        m_ingester->setStore(m_store);
    }
    // Without this the client's base URL stays empty and every file fails with
    // "no server URL configured", even though one is set in the settings.
    m_ingester->configure(m_doclingUrl, /*formulaEnrichment=*/true);

    connect(m_ingester, &LiteratureIngester::fileStarted,
            this, &LiteraturePopup::onIngestStarted);
    connect(m_ingester, &LiteratureIngester::progressChanged,
            this, &LiteraturePopup::onIngestProgress);
    connect(m_ingester, &LiteratureIngester::batchFinished,
            this, &LiteraturePopup::onIngestBatchFinished);
    connect(m_ingester, &LiteratureIngester::fileStatusChanged, this,
            [this](int index, const LiteratureIngester::FileStatus &status) {
                if (index < 0 || index >= m_ingestList->count()) {
                    return;
                }
                QListWidgetItem *item = m_ingestList->item(index);
                if (!item) {
                    return;
                }
                item->setText(QStringLiteral("%1 — %2").arg(status.fileName, status.message));
                item->setToolTip(status.filePath);
            });
    connect(m_ingester, &LiteratureIngester::documentStored, this,
            [this](qint64, const QString &) { reloadFromStore(); });

    return m_ingester;
}

bool LiteraturePopup::storeAvailable() const
{
    return m_store && m_store->isOpen();
}

bool LiteraturePopup::ingestAvailable() const
{
    // A missing Docling URL disables uploading rather than letting the user
    // pick PDFs that cannot be converted.
    return storeAvailable() && !m_doclingUrl.isEmpty();
}

void LiteraturePopup::updateUploadState()
{
    if (!m_uploadButton) {
        return;
    }
    const bool running = m_ingester && m_ingester->isRunning();
    // Uploading needs an open store and a Docling endpoint; picking from the
    // list needs neither.
    m_uploadButton->setEnabled(ingestAvailable() && !running);

    QString tooltip;
    if (!storeAvailable()) {
        tooltip = i18n("The literature database is not available");
    } else if (m_doclingUrl.isEmpty()) {
        tooltip = i18n("No Docling server URL is configured. Set it in the Kate Agent settings.");
    } else {
        tooltip = i18n("Convert PDFs with Docling and add them to the library");
    }
    m_uploadButton->setToolTip(tooltip);

    if (m_cancelIngestButton) {
        m_cancelIngestButton->setVisible(running);
    }
}

void LiteraturePopup::setEntries(const QStringList &entries)
{
    m_listWidget->clear();
    m_selectionOrder.clear();

    for (const QString &entry : entries) {
        auto *item = new QListWidgetItem(entry, m_listWidget);
        item->setToolTip(entry);
    }

    updateSelectionState();
}

void LiteraturePopup::reloadFromStore()
{
    if (!storeAvailable()) {
        showEmptyPlaceholder();
        return;
    }

    // Preserve the current selection across reloads (an import triggers one).
    const QList<qint64> previousIds = selectedDocumentIds();

    const QVector<LiteratureDocument> documents = m_store->documents(0, true);
    if (documents.isEmpty()) {
        // An empty library is a normal state, not a failure: it is what a first
        // run looks like. Point at the way out instead of leaving the list blank.
        showEmptyPlaceholder();
        return;
    }

    m_listWidget->clear();
    m_selectionOrder.clear();

    {
        const QSignalBlocker blocker(m_listWidget);
        int reloaded = 0;
        for (const LiteratureDocument &doc : documents) {
            auto *item = new QListWidgetItem(displayTextForDocument(doc), m_listWidget);
            item->setData(DocumentIdRole, doc.id);

            QString tooltip = doc.title;
            if (!doc.authors.isEmpty()) {
                tooltip += QLatin1Char('\n') + doc.authors;
            }
            if (doc.year > 0) {
                tooltip += QStringLiteral("\n%1").arg(doc.year);
            }
            if (doc.itemCount > 0) {
                tooltip += i18n("\n%1 items", doc.itemCount);
            }
            item->setToolTip(tooltip);

            // Restore a selection that survived the reload, up to the limit.
            if (previousIds.contains(doc.id) && reloaded < MaxSelection) {
                item->setSelected(true);
                m_selectionOrder.append(item);
                ++reloaded;
            }
        }
    }

    updateSelectionState();
}

void LiteraturePopup::showEmptyPlaceholder()
{
    m_listWidget->clear();
    m_selectionOrder.clear();

    auto *item = new QListWidgetItem(i18n("Add Literature via \"Upload Files\""),
                                     m_listWidget);
    // Not selectable: it is an instruction, not a paper. Without this the user
    // could "select" the hint and hand it to the agent as a citation.
    item->setFlags(item->flags() & ~(Qt::ItemIsSelectable | Qt::ItemIsEnabled));
    item->setToolTip(i18n("The literature database is empty."));

    updateSelectionState();
}

QStringList LiteraturePopup::selectedEntries() const
{
    QStringList entries;
    entries.reserve(m_selectionOrder.size());
    for (const QListWidgetItem *item : m_selectionOrder) {
        if (item) {
            entries.append(item->text());
        }
    }
    return entries;
}

QList<qint64> LiteraturePopup::selectedDocumentIds() const
{
    QList<qint64> ids;
    for (const QListWidgetItem *item : m_selectionOrder) {
        if (!item) {
            continue;
        }
        const QVariant data = item->data(DocumentIdRole);
        if (data.isValid() && data.toLongLong() > 0) {
            ids.append(data.toLongLong());
        }
    }
    return ids;
}

QList<LiteratureSelectionEntry> LiteraturePopup::selectedLiteratureEntries() const
{
    QList<LiteratureSelectionEntry> entries;
    if (m_selectionOrder.isEmpty()) {
        return entries;
    }

    // One query for the whole library rather than one per selected row: the
    // list is bounded by MaxSelection, but the document lookup also fills in the
    // counts the agent's prompt shows, and those cost a join.
    QHash<qint64, LiteratureDocument> known;
    if (storeAvailable()) {
        const QVector<LiteratureDocument> documents = m_store->documents(0, true);
        for (const LiteratureDocument &doc : documents) {
            known.insert(doc.id, doc);
        }
    }

    for (const QListWidgetItem *item : m_selectionOrder) {
        if (!item) {
            continue;
        }
        const QVariant data = item->data(DocumentIdRole);
        if (!data.isValid() || data.toLongLong() <= 0) {
            continue;
        }

        LiteratureSelectionEntry entry;
        entry.documentId = data.toLongLong();

        const auto it = known.constFind(entry.documentId);
        if (it != known.constEnd()) {
            entry.title = it->title;
            entry.year = it->year;
            entry.itemCount = it->itemCount;
            entry.equationCount = m_store->equationCount(entry.documentId);
        } else {
            // No store (or the row vanished): fall back to the display text so
            // the caller still gets something nameable for the UI.
            entry.title = item->text();
        }

        entries.append(entry);
    }

    return entries;
}

void LiteraturePopup::setSelectedDocumentIds(const QList<qint64> &documentIds)
{
    const QSignalBlocker blocker(m_listWidget);
    m_selectionOrder.clear();

    for (int i = 0; i < m_listWidget->count(); ++i) {
        m_listWidget->item(i)->setSelected(false);
    }

    // Rebuild the order from the ids given, so the popup reports the selection
    // back in the order the owner had it.
    for (const qint64 id : documentIds) {
        if (m_selectionOrder.size() >= MaxSelection) {
            break;
        }
        for (int i = 0; i < m_listWidget->count(); ++i) {
            QListWidgetItem *item = m_listWidget->item(i);
            const QVariant data = item->data(DocumentIdRole);
            if (!data.isValid() || data.toLongLong() != id) {
                continue;
            }
            item->setSelected(true);
            m_selectionOrder.append(item);
            break;
        }
    }

    updateSelectionState();
}

void LiteraturePopup::onSelectionChanged()
{
    // Keep track of the selection order and enforce the maximum number of
    // selectable entries. Newly selected items are only kept while there is
    // room left; anything beyond the limit is deselected again.
    QList<QListWidgetItem *> current;
    current.reserve(m_listWidget->count());
    for (int i = 0; i < m_listWidget->count(); ++i) {
        QListWidgetItem *item = m_listWidget->item(i);
        if (item && item->isSelected()) {
            current.append(item);
        }
    }

    // Drop entries that the user deselected.
    for (int i = m_selectionOrder.size() - 1; i >= 0; --i) {
        if (!current.contains(m_selectionOrder.at(i))) {
            m_selectionOrder.removeAt(i);
        }
    }

    // Add newly selected entries, ignoring anything above the limit.
    {
        const QSignalBlocker blocker(m_listWidget);
        for (QListWidgetItem *item : current) {
            if (m_selectionOrder.contains(item)) {
                continue;
            }
            if (m_selectionOrder.size() < MaxSelection) {
                m_selectionOrder.append(item);
            } else {
                item->setSelected(false);
            }
        }
    }

    updateSelectionState();
}

void LiteraturePopup::updateSelectionState()
{
    const int count = m_selectionOrder.size();

    if (m_hintLabel) {
        if (count == 0) {
            m_hintLabel->setText(
                i18n("Select up to %1 entries.", MaxSelection));
        } else {
            m_hintLabel->setText(
                i18n("%1 of %2 entries selected.", count, MaxSelection));
        }
    }

    if (m_acceptButton) {
        m_acceptButton->setEnabled(count > 0);
    }
}

void LiteraturePopup::onUploadFilesClicked()
{
    if (!ingestAvailable()) {
        return;
    }

    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QStringList files = QFileDialog::getOpenFileNames(
        this,
        i18n("Select PDF files"),
        startDir,
        i18n("PDF documents (*.pdf)"));

    if (files.isEmpty()) {
        // User cancelled the dialog: nothing to do.
        return;
    }

    LiteratureIngester *ingester = ensureIngester();
    ingester->setStore(m_store);
    // Re-apply the endpoint on every batch: the settings may have changed since
    // the previous upload.
    ingester->configure(m_doclingUrl, /*formulaEnrichment=*/true);

    // Keep the progress list in step with the ingester's statuses, which are
    // created synchronously by ingestFiles().
    m_ingestList->clear();
    m_ingestLabel->setVisible(true);
    m_ingestList->setVisible(true);
    m_progressBar->setVisible(true);
    m_progressBar->setValue(0);

    ingester->ingestFiles(files);

    for (const LiteratureIngester::FileStatus &status : ingester->statuses()) {
        auto *item = new QListWidgetItem(
            QStringLiteral("%1 — %2").arg(status.fileName, status.message), m_ingestList);
        item->setToolTip(status.filePath);
    }

    updateUploadState();
}

void LiteraturePopup::onIngestStarted(int index)
{
    if (!m_ingestList || index < 0 || index >= m_ingestList->count()) {
        return;
    }
    m_ingestList->setCurrentRow(index);
    if (m_progressBar) {
        // One step per file; the per-file stage is shown in the row text.
        const int total = m_ingestList->count();
        m_progressBar->setValue(total > 0 ? (index * 100) / total : 0);
    }
    updateUploadState();
}

void LiteraturePopup::onIngestProgress(int index, const QString &stage, int percent)
{
    Q_UNUSED(index)
    if (!m_progressBar) {
        return;
    }
    if (percent >= 0) {
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(percent);
    } else {
        // Unknown duration: show a busy indicator rather than a stuck 0 %.
        m_progressBar->setRange(0, 0);
    }
    m_progressBar->setFormat(stage);
}

void LiteraturePopup::onIngestBatchFinished(int succeeded, int failed, int skipped)
{
    if (m_progressBar) {
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(100);
        m_progressBar->setFormat(
            i18n("%1 imported, %2 failed, %3 already present", succeeded, failed, skipped));
    }
    if (m_ingestLabel) {
        m_ingestLabel->setText(
            i18n("Import finished: %1 imported, %2 failed, %3 already present",
                 succeeded, failed, skipped));
    }
    updateUploadState();
    reloadFromStore();
}

void LiteraturePopup::onAcceptClicked()
{
    // Emit before accept() so the receiver still sees an open popup if it wants
    // to re-seed the selection.
    emit literatureAccepted(selectedLiteratureEntries());
    accept();
}

void LiteraturePopup::onCancelClicked()
{
    reject();
}
