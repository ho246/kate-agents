#include "codebaseindexer.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTextStream>
#include <QtConcurrent/QtConcurrent>
#include <KLocalizedString>

namespace {
constexpr qint64 kMaxFileSizeBytes = 1024 * 1024; // 1 MiB
constexpr int kProgressEmitInterval = 25;
constexpr quint64 kIndexMagic = 0x4B41544549445831ULL; // "KATEIDX1"
constexpr quint32 kIndexVersion = 1;
} // namespace

CodebaseIndexer::CodebaseIndexer(QObject *parent)
    : QObject(parent)
{
}

void CodebaseIndexer::setProjectPath(const QString &path)
{
    QString normalizedPath = path;
    if (!normalizedPath.isEmpty()) {
        const QString canonical = QDir(normalizedPath).canonicalPath();
        if (!canonical.isEmpty()) {
            normalizedPath = canonical;
        }
    }

    bool loadedFromCache = false;
    {
        QMutexLocker locker(&m_mutex);
        if (m_projectPath != normalizedPath) {
            m_projectPath = normalizedPath;
            m_files.clear();
            m_symbols.clear();
            m_fileMeta.clear();
        }
    }

    if (!normalizedPath.isEmpty()) {
        loadedFromCache = loadCache(normalizedPath);
    }

    if (loadedFromCache) {
        emit indexUpdated();
    }
}

QString CodebaseIndexer::projectPath() const
{
    QMutexLocker locker(&m_mutex);
    return m_projectPath;
}

int CodebaseIndexer::symbolCount() const
{
    QMutexLocker locker(&m_mutex);
    return m_symbols.size();
}

int CodebaseIndexer::fileCount() const
{
    QMutexLocker locker(&m_mutex);
    return m_files.size();
}

QString CodebaseIndexer::cacheFilePathForProject(const QString &projectPath) const
{
    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
        + QStringLiteral("/kate-agents/codebase_index");
    QDir().mkpath(cacheDir);

    const QByteArray digest = QCryptographicHash::hash(
        projectPath.toUtf8(), QCryptographicHash::Sha256).toHex();
    return cacheDir + QLatin1Char('/') + QString::fromLatin1(digest) + QStringLiteral(".idx");
}

bool CodebaseIndexer::loadCache(const QString &projectPath)
{
    if (projectPath.isEmpty()) {
        return false;
    }

    QFile inFile(cacheFilePathForProject(projectPath));
    if (!inFile.exists() || !inFile.open(QIODevice::ReadOnly)) {
        return false;
    }

    QDataStream in(&inFile);
    in.setVersion(QDataStream::Qt_6_0);

    quint64 magic = 0;
    quint32 version = 0;
    QString cachedProjectPath;
    QStringList cachedFiles;
    quint32 metaCount = 0;

    in >> magic >> version >> cachedProjectPath >> cachedFiles >> metaCount;
    if (in.status() != QDataStream::Ok
        || magic != kIndexMagic
        || version != kIndexVersion
        || cachedProjectPath != projectPath) {
        return false;
    }

    QHash<QString, IndexedFileMeta> cachedMeta;
    cachedMeta.reserve(static_cast<int>(metaCount));
    for (quint32 i = 0; i < metaCount; ++i) {
        QString filePath;
        IndexedFileMeta meta;
        in >> filePath >> meta.lastModified >> meta.size;
        if (in.status() != QDataStream::Ok) {
            return false;
        }
        cachedMeta.insert(filePath, meta);
    }

    quint32 symbolCount = 0;
    in >> symbolCount;
    if (in.status() != QDataStream::Ok) {
        return false;
    }

    QVector<CodeSnippet> cachedSymbols;
    cachedSymbols.reserve(static_cast<int>(symbolCount));
    for (quint32 i = 0; i < symbolCount; ++i) {
        CodeSnippet snippet;
        in >> snippet.filePath >> snippet.lineNumber >> snippet.content
           >> snippet.symbolName >> snippet.symbolType;
        if (in.status() != QDataStream::Ok) {
            return false;
        }
        cachedSymbols.append(snippet);
    }

    QMutexLocker locker(&m_mutex);
    m_files = std::move(cachedFiles);
    m_fileMeta = std::move(cachedMeta);
    m_symbols = std::move(cachedSymbols);
    return true;
}

