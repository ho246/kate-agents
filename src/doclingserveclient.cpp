#include "doclingserveclient.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace {

// docling-serve form field names. Options are passed as multipart form fields
// on /v1/convert/file and as a JSON object on /v1/convert/source.
constexpr auto FieldFiles = "files";
constexpr auto FieldFromFormats = "from_formats";
constexpr auto FieldToFormats = "to_formats";
constexpr auto FieldDoFormulaEnrichment = "do_formula_enrichment";
constexpr auto FieldDoOcr = "do_ocr";
constexpr auto FieldTableMode = "table_mode";
constexpr auto FieldJsonContent = "json_content";

} // namespace

DoclingServeClient::DoclingServeClient(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

DoclingServeClient::~DoclingServeClient() = default;

void DoclingServeClient::setBaseUrl(const QString &baseUrl)
{
    QString url = baseUrl.trimmed();
    // Tolerate the usual variations users type into the settings field.
    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }
    if (url.endsWith(QLatin1String("/v1"))) {
        url.chop(3);
    }
    m_baseUrl = url;
}

QString DoclingServeClient::errorString(Error error, const QString &detail)
{
    QString message;
    switch (error) {
    case Error::None:
        message = QStringLiteral("No error");
        break;
    case Error::InvalidUrl:
        message = QStringLiteral("The Docling server URL is not valid");
        break;
    case Error::FileUnreadable:
        message = QStringLiteral("The file could not be read");
        break;
    case Error::NetworkError:
        message = QStringLiteral("Could not reach the Docling server");
        break;
    case Error::HttpError:
        message = QStringLiteral("The Docling server returned an error");
        break;
    case Error::InvalidResponse:
        message = QStringLiteral("The Docling server returned an unexpected response");
        break;
    case Error::ServerBusy:
        message = QStringLiteral("The Docling server is busy or has no free worker");
        break;
    case Error::Timeout:
        message = QStringLiteral("The conversion timed out");
        break;
    case Error::Aborted:
        message = QStringLiteral("The conversion was cancelled");
        break;
    }
    return detail.isEmpty() ? message : message + QStringLiteral(": ") + detail;
}

QNetworkRequest DoclingServeClient::makeRequest(const QString &endpoint) const
{
    QNetworkRequest request(QUrl(m_baseUrl + endpoint));
    if (!m_apiKey.isEmpty()) {
        request.setRawHeader("X-Api-Key", m_apiKey.toUtf8());
    }
    return request;
}

void DoclingServeClient::applyCommonOptions(QJsonObject &options) const
{
    // Both endpoints accept from_formats/to_formats; asking only for JSON keeps
    // the response small (markdown/html would inflate it several times over).
    options.insert(QLatin1String(FieldFromFormats), QJsonArray{QStringLiteral("pdf")});
    options.insert(QLatin1String(FieldToFormats), QJsonArray{QStringLiteral("json")});
    options.insert(QLatin1String(FieldDoFormulaEnrichment), m_formulaEnrichment);
    options.insert(QLatin1String(FieldDoOcr), m_ocr);
    if (!m_tableMode.isEmpty()) {
        options.insert(QLatin1String(FieldTableMode), m_tableMode);
    }
}

bool DoclingServeClient::convertFile(const QString &filePath)
{
    if (m_reply) {
        // One conversion at a time; the caller is expected to iterate.
        emit conversionFailed(filePath, Error::ServerBusy,
                              QStringLiteral("a conversion is already running"));
        return false;
    }

    if (m_baseUrl.isEmpty()) {
        emit conversionFailed(filePath, Error::InvalidUrl, QStringLiteral("no server URL configured"));
        return false;
    }

    QFile file(filePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        emit conversionFailed(filePath, Error::FileUnreadable, file.errorString());
        return false;
    }
    const QByteArray data = file.readAll();
    file.close();

    if (data.isEmpty()) {
        emit conversionFailed(filePath, Error::FileUnreadable, QStringLiteral("file is empty"));
        return false;
    }

    m_currentFilePath = filePath;
    m_currentFileName = QFileInfo(filePath).fileName();
    m_taskId.clear();
    m_aborting = false;
    m_elapsed.start();

    emit progress(filePath, QStringLiteral("uploading"), -1);

    switch (m_mode) {
    case Mode::Sync:
        return convertSync(filePath, data);
    case Mode::Async:
        return convertAsync(filePath, data);
    case Mode::Auto:
        break;
    }
    return convertAsync(filePath, data);
}

