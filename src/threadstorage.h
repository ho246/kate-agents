#ifndef THREADSTORAGE_H
#define THREADSTORAGE_H

#include <QObject>
#include <QMap>
#include <QString>
#include <vector>

#include "llmprovider.h"
#include "ithreadstorage.h"

class ThreadStorage : public QObject
{
    Q_OBJECT

public:
    explicit ThreadStorage(QObject *parent = nullptr);
    ~ThreadStorage() override;

    bool initialize();
    QMap<QString, ConversationThread> loadAllThreads(const QString &projectId = QString());
    bool saveThread(const ConversationThread &thread);
    bool saveAllThreads(const QMap<QString, ConversationThread> &threads);
    bool deleteThread(const QString &threadId);

    /**
     * @brief Persists the literature selection of a thread on its own.
     *
     * Used when the user changes the selected papers without touching the
     * conversation. Kept separate from saveThread() so a selection change does
     * not have to go through the whole message list.
     */
    bool saveLiteratureSelection(const QString &threadId, const LiteratureSelection &selection);
    LiteratureSelection loadLiteratureSelection(const QString &threadId);
    void setCurrentProjectId(const QString &projectId);

    void setStorageBackend(IThreadStorage *storage);

private:
    QString databasePath() const;
    QString m_currentProjectId;
    IThreadStorage *m_storage;
};

#endif // THREADSTORAGE_H