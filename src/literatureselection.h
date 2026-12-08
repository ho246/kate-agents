#ifndef LITERATURESELECTION_H
#define LITERATURESELECTION_H

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>

/**
 * One paper the user picked in the literature popup.
 *
 * This is a *scope declaration*, not a copy of the paper: it carries enough to
 * name the document in a prompt and to address it from a tool call, but no
 * extracted text. The text stays in the LiteratureStore where it can be queried
 * on demand; inlining a handful of papers here would cost tens of thousands of
 * tokens per turn and make every conversation permanently expensive.
 *
 * @c documentId is the key that matters. Everything else is for the model's
 * benefit (recognising a paper it has heard of) and for the UI (chip labels).
 */
struct LiteratureSelectionEntry {
    // Surrogate key of the document in the literature database. 0 is invalid.
    qint64 documentId = 0;

    // Human readable title, as listed in the popup.
    QString title;

    // Publication year, 0 when unknown.
    int year = 0;

    // Number of stored items (docling "texts"/"tables"/"pictures"). Used only as
    // a hint of how much material the paper holds, so the model can decide
    // whether reading it is worth a tool call.
    int itemCount = 0;

    // Number of extracted formulas, so the model knows a paper has equations
    // worth looking up instead of searching for them as prose.
    int equationCount = 0;

    bool isValid() const { return documentId > 0; }

    // "Title (2024)", matching the text the popup shows.
    QString displayText() const
    {
        if (year > 0) {
            return QStringLiteral("%1 (%2)").arg(title).arg(year);
        }
        return title;
    }
};

// Declared here, next to the type itself, because LiteraturePopup has a signal
// taking a QList of these: moc needs the metatype to be known in the header that
// declares the signal, otherwise QSignalSpy and queued connections see an
// unregistered type and silently deliver an empty list.
Q_DECLARE_METATYPE(LiteratureSelectionEntry)
Q_DECLARE_METATYPE(QList<LiteratureSelectionEntry>)

/**
 * The document ids of the conversation that is currently being executed.
 *
 * Tools run on a worker thread owned by ToolRegistry::executeTool() and cannot
 * touch AgentLoop's thread map, so the scope of the running turn is published
 * here instead: AgentLoop writes it when a turn starts, the tools read it when
 * they are called.
 *
 * Only one turn can run at a time (AgentLoop guards this with m_isRunning), so a
 * single shared slot is enough - there is no need for a per-thread registry,
 * which would also have to be garbage collected.
 *
 * The mutex is not optional: the write happens on the GUI thread while a tool
 * may be reading on its own worker thread.
 */
class LiteratureScope
{
public:
    void setSelectedDocumentIds(const QList<qint64> &documentIds)
    {
        QMutexLocker locker(&m_mutex);
        m_documentIds = documentIds;
    }

    // Returns a copy: the caller must not hold a reference while another turn
    // starts and overwrites the scope underneath it.
    QList<qint64> selectedDocumentIds() const
    {
        QMutexLocker locker(&m_mutex);
        return m_documentIds;
    }

    bool isSelected(qint64 documentId) const
    {
        QMutexLocker locker(&m_mutex);
        return m_documentIds.contains(documentId);
    }

private:
    mutable QMutex m_mutex;
    QList<qint64> m_documentIds;
};

/**
 * The set of papers the user selected for one conversation thread.
 *
 * Deliberately a value type with no QObject and no signals: it is stored inside
 * ConversationThread, copied into every request, and serialised to the thread
 * file, so it must be cheap to copy and free of thread affinity.
 *
 * Header-only on purpose. @c llmprovider.h includes it to give ConversationThread
 * its selection, and that header is compiled into most test binaries; keeping the
 * implementation inline avoids adding a source file to each of them.
 */
class LiteratureSelection
{
public:
    bool isEmpty() const { return m_entries.isEmpty(); }
    int size() const { return m_entries.size(); }

    /**
     * @brief Papers in the order the user picked them.
     *
     * Selection order, not document order: it is what the user sees in the input
     * bar, and keeping it stable avoids the list shuffling when the popup is
     * reopened.
     */
    QList<LiteratureSelectionEntry> entries() const { return m_entries; }

    void setEntries(const QList<LiteratureSelectionEntry> &entries) { m_entries = entries; }
    void clear() { m_entries.clear(); }

    /**
     * @brief Adds a paper unless it is already in the selection.
     *
     * Reopening the popup and confirming the same paper again must not produce a
     * duplicate entry: the id is the identity, the display order is incidental.
     */
    void append(const LiteratureSelectionEntry &entry)
    {
        if (!entry.isValid() || contains(entry.documentId)) {
            return;
        }
        m_entries.append(entry);
    }

