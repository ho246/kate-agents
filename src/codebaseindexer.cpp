#include "codebaseindexer.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QStringConverter>
#include <QTextStream>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <KLocalizedString>

namespace {
constexpr qint64 kMaxFileSizeBytes = 4 * 1024 * 1024; // 4 MiB
constexpr int kProgressEmitInterval = 25;
constexpr int kContentContextLines = 2;
constexpr quint64 kIndexMagic = 0x4B41544549445831ULL; // "KATEIDX1"
// Bumped from 1: the symbol parser changed, so old caches hold an incomplete
// symbol set (they were written by the regex that could not see qualified
// definitions). Rejecting them forces a rebuild instead of silently serving
// an index that cannot answer queries for symbols it never recorded.
constexpr quint32 kIndexVersion = 2;

// Control-flow keywords that look like calls but are not symbols. Without this
// guard the call-site pattern below indexes `if`, `for`, `return`, ... as
// functions.
bool isControlKeyword(const QString &word)
{
    static const QSet<QString> keywords = {
        QStringLiteral("if"), QStringLiteral("else"), QStringLiteral("for"),
        QStringLiteral("foreach"), QStringLiteral("Q_FOREACH"),
        QStringLiteral("while"), QStringLiteral("do"), QStringLiteral("switch"),
        QStringLiteral("case"), QStringLiteral("return"), QStringLiteral("catch"),
        QStringLiteral("sizeof"), QStringLiteral("delete"), QStringLiteral("new"),
        QStringLiteral("throw"), QStringLiteral("using"), QStringLiteral("typedef"),
        QStringLiteral("namespace"), QStringLiteral("template"), QStringLiteral("emit"),
        QStringLiteral("connect"), QStringLiteral("disconnect"), QStringLiteral("assert"),
        QStringLiteral("Q_ASSERT"), QStringLiteral("Q_UNUSED"), QStringLiteral("Q_OBJECT"),
    };
    return keywords.contains(word);
}

// Strip the leading comment/decorator junk so `// void foo();` or
// `    /* class Bar */` do not register as declarations.
QString stripLeadingNoise(const QString &line)
{
    QString out = line.trimmed();
    static const QRegularExpression decoration(
        QStringLiteral(R"(^(?:#\s*(?:define|undef)\s+|\[[^\]]*\]\s*|@\w+\s*|//+\s*|/\*+\s*|\*+\s*))"));
    for (int guard = 0; guard < 4; ++guard) {
        const QRegularExpressionMatch match = decoration.match(out);
        if (!match.hasMatch() || match.capturedLength() == 0) {
            break;
        }
        out = out.mid(match.capturedLength()).trimmed();
    }
    return out;
}

} // namespace

CodebaseIndexer::CodebaseIndexer(QObject *parent)
    : QObject(parent)
{
}

