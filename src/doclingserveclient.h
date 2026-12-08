#ifndef DOCLINGSERVICECLIENT_H
#define DOCLINGSERVICECLIENT_H

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

/**
 * Minimal client for the docling-serve HTTP API.
 *
 * Two modes are supported because they fail differently:
 *
 * - Async (@c /v1/convert/file/async + polling). Preferred: conversion of a
 *   paper takes tens of seconds and a synchronous request would keep the
 *   socket open the whole time, where any proxy or idle timeout kills it.
 * - Sync (@c /v1/convert/file). Used when the server reports that async is
 *   disabled (@c DOCLING_SERVE_ENABLE_REMOTE_SERVICES off / -1 queue size), and
 *   as a fallback when submitting an async task fails with 404.
 *
 * One file per request on purpose: docling-serve answers a multi-file request
 * with a zip archive instead of JSON, which would mean a zip parser here.
 *
 * All requests are asynchronous and report through signals; the client never
 * blocks the caller's thread. Resolving happens on the object's thread.
 *
 * @code
 * auto *client = new DoclingServeClient(this);
 * client->setBaseUrl(config->doclingUrl());
 * connect(client, &DoclingServeClient::documentConverted,
 *         this, &Foo::onConverted);
 * connect(client, &DoclingServeClient::conversionFailed,
 *         this, &Foo::onFailed);
 * client->convertFile("/path/to/paper.pdf");
 * @endcode
 */
class DoclingServeClient : public QObject
{
    Q_OBJECT

public:
    enum class Mode {
        Auto,   // async first, sync as fallback
        Async,  // always async
        Sync,   // always a single blocking-style synchronous request
    };

    enum class Error {
        None,
        InvalidUrl,
        FileUnreadable,
        NetworkError,
        HttpError,
        InvalidResponse,
        ServerBusy,
        Timeout,
        Aborted,
    };

    explicit DoclingServeClient(QObject *parent = nullptr);
    ~DoclingServeClient() override;

    /**
     * @brief Base URL of the server, e.g. "http://localhost:5001".
     *
     * A trailing slash is tolerated, as is a URL that already ends in "/v1"
     * (unlike the OpenAI provider, no path is appended silently).
     */
    void setBaseUrl(const QString &baseUrl);
    QString baseUrl() const { return m_baseUrl; }

    /**
     * @brief Optional API key, sent as X-Api-Key when the server requires one.
     */
    void setApiKey(const QString &apiKey) { m_apiKey = apiKey; }
    QString apiKey() const { return m_apiKey; }

    void setMode(Mode mode) { m_mode = mode; }
    Mode mode() const { return m_mode; }

    /**
     * @brief Enables Docling's formula enrichment, i.e. LaTeX for equations.
     *
     * On by default: the literature database stores equations by number, which
     * only works when Docling produced LaTeX.
     */
    void setFormulaEnrichment(bool enabled) { m_formulaEnrichment = enabled; }
    bool formulaEnrichment() const { return m_formulaEnrichment; }

    /**
     * @brief Also enable OCR. Off by default; papers with a text layer convert
     *        much faster without it, and OCR of a whole paper is slow.
     */
    void setOcrEnabled(bool enabled) { m_ocr = enabled; }
    bool ocrEnabled() const { return m_ocr; }

    void setTableMode(const QString &tableMode) { m_tableMode = tableMode; }
    QString tableMode() const { return m_tableMode; }

    /**
     * @brief Interval between status polls, and the overall deadline.
     */
    void setPollInterval(int milliseconds) { m_pollInterval = milliseconds; }
    void setTimeout(int milliseconds) { m_timeout = milliseconds; }

    bool isBusy() const { return m_reply != nullptr; }
    QString currentFileName() const { return m_currentFileName; }

    /**
     * @brief Converts one PDF and emits documentConverted() when done.
     *
     * Starting a second conversion while one is running fails immediately with
     * AlreadyBusy rather than queueing, so callers can drive a simple loop.
     */
    bool convertFile(const QString &filePath);

    /**
     * @brief Aborts the running conversion, if any.
     */
    void abort();

    /**
     * @brief Maps an error code to a user-presentable message.
     */
    static QString errorString(Error error, const QString &detail = QString());

signals:
    /**
     * @brief Emitted when a conversion finished successfully.
     *
     * @param filePath File that was converted (as passed to convertFile()).
     * @param serveResponse The complete docling-serve response body, i.e.
     *        @c {"document": {"json_content": ...}, "status": "success", ...}.
     *        Pass it to DoclingDocument::unwrapServeResponse() to get the
     *        DoclingDocument.
     */
    void documentConverted(const QString &filePath, const QJsonObject &serveResponse);

    void conversionFailed(const QString &filePath, DoclingServeClient::Error error,
                          const QString &detail);

    /**
     * @brief Coarse progress for a status bar: "uploading", "converting", ...
     *
     * @param percent 0-100, or -1 when the server does not report progress.
     */
    void progress(const QString &filePath, const QString &stage, int percent);

private:
    bool convertAsync(const QString &filePath, const QByteArray &fileData);
    bool convertSync(const QString &filePath, const QByteArray &fileData);
    void submitAsync(const QString &filePath, const QByteArray &fileData);
    void pollStatus();
    void fetchResult();
    void finishWithError(Error error, const QString &detail);
    void reset();

    QNetworkReply *postFile(const QString &endpoint, const QString &filePath,
                            const QByteArray &fileData);
    QNetworkRequest makeRequest(const QString &endpoint) const;
    void applyCommonOptions(QJsonObject &options) const;
    QString extractErrorMessage(const QByteArray &body) const;

    QString m_baseUrl;
    QString m_apiKey;
    Mode m_mode = Mode::Auto;
    bool m_formulaEnrichment = true;
    bool m_ocr = false;
    QString m_tableMode = QStringLiteral("fast");

    int m_pollInterval = 1000;
    int m_timeout = 600000; // ten minutes for a large paper

    QNetworkAccessManager *m_nam = nullptr;
    QNetworkReply *m_reply = nullptr;

    QString m_currentFilePath;
    QString m_currentFileName;
    QString m_taskId;
    QElapsedTimer m_elapsed;
    bool m_aborting = false;
};

#endif // DOCLINGSERVICECLIENT_H