bool DoclingServeClient::convertAsync(const QString &filePath, const QByteArray &fileData)
{
    submitAsync(filePath, fileData);
    return m_reply != nullptr;
}

QNetworkReply *DoclingServeClient::postFile(const QString &endpoint, const QString &filePath,
                                            const QByteArray &fileData)
{
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QStringLiteral("form-data; name=\"%1\"; filename=\"%2\"")
                                    .arg(QLatin1String(FieldFiles), QFileInfo(filePath).fileName())));
    filePart.setHeader(QNetworkRequest::ContentTypeHeader, QVariant(QStringLiteral("application/pdf")));
    filePart.setBody(fileData);
    multiPart->append(filePart);

    const auto addField = [multiPart](const char *name, const QString &value) {
        QHttpPart part;
        part.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QStringLiteral("form-data; name=\"%1\"").arg(QLatin1String(name))));
        part.setBody(value.toUtf8());
        multiPart->append(part);
    };

    addField(FieldFromFormats, QStringLiteral("pdf"));
    addField(FieldToFormats, QStringLiteral("json"));
    // The whole point of this pipeline: LaTeX for every equation.
    addField(FieldDoFormulaEnrichment, m_formulaEnrichment ? QStringLiteral("true")
                                                           : QStringLiteral("false"));
    addField(FieldDoOcr, m_ocr ? QStringLiteral("true") : QStringLiteral("false"));
    if (!m_tableMode.isEmpty()) {
        addField(FieldTableMode, m_tableMode);
    }

    QNetworkReply *reply = m_nam->post(makeRequest(endpoint), multiPart);
    // The multipart object must outlive the request; Qt deletes it with reply.
    multiPart->setParent(reply);
    return reply;
}

void DoclingServeClient::submitAsync(const QString &filePath, const QByteArray &fileData)
{
    m_reply = postFile(QStringLiteral("/v1/convert/file/async"), filePath, fileData);
    QNetworkReply *reply = m_reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, filePath]() {
        if (m_aborting) {
            reset();
            return;
        }

        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError && status == 0) {
            // No HTTP status means the connection itself failed.
            finishWithError(Error::NetworkError, reply->errorString());
            return;
        }

        if (status == 404 && m_mode == Mode::Auto) {
            // Async is disabled on this server; retry synchronously.
            QFile file(filePath);
            if (!file.open(QIODevice::ReadOnly)) {
                finishWithError(Error::FileUnreadable, file.errorString());
                return;
            }
            const QByteArray data = file.readAll();
            file.close();
            m_reply = nullptr;
            convertSync(filePath, data);
            return;
        }

        if (status == 503 || status == 429) {
            finishWithError(Error::ServerBusy, extractErrorMessage(body));
            return;
        }

        if (status != 200 && status != 202) {
            finishWithError(Error::HttpError,
                            QStringLiteral("HTTP %1: %2").arg(status).arg(extractErrorMessage(body)));
            return;
        }

        const QJsonObject response = QJsonDocument::fromJson(body).object();
        m_taskId = response.value(QStringLiteral("task_id")).toString();
        if (m_taskId.isEmpty()) {
            finishWithError(Error::InvalidResponse,
                            QStringLiteral("async submit returned no task_id"));
            return;
        }

        emit progress(m_currentFilePath, QStringLiteral("converting"), 0);
        m_reply = nullptr;
        QTimer::singleShot(m_pollInterval, this, &DoclingServeClient::pollStatus);
    });
}

void DoclingServeClient::pollStatus()
{
    if (m_taskId.isEmpty()) {
        return;
    }
    if (m_elapsed.elapsed() > m_timeout) {
        finishWithError(Error::Timeout,
                        QStringLiteral("no result after %1 s").arg(m_timeout / 1000));
        return;
    }

    m_reply = m_nam->get(makeRequest(QStringLiteral("/v1/status/poll/%1").arg(m_taskId)));
    QNetworkReply *reply = m_reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        m_reply = nullptr;

        if (m_aborting) {
            reset();
            return;
        }

        if (status != 200) {
            finishWithError(Error::HttpError,
                            QStringLiteral("poll failed with HTTP %1: %2")
                                .arg(status)
                                .arg(extractErrorMessage(body)));
            return;
        }

        const QJsonObject task = QJsonDocument::fromJson(body).object();
        const QString taskStatus = task.value(QStringLiteral("task_status")).toString();

        if (taskStatus == QLatin1String("success")) {
            emit progress(m_currentFilePath, QStringLiteral("downloading"), 100);
            fetchResult();
            return;
        }
        if (taskStatus == QLatin1String("failure")) {
            finishWithError(Error::HttpError,
                            task.value(QStringLiteral("task_meta")).toObject()
                                .value(QStringLiteral("error")).toString());
            return;
        }

        // pending / started: keep polling.
        emit progress(m_currentFilePath, QStringLiteral("converting"), -1);
        QTimer::singleShot(m_pollInterval, this, &DoclingServeClient::pollStatus);
    });
}