CodebaseIndexer::~CodebaseIndexer()
{
    // The indexing lambda captures `this`; without waiting the worker would
    // touch a destroyed object during shutdown.
    m_isIndexing.store(false);
    if (m_indexingFuture.isRunning()) {
        m_indexingFuture.waitForFinished();
    }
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

    {
        QMutexLocker locker(&m_mutex);
        if (m_projectPath != normalizedPath) {
            m_projectPath = normalizedPath;
            m_files.clear();
            m_symbols.clear();
            m_fileMeta.clear();
        }
    }

    if (normalizedPath.isEmpty()) {
        m_scanCompleted.store(false);
        return;
    }

    // The cache is the only source of symbols for this path, so the index is
    // only usable if the load actually succeeded.
    const bool loadedFromCache = loadCache(normalizedPath);
    m_scanCompleted.store(loadedFromCache);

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

bool CodebaseIndexer::needsRescan() const
{
    QMutexLocker locker(&m_mutex);
    if (m_projectPath.isEmpty() || m_fileMeta.isEmpty()) {
        return !m_symbols.isEmpty() || !m_files.isEmpty();
    }

    // The scan's freshness model is per-file mtime+size. Reuse the exact same
    // comparison as startIndexing() (changed size or mtime => file is dirty),
    // and also treat deleted files as needing a rescan. Clock granularity on
    // some filesystems can give equal mtimes for edits within the same tick,
    // so a size change is the stronger signal; the scan itself is incremental
    // and cheap, so erring on the side of "rescan" is safe.
    const QStringList extensions = supportedExtensions();
    const QStringList ignored = skippedDirectories();
    QSet<QString> allowedSuffixes;
    allowedSuffixes.reserve(extensions.size());
    for (const QString &pattern : extensions) {
        allowedSuffixes.insert(pattern.mid(2).toLower());
    }

    QStringList dirQueue;
    dirQueue.append(m_projectPath);
    while (!dirQueue.isEmpty()) {
        const QString currentDirPath = dirQueue.takeFirst();
        QDir currentDir(currentDirPath);
        const QFileInfoList entries = currentDir.entryInfoList(
            QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        for (const QFileInfo &entry : entries) {
            if (entry.isDir()) {
                if (!ignored.contains(entry.fileName(), Qt::CaseInsensitive)) {
                    dirQueue.append(entry.absoluteFilePath());
                }
                continue;
            }
            if (!entry.isFile() || entry.size() > kMaxFileSizeBytes) {
                continue;
            }
            const QString suffix = entry.suffix().toLower();
            if (suffix.isEmpty() || !allowedSuffixes.contains(suffix)) {
                continue;
            }
            const QString absPath = entry.absoluteFilePath();
            const auto it = m_fileMeta.constFind(absPath);
            if (it == m_fileMeta.constEnd()) {
                return true; // New file
            }
            if (it.value().size != entry.size()
                || it.value().lastModified != entry.lastModified()) {
                return true; // Changed file
            }
        }
    }

    // Every discovered file matched the cache. A cached file that no longer
    // exists on disk also requires a rescan.
    for (auto it = m_fileMeta.constBegin(); it != m_fileMeta.constEnd(); ++it) {
        if (!QFileInfo::exists(it.key())) {
            return true;
        }
    }

    return false;
}

void CodebaseIndexer::markDirty(const QString &filePath)
{
    QMutexLocker locker(&m_mutex);
    m_fileMeta.remove(filePath);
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
                                          previousSymbols = std::move(previousSymbols)]() mutable -> void {
        auto resetIndexingFlag = qScopeGuard([this]() {
            m_isIndexing.store(false);
        });

        const QStringList filters = supportedExtensions();
        const QStringList ignoredDirs = skippedDirectories();

        // Build a suffix set once instead of looping over the pattern list for
        // every file (the previous per-file loop compared a bare suffix against
        // every pattern).
        QSet<QString> allowedSuffixes;
        allowedSuffixes.reserve(filters.size());
        for (const QString &pattern : filters) {
            allowedSuffixes.insert(pattern.mid(2).toLower());
        }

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
                if (suffix.isEmpty() || !allowedSuffixes.contains(suffix)) {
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
        QSet<QString> filesToIndexSet;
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
                filesToIndexSet.insert(item.path);
            }
        }

        QVector<CodeSnippet> retainedSymbols;
        retainedSymbols.reserve(previousSymbols.size());
        for (const CodeSnippet &snippet : previousSymbols) {
            if (!currentPaths.contains(snippet.filePath)) {
                continue; // Deleted file
            }
            if (filesToIndexSet.contains(snippet.filePath)) {
                continue; // Modified file; will be re-indexed
            }
            retainedSymbols.append(snippet);
        }

        // Publish the surviving symbols before re-parsing changed files, so a
        // cancelled or crashed run degrades to "a bit stale" instead of
        // "index empty until the very last file is done" / "old symbols for
        // files that no longer say that".
        {
            QMutexLocker locker(&m_mutex);
            m_files = nextFiles;
            m_fileMeta = nextMeta;
            m_symbols = retainedSymbols;
        }
        m_scanCompleted.store(true);
        emit indexUpdated();

        const int totalToIndex = filesToIndex.size();
        int processedFiles = 0;
        QVector<CodeSnippet> newlyIndexedSymbols;
        newlyIndexedSymbols.reserve(retainedSymbols.size() / 4 + 64);

        QVector<CodeSnippet> publishedSymbols = retainedSymbols;
        for (const QString &filePath : filesToIndex) {
            if (!m_isIndexing.load()) {
                break;
            }

            indexFile(filePath, nextMeta.value(filePath), newlyIndexedSymbols);
            processedFiles++;

            if (processedFiles % kProgressEmitInterval == 0 || processedFiles == totalToIndex) {
                // Republish incrementally so long running scans become
                // progressively searchable rather than all-or-nothing.
                {
                    QMutexLocker locker(&m_mutex);
                    m_symbols = publishedSymbols + newlyIndexedSymbols;
                }
                const int percent = (totalToIndex == 0) ? 100 : (processedFiles * 100) / totalToIndex;
                emit indexingProgress(percent, i18n("Indexing: %1/%2 changed files", processedFiles, totalToIndex));
                emit indexUpdated();
            }
        }

        QVector<CodeSnippet> finalSymbols = std::move(publishedSymbols);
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
        m_scanCompleted.store(true);

        const bool completedCleanly = m_isIndexing.load();
        if (completedCleanly) {
            saveCache(rootPath, nextFiles, nextMeta, finalSymbols);
        }

        emit indexingCompleted(completedCleanly);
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

    // A declaration/definition head. Unlike the previous version this does not
    // restrict the return type to a hand-written keyword list and does not
    // require `name(` to be the first tokens on the line, which is what made
    // `void CodebaseIndexer::setProjectPath(...)`, `QString toolTitle() const`
    // and every template/pointer return type invisible to the index:
    //
    //   group 1: the return type / qualifier prefix, may be empty
    //   group 2: the symbol name we care about (qualified name allowed)
    // The prefix repetition is bounded ({0,8}) so a long non-matching line
    // cannot trigger runaway backtracking.
    static const QRegularExpression declPattern(QStringLiteral(
        R"(^\s*((?:[\w:~<>\[\],*&]+\s+){0,8})(~?[A-Za-z_]\w*(?:::[~A-Za-z_]\w*)*)\s*\()"));

    // `operator==`, `operator()`, conversion operators.
    static const QRegularExpression operatorPattern(QStringLiteral(
        R"(^\s*[\w:~<>\[\],*&\s]*\boperator\s*([^\s(]{1,8})\s*\()"));

    static const QRegularExpression typePattern(QStringLiteral(
        R"(^\s*(?:template\s*<[^>]*>\s*)?(class|struct|union|interface|protocol|enum(?:\s+class)?|namespace|trait|record)\s+([A-Za-z_]\w*))"));

    static const QRegularExpression cStyleTypePattern(QStringLiteral(
        R"(^\s*typedef\s+(?:struct|union|enum)?\s*\{?\s*([A-Za-z_]\w*))"));

    static const QRegularExpression macroPattern(QStringLiteral(
        R"(^\s*#\s*define\s+([A-Za-z_]\w*)\s*\()"));

    auto appendSnippet = [&outSymbols, &filePath](int lineIndex, const QString &line,
                                                 const QString &name, const QString &type) {
        if (name.isEmpty()) {
            return;
        }
        CodeSnippet snippet;
        snippet.filePath = filePath;
        snippet.lineNumber = lineIndex + 1;
        snippet.content = line.trimmed();
        snippet.symbolName = name;
        snippet.symbolType = type;
        outSymbols.append(snippet);
    };

    for (int i = 0; i < lines.size(); ++i) {
        const QString &rawLine = lines[i];

        // Preprocessor and comment handling must look at the raw line: the
        // noise stripper below removes the leading `#`, which would otherwise
        // make every `#define FOO(...)` invisible.
        const QRegularExpressionMatch macroMatch = macroPattern.match(rawLine);
        if (macroMatch.hasMatch()) {
            appendSnippet(i, rawLine, macroMatch.captured(1), QStringLiteral("macro"));
        }

        // Only consider lines that can plausibly declare something; this skips
        // the bulk of comment prose cheaply. `&`/`*`/`::` cover pointer,
        // reference and out-of-line member definitions.
        if (rawLine.isEmpty() || !(rawLine.contains(QLatin1Char('('))
                                   || rawLine.contains(QLatin1Char('{'))
                                   || rawLine.contains(QLatin1Char('=')))) {
            const QString stripped = stripLeadingNoise(rawLine);
            const QRegularExpressionMatch typeMatch = typePattern.match(stripped);
            if (typeMatch.hasMatch()) {
                appendSnippet(i, rawLine, typeMatch.captured(2), QStringLiteral("type"));
            }
            continue;
        }

        const QString line = stripLeadingNoise(rawLine);
        if (line.isEmpty()) {
            continue;
        }

        bool matchedDeclaration = false;

        const QRegularExpressionMatch operatorMatch = operatorPattern.match(line);
        if (operatorMatch.hasMatch()) {
            appendSnippet(i, line, QStringLiteral("operator") + operatorMatch.captured(1),
                          QStringLiteral("function"));
            matchedDeclaration = true;
        }

        if (!matchedDeclaration) {
            const QRegularExpressionMatch declMatch = declPattern.match(line);
            if (declMatch.hasMatch()) {
                // Drop the qualification: `Foo::bar` is indexed as `bar` plus
                // the qualified text stays visible in `content`, and `Foo` is
                // already indexed from its class declaration.
                const QString returnTypePrefix = declMatch.captured(1).trimmed();
                QString name = declMatch.captured(2);
                const int scopePos = name.lastIndexOf(QStringLiteral("::"));
                if (scopePos >= 0) {
                    name = name.mid(scopePos + 2);
                }
                name.remove(QLatin1Char('~'));

                // Without a return type and without a `Class::` qualifier the
                // line is a bare `something(...)` statement, i.e. a call site -
                // except for constructors, which are capitalised by convention
                // and are exactly what a symbol search is asked for.
                const bool hasReturnType = !returnTypePrefix.isEmpty();
                const bool isQualified = scopePos >= 0;
                const bool ctorLike = !name.isEmpty() && name.at(0).isUpper();
                const bool callLike = !hasReturnType && !isQualified && !ctorLike;

                if (!name.isEmpty() && !isControlKeyword(name) && !callLike) {
                    appendSnippet(i, line, name, QStringLiteral("function"));
                    matchedDeclaration = true;
                }
            }
        }

        const QRegularExpressionMatch typeMatch = typePattern.match(line);
        if (typeMatch.hasMatch()) {
            appendSnippet(i, line, typeMatch.captured(2), QStringLiteral("type"));
        }

        const QRegularExpressionMatch cStyleMatch = cStyleTypePattern.match(line);
        if (cStyleMatch.hasMatch()) {
            appendSnippet(i, line, cStyleMatch.captured(1), QStringLiteral("type"));
        }
    }
}

QStringList CodebaseIndexer::supportedExtensions() const
{
    return QStringList{
        QStringLiteral("*.cpp"), QStringLiteral("*.h"), QStringLiteral("*.hpp"),
        QStringLiteral("*.c"), QStringLiteral("*.cc"), QStringLiteral("*.cxx"),
        QStringLiteral("*.hxx"), QStringLiteral("*.inl"), QStringLiteral("*.ipp"),
        QStringLiteral("*.py"), QStringLiteral("*.pyi"),
        QStringLiteral("*.js"), QStringLiteral("*.ts"), QStringLiteral("*.tsx"),
        QStringLiteral("*.jsx"), QStringLiteral("*.mjs"), QStringLiteral("*.vue"),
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
        QStringLiteral(".svn"),
        QStringLiteral(".hg"),
        QStringLiteral("build"),
        QStringLiteral("node_modules"),
        QStringLiteral("dist"),
        QStringLiteral("target"),
        QStringLiteral(".venv"),
        QStringLiteral("venv"),
        QStringLiteral("__pycache__"),
        QStringLiteral(".cache"),
        QStringLiteral(".idea"),
        QStringLiteral(".vscode"),
    };
}

int CodebaseIndexer::scoreSymbolMatch(const QString &name, const QString &query)
{
    const QString lowerName = name.toLower();
    const QString lowerQuery = query.toLower();

    if (lowerName == lowerQuery) {
        return 1000;
    }
    if (lowerName.startsWith(lowerQuery)) {
        // Shorter names are the more specific match for a prefix query.
        return 800 - qMin(static_cast<int>(lowerName.size()), 200);
    }

    const int pos = lowerName.indexOf(lowerQuery);
    if (pos >= 0) {
        // Prefer word-boundary matches (`search` in `searchSymbols`) over
        // matches buried in the middle of an identifier.
        const bool boundary = pos == 0
            || !name.at(pos - 1).isLetterOrNumber();
        return (boundary ? 500 : 300) - qMin(pos, 100);
    }

    // camelCase / snake_case initials: `cs` -> `CodebaseSearch`,
    // `sst` -> `searchSymbolsTool`.
    QString initials;
    initials.reserve(name.size());
    bool startOfWord = true;
    for (const QChar ch : name) {
        if (ch == QLatin1Char('_') || ch == QLatin1Char(':') || ch.isSpace()) {
            startOfWord = true;
            continue;
        }
        if (startOfWord || ch.isUpper()) {
            initials.append(ch.toLower());
        }
        startOfWord = false;
    }
    if (!initials.isEmpty() && initials.contains(lowerQuery)) {
        return 200;
    }

    return -1;
}

QVector<CodeSnippet> CodebaseIndexer::searchSymbols(const QString &query, int limit) const
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    QVector<CodeSnippet> results = searchByPredicate([&trimmed](const CodeSnippet &snippet) {
        return scoreSymbolMatch(snippet.symbolName, trimmed) >= 0;
    });

    std::stable_sort(results.begin(), results.end(),
                     [&trimmed](const CodeSnippet &a, const CodeSnippet &b) {
        const int scoreA = scoreSymbolMatch(a.symbolName, trimmed);
        const int scoreB = scoreSymbolMatch(b.symbolName, trimmed);
        if (scoreA != scoreB) {
            return scoreA > scoreB;
        }
        if (a.symbolName.size() != b.symbolName.size()) {
            return a.symbolName.size() < b.symbolName.size();
        }
        return a.filePath < b.filePath;
    });

    if (limit > 0 && results.size() > limit) {
        results.resize(limit);
    }
    return results;
}

