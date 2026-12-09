#ifndef CODEBASEINDEXER_H
#define CODEBASEINDEXER_H

#include <QDateTime>
#include <QFuture>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <functional>

struct CodeSnippet {
    QString filePath;
    int lineNumber = 0;
    QString content;
    QString symbolName;
    QString symbolType; // function, method, constructor, class, struct, enum, ...
};

struct IndexedFileMeta {
    QDateTime lastModified;
    qint64 size = 0;
};

class CodebaseIndexer : public QObject
{
    Q_OBJECT

public:
    explicit CodebaseIndexer(QObject *parent = nullptr);
    ~CodebaseIndexer() override;

    void setProjectPath(const QString &path);
    QString projectPath() const;

    void startIndexing();
    void cancelIndexing();

    bool loadCache(const QString &projectPath);

    // limit <= 0 means "return everything". Results are ranked: exact name
    // matches first, then prefix, then substring, then camelCase/initials.
    QVector<CodeSnippet> searchSymbols(const QString &query, int limit = 0) const;
    QVector<CodeSnippet> searchContent(const QString &query, int limit = 0) const;
    QVector<QString> listFiles() const;

    int symbolCount() const;
    int fileCount() const;
    bool isIndexing() const { return m_isIndexing.load(); }

    // True when the loaded cache no longer matches the files on disk (any
    // indexed file changed size/mtime, or a file disappeared). The cache alone
    // says nothing about freshness: a loaded cache makes hasUsableIndex() true
    // even though the working tree moved on, so callers use this to decide
    // whether a (re)scan is needed before answering from the cache.
    bool needsRescan() const;

    // Forget the recorded metadata for one file so the next scan re-indexes it
    // even if its mtime/size would otherwise look unchanged. Used after a save
    // event so session edits are picked up quickly.
    void markDirty(const QString &filePath);

    // True once a full scan completed (or a cache was loaded), even if the
    // project turned out to contain zero indexable symbols. Callers must use
    // this - not symbolCount() - to decide between "not ready yet" and
    // "genuinely no match".
    bool hasUsableIndex() const { return m_scanCompleted.load(); }

signals:
    void indexingStarted();
    void indexingProgress(int percent, const QString &status);
    void indexingCompleted(bool success);
    void indexUpdated();

private:
    void indexFile(const QString &filePath, const IndexedFileMeta &meta, QVector<CodeSnippet> &outSymbols) const;
    void parseFileForSymbols(const QString &filePath, const QString &content, QVector<CodeSnippet> &outSymbols) const;
    static int scoreSymbolMatch(const QString &name, const QString &query);
    QStringList supportedExtensions() const;
    QStringList skippedDirectories() const;
    QString cacheFilePathForProject(const QString &projectPath) const;
    void saveCache(const QString &projectPath,
                   const QStringList &files,
                   const QHash<QString, IndexedFileMeta> &fileMeta,
                   const QVector<CodeSnippet> &symbols) const;
    QVector<CodeSnippet> searchByPredicate(std::function<bool(const CodeSnippet &)> predicate) const;

    mutable QMutex m_mutex;
    QString m_projectPath;
    QVector<CodeSnippet> m_symbols;
    QStringList m_files;
    QHash<QString, IndexedFileMeta> m_fileMeta;
    std::atomic<bool> m_isIndexing{false};
    std::atomic<bool> m_scanCompleted{false};
    QFuture<void> m_indexingFuture;
};

#endif