void CodebaseIndexer::saveCache(const QString &projectPath,
                                const QStringList &files,
                                const QHash<QString, IndexedFileMeta> &fileMeta,
                                const QVector<CodeSnippet> &symbols) const
{
    if (projectPath.isEmpty()) {
        return;
    }

    QSaveFile outFile(cacheFilePathForProject(projectPath));
    if (!outFile.open(QIODevice::WriteOnly)) {
        return;
    }

    QDataStream out(&outFile);
    out.setVersion(QDataStream::Qt_6_0);
    out << kIndexMagic << kIndexVersion << projectPath << files;

    out << static_cast<quint32>(fileMeta.size());
    for (auto it = fileMeta.cbegin(); it != fileMeta.cend(); ++it) {
        out << it.key() << it.value().lastModified << it.value().size;
    }

    out << static_cast<quint32>(symbols.size());
    for (const CodeSnippet &s : symbols) {
        out << s.filePath << s.lineNumber << s.content << s.symbolName << s.symbolType;
    }

    if (out.status() == QDataStream::Ok) {
        outFile.commit();
    } else {
        outFile.cancelWriting();
    }
}

void CodebaseIndexer::startIndexing()
{
    QString rootPath;
    QHash<QString, IndexedFileMeta> previousMeta;
    QVector<CodeSnippet> previousSymbols;
    {
        QMutexLocker locker(&m_mutex);
        rootPath = m_projectPath;
        previousMeta = m_fileMeta;
        previousSymbols = m_symbols;
    }

    if (rootPath.isEmpty()) {
        return;
    }

    bool expected = false;
    if (!m_isIndexing.compare_exchange_strong(expected, true)) {
        return;
    }

    emit indexingStarted();

    m_indexingFuture = QtConcurrent::run([this, rootPath,
                                          previousMeta = std::move(previousMeta),
                                          previousSymbols = std::move(previousSymbols)]() mutable {
        auto resetIndexingFlag = qScopeGuard([this]() {
            m_isIndexing.store(false);
        });

        const QStringList filters = supportedExtensions();
        const QStringList ignoredDirs = skippedDirectories();

        struct DiscoveredFile {
            QString path;
            IndexedFileMeta meta;
        };

        QVector<DiscoveredFile> discoveredFiles;
        QSet<QString> currentPaths;
        QStringList dirQueue;
        dirQueue.append(rootPath);

        while (!dirQueue.isEmpty() && m_isIndexing.load()) {
            const QString currentDirPath = dirQueue.takeFirst();
            QDir currentDir(currentDirPath);
            const QFileInfoList entries = currentDir.entryInfoList(
                QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);

            for (const QFileInfo &entry : entries) {
                if (!m_isIndexing.load()) {
                    break;
                }

                if (entry.isDir()) {
                    if (!ignoredDirs.contains(entry.fileName(), Qt::CaseInsensitive)) {
                        dirQueue.append(entry.absoluteFilePath());
                    }
                    continue;
                }

                if (!entry.isFile() || entry.size() > kMaxFileSizeBytes) {
                    continue;
                }

                const QString suffix = entry.suffix().toLower();
                if (suffix.isEmpty()) {
                    continue;
                }

                bool matchedExt = false;
                for (const QString &ext : filters) {
                    if (!suffix.isEmpty() && suffix == ext.mid(2)) {
                        matchedExt = true;
                        break;
                    }
                }

                if (!matchedExt) {
                    continue;
                }

                const QString absPath = entry.absoluteFilePath();

                IndexedFileMeta meta;
                meta.lastModified = entry.lastModified();
                meta.size = entry.size();

                discoveredFiles.append(DiscoveredFile{absPath, meta});
                currentPaths.insert(absPath);
            }
        }

        if (!m_isIndexing.load()) {
            emit indexingCompleted(false);
            return;
        }

        QStringList filesToIndex;
        QHash<QString, IndexedFileMeta> nextMeta;
        QStringList nextFiles;
        nextMeta.reserve(discoveredFiles.size());
        nextFiles.reserve(discoveredFiles.size());

        for (const DiscoveredFile &item : discoveredFiles) {
            nextFiles.append(item.path);
            nextMeta.insert(item.path, item.meta);

            const auto prevIt = previousMeta.constFind(item.path);
            const bool unchanged = (prevIt != previousMeta.constEnd())
                && (prevIt.value().size == item.meta.size)
                && (prevIt.value().lastModified == item.meta.lastModified);

            if (!unchanged) {
                filesToIndex.append(item.path);
            }
        }

        QVector<CodeSnippet> retainedSymbols;
        retainedSymbols.reserve(previousSymbols.size());
        for (const CodeSnippet &snippet : previousSymbols) {
            if (!currentPaths.contains(snippet.filePath)) {
                continue; // Deleted file
            }
            if (filesToIndex.contains(snippet.filePath)) {
                continue; // Modified file; will be re-indexed
            }
            retainedSymbols.append(snippet);
        }

        const int totalToIndex = filesToIndex.size();
        int processedFiles = 0;
        QVector<CodeSnippet> newlyIndexedSymbols;

        for (const QString &filePath : filesToIndex) {
            if (!m_isIndexing.load()) {
                break;
            }

            indexFile(filePath, nextMeta.value(filePath), newlyIndexedSymbols);
            processedFiles++;

            if (processedFiles % kProgressEmitInterval == 0 || processedFiles == totalToIndex) {
                const int percent = (totalToIndex == 0) ? 100 : (processedFiles * 100) / totalToIndex;
                emit indexingProgress(percent, i18n("Indexing: %1/%2 changed files", processedFiles, totalToIndex));
            }
        }

        const bool completedCleanly = m_isIndexing.load();
        if (!completedCleanly) {
            emit indexingCompleted(false);
            return;
        }

        QVector<CodeSnippet> finalSymbols = std::move(retainedSymbols);
        finalSymbols.reserve(finalSymbols.size() + newlyIndexedSymbols.size());
        for (CodeSnippet &snippet : newlyIndexedSymbols) {
            finalSymbols.append(std::move(snippet));
        }

        {
            QMutexLocker locker(&m_mutex);
            m_files = nextFiles;
            m_fileMeta = nextMeta;
            m_symbols = finalSymbols;
        }

        saveCache(rootPath, nextFiles, nextMeta, finalSymbols);

        emit indexingCompleted(true);
        emit indexUpdated();
    });
}