QVector<CodeSnippet> CodebaseIndexer::searchContent(const QString &query, int limit) const
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    // Content search must read the files, not the symbol table: the symbol
    // table only holds declaration lines, so searching it for arbitrary text
    // reported "no results" for text that plainly existed in the project.
    QStringList files;
    {
        QMutexLocker locker(&m_mutex);
        files = m_files;
    }

    QVector<CodeSnippet> results;
    const int maxResults = limit > 0 ? limit : 500;

    for (const QString &filePath : files) {
        if (results.size() >= maxResults) {
            break;
        }
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        QTextStream in(&file);
        in.setEncoding(QStringConverter::Utf8);

        QStringList lines;
        while (!in.atEnd()) {
            lines.append(in.readLine());
        }
        file.close();

        for (int i = 0; i < lines.size(); ++i) {
            if (!lines[i].contains(trimmed, Qt::CaseInsensitive)) {
                continue;
            }
            CodeSnippet snippet;
            snippet.filePath = filePath;
            snippet.lineNumber = i + 1;
            snippet.content = lines[i].trimmed();
            snippet.symbolType = QStringLiteral("content");

            // Attach surrounding context so a hit is actionable without a
            // follow-up read_file call.
            const int from = qMax(0, i - kContentContextLines);
            const int to = qMin(lines.size() - 1, i + kContentContextLines);
            if (from != i || to != i) {
                QStringList context;
                context.reserve(to - from + 1);
                for (int line = from; line <= to; ++line) {
                    context.append(lines[line]);
                }
                snippet.symbolName = lines[i].trimmed();
                snippet.content = context.join(QLatin1Char('\n'));
            }

            results.append(snippet);
            if (results.size() >= maxResults) {
                break;
            }
        }
    }

    return results;
}

QVector<CodeSnippet> CodebaseIndexer::searchByPredicate(std::function<bool(const CodeSnippet &)> predicate) const
{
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
