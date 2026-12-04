#include "projectsandbox.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMetaMethod>
#include <QMetaObject>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/View>
#include <KTextEditor/Plugin>

namespace {

// KateProjectPlugin::projectBaseDirForDocument() is the only project lookup the
// plugin offers that works without a project tool view. Asking for a method the
// running Kate does not have would spam qWarning, so check the signature first.
// Matching on the name alone keeps this tolerant of parameter spelling changes
// (e.g. a const-qualified document pointer).
bool hasInvokableMethod(const QObject *object, const char *name)
{
    const QMetaObject *metaObject = object->metaObject();
    for (int index = metaObject->methodOffset(); index < metaObject->methodCount(); ++index) {
        if (metaObject->method(index).name() == name) {
            return true;
        }
    }
    return false;
}

QString projectBaseDirForDocument(QObject *projectPlugin, KTextEditor::Document *document)
{
    if (!projectPlugin || !document || !hasInvokableMethod(projectPlugin, "projectBaseDirForDocument")) {
        return QString();
    }

    QString baseDir;
    QMetaObject::invokeMethod(projectPlugin, "projectBaseDirForDocument",
                              Qt::DirectConnection,
                              Q_RETURN_ARG(QString, baseDir),
                              Q_ARG(KTextEditor::Document *, document));
    return baseDir;
}

} // namespace

ProjectSandbox::ProjectSandbox(QObject *parent)
    : QObject(parent)
{
}

void ProjectSandbox::setMainWindow(KTextEditor::MainWindow *mainWindow)
{
    m_mainWindow = mainWindow;
}

KTextEditor::MainWindow *ProjectSandbox::mainWindow() const
{
    return m_mainWindow.data();
}

// Turn any candidate directory into an absolute canonical path. Falls back to
// the deepest *existing* ancestor for paths that do not exist (yet), so a stale
// or about-to-be-created root does not silently collapse to an empty string,
// which used to make every resolve*() call report "outside the project".
QString ProjectSandbox::canonicalRootFor(const QString &candidate)
{
    const QString cleaned = QDir::cleanPath(candidate.trimmed());
    if (cleaned.isEmpty()) {
        return QString();
    }

    const QString canonical = QDir(cleaned).canonicalPath();
    if (!canonical.isEmpty()) {
        return canonical;
    }

    // canonicalPath() gave up on a non-existent path; canonicalise the nearest
    // existing ancestor and re-append the remaining segments.
    QStringList pending;
    QString probe = cleaned;
    while (!probe.isEmpty()) {
        const QString canonicalProbe = QDir(probe).canonicalPath();
        if (!canonicalProbe.isEmpty()) {
            if (pending.isEmpty()) {
                return canonicalProbe;
            }
            QString rebuilt = canonicalProbe;
            for (auto it = pending.crbegin(); it != pending.crend(); ++it) {
                rebuilt = QDir(rebuilt).filePath(*it);
            }
            return QDir::cleanPath(rebuilt);
        }
        const QString fileName = QFileInfo(probe).fileName();
        const QString parent = QFileInfo(probe).absolutePath();
        if (fileName.isEmpty() || parent == probe) {
            break;
        }
        pending.append(fileName);
        probe = parent;
    }

    return QString();
}

QString ProjectSandbox::resolveRootFromWindow(KTextEditor::MainWindow *mainWindow)
{
    QString candidate;

    auto *editor = KTextEditor::Editor::instance();
    auto *app = editor ? editor->application() : nullptr;

    // The Kate project plugin instantiates one view object per main window; that
    // view is the only place that knows the *active* project. KateProjectPlugin
    // itself only exposes a list of projects plus projectBaseDirForDocument().
    // Both properties are called "projectBaseDir" -- not "baseDir", which only
    // exists on the KateProject class itself.
    QObject *projectPlugin = app ? app->plugin(QStringLiteral("kateprojectplugin")) : nullptr;
    QObject *projectView = nullptr;
    if (projectPlugin) {
        const auto viewObjects = projectPlugin->findChildren<QObject *>();
        for (QObject *viewObject : viewObjects) {
            const QMetaObject *metaObject = viewObject->metaObject();
            if (metaObject->indexOfProperty("projectBaseDir") < 0
                && metaObject->indexOfProperty("allProjectsCommonBaseDir") < 0) {
                continue;
            }
            // Prefer the view that belongs to our own main window.
            if (mainWindow && viewObject->parent() == mainWindow) {
                projectView = viewObject;
                break;
            }
            if (!projectView) {
                projectView = viewObject;
            }
        }
    }

    auto projectBaseDirOf = [](QObject *object) -> QString {
        if (!object) {
            return QString();
        }
        const QString baseDir = object->property("projectBaseDir").toString();
        if (baseDir.isEmpty()) {
            return QString();
        }
        const QString canonicalBase = canonicalRootFor(baseDir);
        return QDir(canonicalBase).exists() ? canonicalBase : QString();
    };

    candidate = projectBaseDirOf(projectView);

    // Fall back to the per-document lookup, which also works when no project
    // tool view exists for this window.
    if (candidate.isEmpty() && mainWindow) {
        auto fetchActiveDoc = [&]() -> KTextEditor::Document * {
            if (auto *view = mainWindow->activeView()) {
                return view->document();
            }
            return nullptr;
        };

        KTextEditor::Document *document = nullptr;
        if (!QCoreApplication::instance()
            || QThread::currentThread() == QCoreApplication::instance()->thread()) {
            document = fetchActiveDoc();
        } else {
            QMetaObject::invokeMethod(mainWindow, [&]() { document = fetchActiveDoc(); },
                                      Qt::BlockingQueuedConnection);
        }

        if (document) {
            const QUrl url = document->url();
            if (url.isLocalFile()) {
                candidate = canonicalRootFor(projectBaseDirForDocument(projectPlugin, document));
            }
        }
    }

    // Same document-based fallback as above, for when the project plugin is not
    // installed at all: use the directory of the active document.
    if (candidate.isEmpty() && mainWindow) {
        QString docDir;
        auto fetchActiveDocDir = [&]() {
            if (auto *view = mainWindow->activeView()) {
                if (auto *doc = view->document()) {
                    const QUrl url = doc->url();
                    if (url.isLocalFile()) {
                        docDir = QFileInfo(url.toLocalFile()).absolutePath();
                    }
                }
            }
        };

        if (!QCoreApplication::instance()
            || QThread::currentThread() == QCoreApplication::instance()->thread()) {
            fetchActiveDocDir();
        } else {
            QMetaObject::invokeMethod(mainWindow, fetchActiveDocDir, Qt::BlockingQueuedConnection);
        }

        candidate = canonicalRootFor(docDir);
    }

    if (candidate.isEmpty()) {
        candidate = canonicalRootFor(QDir::currentPath());
    }

    return candidate;
}

