#ifndef LITERATUREINGESTER_H
#define LITERATUREINGESTER_H

#include "doclingserveclient.h"
#include "literaturestore.h"

#include <QObject>
#include <QQueue>
#include <QStringList>
#include <QVector>

#include <memory>

/**
 * Drives the paper ingestion pipeline: a queue of PDFs, converted one at a time
 * by DoclingServeClient, parsed by DoclingDocument and written to the store.
 *
 * The queue exists because the conversion is slow (tens of seconds per paper)
 * while the UI must stay responsive: the popup shows one row per file and
 * updates it as the pipeline advances.
 *
 * The store is injected rather than owned: the caller decides which database
 * the papers land in, and the ingester is free of connection-management
 * concerns. One ingester must be used from one thread (it is a QObject with
 * network state), so the popup keeps a single instance.
 */
class LiteratureIngester : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Idle,
        Converting,
        Storing,
        Finished,
        Failed,
    };

    /**
     * @brief Per-file status, as shown in the popup's progress list.
     */
    struct FileStatus {
        QString filePath;
        QString fileName;
        State state = State::Idle;
        QString message;
        qint64 documentId = 0;
        int equationCount = 0;
        int pageCount = 0;

        // True when the ingestion inserted a new document, false when the same
        // paper was already in the library and its rows were replaced. Lets the
        // batch summary say "3 new, 1 updated" instead of counting a re-drop as
        // a fresh import.
        bool created = false;
    };

    explicit LiteratureIngester(QObject *parent = nullptr);
    ~LiteratureIngester() override;

    /**
     * @brief Sets the store documents are written to.
     *
     * The store must be open and must stay alive for the lifetime of the
     * ingester. Not owned.
     */
    void setStore(LiteratureStore *store);
    LiteratureStore *store() const { return m_store; }

    /**
     * @brief Configures the Docling endpoint and options.
     *
     * @param baseUrl Value of the DoclingUrl setting.
     * @param formulaEnrichment Keep true: the equations table depends on it.
     */
    void configure(const QString &baseUrl, bool formulaEnrichment, bool ocr = false);

    /**
     * @brief Endpoint actually used by the client, after normalization.
     *
     * Empty until configure() ran, which is the condition that made uploads
     * fail with "no server URL configured". Exposed so callers (and tests) can
     * check the wiring without reaching into the private client.
     */
    QString baseUrl() const;

    /**
     * @brief Queues PDFs for ingestion and starts processing.
     *
     * Non-PDF paths are rejected per file (they still get a FileStatus entry
     * with the reason), so a wrong selection is visible instead of silent.
     * Calling this while a batch is running appends to the queue.
     */
    void ingestFiles(const QStringList &filePaths);

    /**
     * @brief Cancels the current conversion and drops the remaining queue.
     */
    void cancel();

    bool isRunning() const;
    int pendingCount() const { return m_queue.size(); }

    /**
     * @brief Status of every file in the current batch, in submission order.
     */
    QVector<FileStatus> statuses() const { return m_statuses; }

signals:
    /**
     * @brief Emitted when a file starts being processed.
     */
    void fileStarted(int index);

    /**
     * @brief Emitted whenever a file's state or message changes.
     */
    void fileStatusChanged(int index, const LiteratureIngester::FileStatus &status);

    /**
     * @brief Coarse progress of the current file.
     *
     * @param percent 0-100, or -1 when unknown.
     */
    void progressChanged(int index, const QString &stage, int percent);

    /**
     * @brief Emitted once after the queue drained, successfully or not.
     *
     * @param succeeded Files converted and written in this batch.
     * @param failed Files that could not be converted or stored.
     * @param skipped Files that were already ingested (matched by source path)
     *        and therefore never converted. Reported separately because counting
     *        them as successes would suggest work that did not happen.
     */
    void batchFinished(int succeeded, int failed, int skipped);

    /**
     * @brief Emitted per successfully stored document.
     */
    void documentStored(qint64 documentId, const QString &title);

private:
    void processNext();
    void processCurrentFile(const QString &filePath);
    void onConverted(const QString &filePath, const QJsonObject &serveResponse);
    void onConversionFailed(const QString &filePath, DoclingServeClient::Error error,
                            const QString &detail);
    int indexOf(const QString &filePath) const;
    void setStatus(int index, State state, const QString &message,
                   qint64 documentId = 0, int equationCount = 0);

    LiteratureStore *m_store = nullptr;
    DoclingServeClient *m_client = nullptr;

    QQueue<QString> m_queue;
    QVector<FileStatus> m_statuses;

    QString m_currentFile;
    int m_succeeded = 0;
    int m_failed = 0;
    // Files found by source path before conversion; reported separately so the
    // batch summary does not imply they were converted again.
    int m_skipped = 0;
    bool m_cancelled = false;
};

#endif // LITERATUREINGESTER_H
