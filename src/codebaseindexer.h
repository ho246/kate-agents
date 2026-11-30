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
    QString symbolType; // function, class, variable, etc.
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
    
    void setProjectPath(const QString &path);
    QString projectPath() const;
    
    void startIndexing();
    void cancelIndexing();

    bool loadCache(const QString &projectPath);
    
    QVector<CodeSnippet> searchSymbols(const QString &query) const;
    QVector<CodeSnippet> searchContent(const QString &query) const;
    QVector<QString> listFiles() const;
    
    int symbolCount() const;
    int fileCount() const;
    bool isIndexing() const { return m_isIndexing.load(); }

signals:
    void indexingStarted();
    void indexingProgress(int percent, const QString &status);
    void indexingCompleted(bool success);
    void indexUpdated();

private:
    void indexFile(const QString &filePath, const IndexedFileMeta &meta, QVector<CodeSnippet> &outSymbols) const;
    void parseFileForSymbols(const QString &filePath, const QString &content, QVector<CodeSnippet> &outSymbols) const;
    QStringList supportedExtensions() const;
    QStringList skippedDirectories() const;
    QString cacheFilePathForProject(const QString &projectPath) const;
    void saveCache(const QString &projectPath,
                   const QStringList &files,
                   const QHash<QString, IndexedFileMeta> &fileMeta,
                   const QVector<CodeSnippet> &symbols) const;
    QVector<CodeSnippet> searchByPredicate(const QString &query, std::function<bool(const CodeSnippet &)> predicate) const;

    QString m_projectPath;
    mutable QMutex m_mutex;
    QVector<CodeSnippet> m_symbols;
    QStringList m_files;
    QHash<QString, IndexedFileMeta> m_fileMeta;
    std::atomic<bool> m_isIndexing{false};
    QFuture<void> m_indexingFuture;
};

#endif