QString ProjectSandbox::projectRoot() const
{
    return resolveRootFromWindow(m_mainWindow.data());
}

bool ProjectSandbox::isWithinRoot(const QString &canonicalRoot, const QString &canonicalTarget)
{
    if (canonicalRoot.isEmpty() || canonicalTarget.isEmpty()) {
        return false;
    }

    // Clean both sides: callers pass a canonical root but the target may be a
    // joined/relative path. A trailing "/.", "/.." or duplicate separator used
    // to slip past the prefix comparison as a false negative.
    const QString root = QDir::cleanPath(canonicalRoot);
    const QString target = QDir::cleanPath(canonicalTarget);

    if (target == root) {
        return true;
    }

    if (root == QLatin1String("/")) {
        return true;    // every absolute path is below the filesystem root
    }

    // Case-insensitive comparison only where the filesystem is.
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif

    if (target.size() <= root.size() || !target.startsWith(root, cs)) {
        return false;
    }

    // Real containment needs the separator; "/home/user/project2" must not
    // count as being inside "/home/user/project".
    return target.at(root.size()) == QLatin1Char('/');
}

bool ProjectSandbox::resolveAgainstRoot(const QString &canonicalRoot, const QString &inputPath,
                                       bool allowMissingTail, QString *resolvedOut)
{
    if (canonicalRoot.isEmpty()) {
        return false;
    }

    const QString trimmed = inputPath.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }

    const QString combined = QDir::isAbsolutePath(trimmed)
        ? QDir::cleanPath(trimmed)
        : QDir::cleanPath(QDir(canonicalRoot).filePath(trimmed));

    if (combined.isEmpty()) {
        return false;
    }

    // resolveExistingPath(): the whole path must exist and canonicalise.
    // resolveNewPath(): only the parent must exist; the last segment may not.
    if (!allowMissingTail) {
        const QString canonicalTarget = QFileInfo(combined).canonicalFilePath();
        if (!isWithinRoot(canonicalRoot, canonicalTarget)) {
            return false;
        }
        if (resolvedOut) {
            *resolvedOut = canonicalTarget;
        }
        return true;
    }

    const QFileInfo info(combined);
    const QString fileName = info.fileName();
    if (fileName.isEmpty() || fileName == QLatin1String(".") || fileName == QLatin1String("..")) {
        return false;
    }

    // Canonicalise only the parent directory. The old code also required the
    // parent to exist, which made every create-into-a-new-directory call fail.
    const QString canonicalParent = QDir(info.absolutePath()).canonicalPath();
    if (canonicalParent.isEmpty()) {
        return false;
    }

    const QString candidate = QDir::cleanPath(QDir(canonicalParent).filePath(fileName));
    if (!isWithinRoot(canonicalRoot, candidate)) {
        return false;
    }

    if (resolvedOut) {
        *resolvedOut = candidate;
    }
    return true;
}

bool ProjectSandbox::resolveExistingPath(const QString &inputPath, QString *resolvedOut) const
{
    return resolveAgainstRoot(projectRoot(), inputPath, false, resolvedOut);
}

bool ProjectSandbox::resolveNewPath(const QString &inputPath, QString *resolvedOut) const
{
    return resolveAgainstRoot(projectRoot(), inputPath, true, resolvedOut);
}