void DoclingServeClient::fetchResult()
{
    m_reply = m_nam->get(makeRequest(QStringLiteral("/v1/result/%1").arg(m_taskId)));
    QNetworkReply *reply = m_reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        m_reply = nullptr;

        if (m_aborting) {
            reset();
            return;
        }

        if (status != 200) {
            finishWithError(Error::HttpError,
                            QStringLiteral("fetching the result failed with HTTP %1: %2")
                                .arg(status)
                                .arg(extractErrorMessage(body)));
            return;
        }

        const QJsonObject response = QJsonDocument::fromJson(body).object();
        const QString filePath = m_currentFilePath;

        // Validate before reporting success: a "success" task can still carry
        // an empty document when Docling skipped the file.
        const QJsonObject document = response.value(QStringLiteral("document")).toObject();
        if (document.isEmpty()) {
            finishWithError(Error::InvalidResponse,
                            QStringLiteral("result contains no document"));
            return;
        }

        const QString conversionStatus = response.value(QStringLiteral("status")).toString();
        if (conversionStatus == QLatin1String("failure")) {
            const QJsonArray errors = response.value(QStringLiteral("errors")).toArray();
            QString detail;
            for (const QJsonValue &error : errors) {
                detail += error.toString() + QLatin1Char('\n');
            }
            finishWithError(Error::HttpError, detail.trimmed());
            return;
        }

        reset();
        emit documentConverted(filePath, response);
    });
}

bool DoclingServeClient::convertSync(const QString &filePath, const QByteArray &fileData)
{
    emit progress(filePath, QStringLiteral("converting"), -1);

    m_reply = postFile(QStringLiteral("/v1/convert/file"), filePath, fileData);
    QNetworkReply *reply = m_reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        m_reply = nullptr;

        if (m_aborting) {
            reset();
            return;
        }

        const QString filePath = m_currentFilePath;

        if (reply->error() != QNetworkReply::NoError && status == 0) {
            finishWithError(Error::NetworkError, reply->errorString());
            return;
        }
        if (status == 503 || status == 429) {
            finishWithError(Error::ServerBusy, extractErrorMessage(body));
            return;
        }
        if (status != 200) {
            finishWithError(Error::HttpError,
                            QStringLiteral("HTTP %1: %2").arg(status).arg(extractErrorMessage(body)));
            return;
        }

        const QJsonObject response = QJsonDocument::fromJson(body).object();
        if (response.value(QStringLiteral("document")).toObject().isEmpty()) {
            finishWithError(Error::InvalidResponse,
                            QStringLiteral("response contains no document"));
            return;
        }

        reset();
        emit documentConverted(filePath, response);
    });

    return true;
}

void DoclingServeClient::finishWithError(Error error, const QString &detail)
{
    const QString filePath = m_currentFilePath;
    reset();
    emit conversionFailed(filePath, error, detail);
}

void DoclingServeClient::reset()
{
    m_taskId.clear();
    m_currentFilePath.clear();
    m_currentFileName.clear();
    m_reply = nullptr;
    m_aborting = false;
}

void DoclingServeClient::abort()
{
    if (!m_reply) {
        return;
    }
    m_aborting = true;
    m_reply->abort();
}

QString DoclingServeClient::extractErrorMessage(const QByteArray &body) const
{
    if (body.isEmpty()) {
        return QString();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject object = doc.object();
        // FastAPI uses "detail"; docling-serve errors sometimes use "error".
        for (const QString &key : {QStringLiteral("detail"), QStringLiteral("error"),
                                   QStringLiteral("message")}) {
            const QJsonValue value = object.value(key);
            if (value.isString()) {
                return value.toString();
            }
            if (value.isArray()) {
                QStringList parts;
                for (const QJsonValue &entry : value.toArray()) {
                    if (entry.isObject()) {
                        parts.append(entry.toObject().value(QStringLiteral("msg")).toString());
                    } else {
                        parts.append(entry.toString());
                    }
                }
                return parts.join(QStringLiteral("; "));
            }
        }
    }
    // Not JSON: show a truncated raw body rather than nothing.
    return QString::fromUtf8(body.left(300)).simplified();
}