    bool removeDocument(qint64 documentId)
    {
        for (int i = 0; i < m_entries.size(); ++i) {
            if (m_entries[i].documentId == documentId) {
                m_entries.removeAt(i);
                return true;
            }
        }
        return false;
    }

    bool contains(qint64 documentId) const
    {
        for (const LiteratureSelectionEntry &entry : m_entries) {
            if (entry.documentId == documentId) {
                return true;
            }
        }
        return false;
    }

    QList<qint64> documentIds() const
    {
        QList<qint64> ids;
        ids.reserve(m_entries.size());
        for (const LiteratureSelectionEntry &entry : m_entries) {
            if (entry.isValid()) {
                ids.append(entry.documentId);
            }
        }
        return ids;
    }

    /**
     * @brief Renders the selection for injection into the system prompt.
     *
     * Returns an empty string when nothing is selected, so that conversations
     * which never touch literature carry no extra tokens and no confusing
     * "no papers selected" boilerplate. AgentLoop::appendSystemContext() treats
     * an empty chunk as "nothing to inject" for the same reason.
     *
     * The ids are part of the text because they are the arguments the literature
     * tools will take; showing them here is what lets the model go from "the
     * user mentioned Smith 2024" to a concrete call without a lookup round trip.
     */
    QString toSystemPromptChunk() const
    {
        if (m_entries.isEmpty()) {
            return QString();
        }

        QString chunk = QStringLiteral(
            "The user selected the papers below as source material for this "
            "conversation. Prefer them over other sources and cite them by document id "
            "and page.\n");

        for (const LiteratureSelectionEntry &entry : m_entries) {
            chunk += QStringLiteral("[%1] %2").arg(entry.documentId).arg(entry.displayText());

            QStringList facts;
            if (entry.itemCount > 0) {
                facts << QStringLiteral("%1 passages").arg(entry.itemCount);
            }
            if (entry.equationCount > 0) {
                facts << QStringLiteral("%1 equations").arg(entry.equationCount);
            }
            if (!facts.isEmpty()) {
                chunk += QStringLiteral(" - ") + facts.join(QStringLiteral(", "));
            }
            chunk += QLatin1Char('\n');
        }

        return chunk;
    }

    /**
     * @brief Serialises the selection for the thread file.
     *
     * Stored next to the messages rather than in the literature database: the
     * selection is a property of the conversation, not of the library, and one
     * paper may be selected in one thread and not in another.
     */
    QJsonArray toJsonArray() const
    {
        QJsonArray array;
        for (const LiteratureSelectionEntry &entry : m_entries) {
            if (!entry.isValid()) {
                continue;
            }
            QJsonObject object;
            object[QStringLiteral("documentId")] = entry.documentId;
            if (!entry.title.isEmpty()) {
                object[QStringLiteral("title")] = entry.title;
            }
            if (entry.year > 0) {
                object[QStringLiteral("year")] = entry.year;
            }
            if (entry.itemCount > 0) {
                object[QStringLiteral("itemCount")] = entry.itemCount;
            }
            if (entry.equationCount > 0) {
                object[QStringLiteral("equationCount")] = entry.equationCount;
            }
            array.append(object);
        }
        return array;
    }

    /**
     * @brief Reads back what toJsonArray() wrote.
     *
     * Tolerant by design: entries without a usable id are dropped, because the
     * id is the only part a later tool call can act on. A malformed selection
     * therefore degrades to "no papers selected" instead of failing the load of
     * the whole thread.
     */
    static LiteratureSelection fromJsonArray(const QJsonArray &array)
    {
        LiteratureSelection selection;
        for (const QJsonValue &value : array) {
            if (!value.isObject()) {
                continue;
            }
            const QJsonObject object = value.toObject();

            LiteratureSelectionEntry entry;
            entry.documentId = static_cast<qint64>(
                object.value(QStringLiteral("documentId")).toDouble());
            if (!entry.isValid()) {
                continue;
            }
            entry.title = object.value(QStringLiteral("title")).toString();
            entry.year = object.value(QStringLiteral("year")).toInt();
            entry.itemCount = object.value(QStringLiteral("itemCount")).toInt();
            entry.equationCount = object.value(QStringLiteral("equationCount")).toInt();
            selection.append(entry);
        }
        return selection;
    }

private:
    QList<LiteratureSelectionEntry> m_entries;
};

#endif // LITERATURESELECTION_H
