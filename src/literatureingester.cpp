#include "literatureingester.h"
#include "doclingdocument.h"

#include <QDebug>
#include <QFileInfo>
#include <KLocalizedString>

LiteratureIngester::LiteratureIngester(QObject *parent)
    : QObject(parent)
    , m_client(new DoclingServeClient(this))
{
    connect(m_client, &DoclingServeClient::documentConverted,
            this, &LiteratureIngester::onConverted);
    connect(m_client, &DoclingServeClient::conversionFailed,
            this, &LiteratureIngester::onConversionFailed);
    connect(m_client, &DoclingServeClient::progress,
            this, [this](const QString &filePath, const QString &stage, int percent) {
                emit progressChanged(indexOf(filePath), stage, percent);
            });
}

LiteratureIngester::~LiteratureIngester() = default;

void LiteratureIngester::setStore(LiteratureStore *store)
{
    m_store = store;
}

void LiteratureIngester::configure(const QString &baseUrl, bool formulaEnrichment, bool ocr)
{
    m_client->setBaseUrl(baseUrl);
    m_client->setFormulaEnrichment(formulaEnrichment);
    m_client->setOcrEnabled(ocr);
}

QString LiteratureIngester::baseUrl() const
{
    return m_client->baseUrl();
}

bool LiteratureIngester::isRunning() const
{
    return !m_currentFile.isEmpty() || !m_queue.isEmpty();
}

int LiteratureIngester::indexOf(const QString &filePath) const
{
    for (int i = 0; i < m_statuses.size(); ++i) {
        if (m_statuses.at(i).filePath == filePath) {
            return i;
        }
    }
    return -1;
}

void LiteratureIngester::ingestFiles(const QStringList &filePaths)
{
    if (filePaths.isEmpty()) {
        return;
    }

    // Starting a new batch resets the counters; appending to a running batch
    // keeps the statuses of the files already handled visible.
    if (!isRunning()) {
        m_statuses.clear();
        m_succeeded = 0;
        m_failed = 0;
        m_skipped = 0;
        m_cancelled = false;
    }

    for (const QString &path : filePaths) {
        FileStatus status;
        status.filePath = path;
        status.fileName = QFileInfo(path).fileName();

        if (!path.endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive)) {
            // Reject early: the server would accept it, but the point of this
            // pipeline is papers, and a stray image only wastes a slot.
            status.state = State::Failed;
            status.message = i18n("Not a PDF file");
            m_statuses.append(status);
            ++m_failed;
            emit fileStatusChanged(m_statuses.size() - 1, status);
            continue;
        }

        if (!QFileInfo::exists(path)) {
            status.state = State::Failed;
            status.message = i18n("File does not exist");
            m_statuses.append(status);
            ++m_failed;
            emit fileStatusChanged(m_statuses.size() - 1, status);
            continue;
        }

        // Before queueing, ask the store whether this exact file was already
        // ingested. The content hash cannot answer that yet - it is computed
        // from what Docling extracted - so source_path is the only identity
        // available at this point. Skipping the queue here saves a conversion
        // that can take tens of seconds per paper.
        if (m_store && m_store->isOpen()) {
            const auto known = m_store->documentBySourcePath(path);
            if (known.has_value()) {
                status.state = State::Finished;
                status.documentId = known->id;
                status.created = false;
                status.message = i18n("Already in the library, skipped re-conversion");
                m_statuses.append(status);
                emit fileStatusChanged(m_statuses.size() - 1, status);
                emit documentStored(known->id, known->title);
                ++m_skipped;
                continue;
            }
        }

        status.state = State::Idle;
        status.message = i18n("Queued");
        m_statuses.append(status);
        emit fileStatusChanged(m_statuses.size() - 1, status);
        m_queue.enqueue(path);
    }

    if (!isRunning()) {
        // Everything was rejected before reaching the queue.
        emit batchFinished(m_succeeded, m_failed, m_skipped);
        return;
    }

    processNext();
}

void LiteratureIngester::processNext()
{
    if (m_cancelled) {
        m_queue.clear();
        return;
    }

    if (m_queue.isEmpty()) {
        m_currentFile.clear();
        emit batchFinished(m_succeeded, m_failed, m_skipped);
        return;
    }

    const QString filePath = m_queue.dequeue();
    m_currentFile = filePath;

    const int index = indexOf(filePath);
    if (index >= 0) {
        emit fileStarted(index);
        setStatus(index, State::Converting, i18n("Sending to Docling"));
    }

    processCurrentFile(filePath);
}

void LiteratureIngester::processCurrentFile(const QString &filePath)
{
    m_client->convertFile(filePath);
}