void CodebaseIndexer::cancelIndexing()
{
    m_isIndexing.store(false);
}

void CodebaseIndexer::indexFile(const QString &filePath, const IndexedFileMeta &meta, QVector<CodeSnippet> &outSymbols) const
{
    Q_UNUSED(meta);
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }

    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    const QString content = in.readAll();
    file.close();

    parseFileForSymbols(filePath, content, outSymbols);
}

void CodebaseIndexer::parseFileForSymbols(const QString &filePath, const QString &content, QVector<CodeSnippet> &outSymbols) const
{
    const QStringList lines = content.split(QLatin1Char('\n'));

    static const QRegularExpression functionPattern(
        QStringLiteral(R"((?:function|def|fn|auto|void|int|bool|string|const|static)\s+(\w+)\s*\([^)]*\)\s*(?:const)?\s*\{?)"));
    static const QRegularExpression classPattern(
        QStringLiteral(R"((?:class|struct|interface)\s+(\w+))"));
    static const QRegularExpression variablePattern(
        QStringLiteral(R"((?:let|var|const|auto|int|bool|string)\s+(\w+)\s*[=;])"));

    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines[i].trimmed();

        const QRegularExpressionMatch functionMatch = functionPattern.match(line);
        if (functionMatch.hasMatch()) {
            CodeSnippet snippet;
            snippet.filePath = filePath;
            snippet.lineNumber = i + 1;
            snippet.content = line;
            snippet.symbolName = functionMatch.captured(1);
            snippet.symbolType = QStringLiteral("function");
            outSymbols.append(snippet);
        }

        const QRegularExpressionMatch classMatch = classPattern.match(line);
        if (classMatch.hasMatch()) {
            CodeSnippet snippet;
            snippet.filePath = filePath;
            snippet.lineNumber = i + 1;
            snippet.content = line;
            snippet.symbolName = classMatch.captured(1);
            snippet.symbolType = QStringLiteral("class");
            outSymbols.append(snippet);
        }

        const QRegularExpressionMatch varMatch = variablePattern.match(line);
        if (varMatch.hasMatch()) {
            CodeSnippet snippet;
            snippet.filePath = filePath;
            snippet.lineNumber = i + 1;
            snippet.content = line;
            snippet.symbolName = varMatch.captured(1);
            snippet.symbolType = QStringLiteral("variable");
            outSymbols.append(snippet);
        }
    }
}