void LiteratureIngester::onConverted(const QString &filePath, const QJsonObject &serveResponse)
{
    const int index = indexOf(filePath);
    if (index < 0) {
        // Status lost (cancelled meanwhile); drop the result.
        processNext();
        return;
    }

    if (!m_store || !m_store->isOpen()) {
        setStatus(index, State::Failed, i18n("Literature database is not available"));
        ++m_failed;
        m_currentFile.clear();
        processNext();
        return;
    }

    setStatus(index, State::Storing, i18n("Saving to database"));

    DoclingDocument parsed;
    QString parseError;
    const QJsonObject documentJson = DoclingDocument::unwrapServeResponse(serveResponse);
    if (!DoclingDocument::parse(documentJson, parsed, &parseError)) {
        setStatus(index, State::Failed, parseError);
        ++m_failed;
        m_currentFile.clear();
        processNext();
        return;
    }

    LiteratureDocument &doc = parsed.document();
    // Keep the local file as the source path: Docling only knows the name it
    // was uploaded under, which is not enough to reopen the paper.
    doc.sourcePath = filePath;
    if (doc.title.isEmpty()) {
        doc.title = QFileInfo(filePath).completeBaseName();
    }

    // Equations refer to formula items by Docling self ref; translate that into
    // the row ids the store assigned while inserting the items.
    QVector<LiteratureItem> &items = parsed.items();
    QVector<LiteratureEquation> &equations = parsed.equations();

    LiteratureStore::Error storeError = LiteratureStore::Error::None;
    if (!m_store->storeDocument(doc, items, equations, parsed.raw(), &storeError)) {
        setStatus(index, State::Failed, m_store->lastErrorString());
        ++m_failed;
        m_currentFile.clear();
        processNext();
        return;
    }

    // Relink now that both sides have ids. The store inserts items in the same
    // order as the vector, so the self references line up.
    QVector<LiteratureEquation> linked = m_store->equations(doc.id);

    int pageCount = 0;
    for (const LiteratureItem &item : std::as_const(items)) {
        pageCount = qMax(pageCount, item.page);
    }

    FileStatus status = m_statuses.at(index);
    status.state = State::Finished;
    status.documentId = doc.id;
    status.created = doc.created;
    status.equationCount = linked.size();
    status.pageCount = pageCount;
    if (doc.created) {
        if (linked.isEmpty()) {
            status.message = i18n("Stored (%1 pages, no equations found)", pageCount);
        } else {
            status.message = i18n("Stored (%1 pages, %2 equations)", pageCount, linked.size());
        }
    } else {
        // Same content hash: the library already had this paper and its rows
        // were replaced. Reporting it as "Stored" would suggest a new entry.
        if (linked.isEmpty()) {
            status.message = i18n("Updated existing paper (%1 pages, no equations found)",
                                  pageCount);
        } else {
            status.message = i18n("Updated existing paper (%1 pages, %2 equations)",
                                  pageCount, linked.size());
        }
    }
    m_statuses[index] = status;
    emit fileStatusChanged(index, status);
    emit documentStored(doc.id, doc.title);

    ++m_succeeded;
    m_currentFile.clear();
    processNext();
}

void LiteratureIngester::onConversionFailed(const QString &filePath,
                                            DoclingServeClient::Error error,
                                            const QString &detail)
{
    const int index = indexOf(filePath);
    if (index >= 0) {
        setStatus(index, State::Failed, DoclingServeClient::errorString(error, detail));
        ++m_failed;
    }

    if (error == DoclingServeClient::Error::Aborted) {
        // A cancel already cleared the queue and will emit batchFinished via
        // cancel(); do not process further files.
        m_currentFile.clear();
        return;
    }

    m_currentFile.clear();
    processNext();
}

void LiteratureIngester::setStatus(int index, State state, const QString &message,
                                   qint64 documentId, int equationCount)
{
    if (index < 0 || index >= m_statuses.size()) {
        return;
    }
    FileStatus &status = m_statuses[index];
    status.state = state;
    status.message = message;
    if (documentId != 0) {
        status.documentId = documentId;
    }
    if (equationCount != 0) {
        status.equationCount = equationCount;
    }
    emit fileStatusChanged(index, status);
}

void LiteratureIngester::cancel()
{
    const bool wasRunning = isRunning();
    m_cancelled = true;
    m_queue.clear();

    if (m_client->isBusy()) {
        m_client->abort();
    }
    m_currentFile.clear();

    // Mark everything still unfinished as cancelled, so the popup does not
    // leave rows spinning forever.
    for (int i = 0; i < m_statuses.size(); ++i) {
        if (m_statuses.at(i).state == State::Idle
            || m_statuses.at(i).state == State::Converting
            || m_statuses.at(i).state == State::Storing) {
            setStatus(i, State::Failed, i18n("Cancelled"));
            ++m_failed;
        }
    }

    if (wasRunning) {
        emit batchFinished(m_succeeded, m_failed, m_skipped);
    }
    m_cancelled = false;
}