QStringList CodebaseIndexer::supportedExtensions() const
{
    return QStringList{
        QStringLiteral("*.cpp"), QStringLiteral("*.h"), QStringLiteral("*.hpp"),
        QStringLiteral("*.c"), QStringLiteral("*.cc"), QStringLiteral("*.cxx"),
        QStringLiteral("*.py"), QStringLiteral("*.pyi"),
        QStringLiteral("*.js"), QStringLiteral("*.ts"), QStringLiteral("*.tsx"),
        QStringLiteral("*.jsx"), QStringLiteral("*.mjs"),
        QStringLiteral("*.rs"), QStringLiteral("*.go"), QStringLiteral("*.java"),
        QStringLiteral("*.kt"), QStringLiteral("*.kts"), QStringLiteral("*.swift"),
        QStringLiteral("*.rb"), QStringLiteral("*.php"), QStringLiteral("*.cs"),
        QStringLiteral("*.scala"), QStringLiteral("*.lua"), QStringLiteral("*.pl"),
        QStringLiteral("*.pm"), QStringLiteral("*.sh"), QStringLiteral("*.bash"),
        QStringLiteral("*.yaml"), QStringLiteral("*.yml"), QStringLiteral("*.json"),
        QStringLiteral("*.xml"), QStringLiteral("*.toml"), QStringLiteral("*.md"),
        QStringLiteral("*.txt")
    };
}

QStringList CodebaseIndexer::skippedDirectories() const
{
    return QStringList{
        QStringLiteral(".git"),
        QStringLiteral("build"),
        QStringLiteral("node_modules"),
        QStringLiteral("dist"),
        QStringLiteral("target"),
        QStringLiteral(".venv"),
        QStringLiteral("__pycache__"),
        QStringLiteral(".cache")
    };
}

QVector<CodeSnippet> CodebaseIndexer::searchSymbols(const QString &query) const
{
    const QString lowerQuery = query.toLower();
    return searchByPredicate(query, [&lowerQuery](const CodeSnippet &snippet) {
        return snippet.symbolName.toLower().contains(lowerQuery);
    });
}

QVector<CodeSnippet> CodebaseIndexer::searchContent(const QString &query) const
{
    const QString lowerQuery = query.toLower();
    return searchByPredicate(query, [&lowerQuery](const CodeSnippet &snippet) {
        return snippet.content.toLower().contains(lowerQuery);
    });
}

QVector<CodeSnippet> CodebaseIndexer::searchByPredicate(const QString &query, std::function<bool(const CodeSnippet &)> predicate) const
{
    Q_UNUSED(query);
    QMutexLocker locker(&m_mutex);
    QVector<CodeSnippet> results;

    for (const CodeSnippet &snippet : m_symbols) {
        if (predicate(snippet)) {
            results.append(snippet);
        }
    }

    return results;
}

QVector<QString> CodebaseIndexer::listFiles() const
{
    QMutexLocker locker(&m_mutex);
    QVector<QString> result;
    result.reserve(m_files.size());
    for (const QString &file : m_files) {
        result.append(file);
    }
    return result;
}
