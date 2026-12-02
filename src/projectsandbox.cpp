#include "projectsandbox.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>
#include <QUrl>
#include <KTextEditor/Application>
#include <KTextEditor/Document>
#include <KTextEditor/Editor>
#include <KTextEditor/View>
#include <KTextEditor/Plugin>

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

QString ProjectSandbox::resolveRootFromWindow(KTextEditor::MainWindow *mainWindow)
{
    QString candidate;

    if (auto *editor = KTextEditor::Editor::instance()) {
        if (auto *app = editor->application()) {
            if (QObject *projectPlugin = app->plugin(QStringLiteral("kateprojectplugin"))) {
                QObject *activeProject = nullptr;
                QMetaObject::invokeMethod(
                    projectPlugin,
                    "activeProject",
                    Qt::DirectConnection,
                    Q_RETURN_ARG(QObject *, activeProject));
                if (activeProject) {
                    const QString baseDir = activeProject->property("baseDir").toString();
                    if (!baseDir.isEmpty() && QDir(baseDir).exists()) {
                        candidate = baseDir;
                    }
                }
            }
        }
    }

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

        if (!QCoreApplication::instance() || QThread::currentThread() == QCoreApplication::instance()->thread()) {
            fetchActiveDocDir();
        } else {
            QMetaObject::invokeMethod(mainWindow, fetchActiveDocDir, Qt::BlockingQueuedConnection);
        }

        if (!docDir.isEmpty()) {
            candidate = docDir;
        }
    }

    if (candidate.isEmpty()) {
        candidate = QDir::currentPath();
    }

    const QString canonical = QDir(candidate).canonicalPath();
    return canonical.isEmpty() ? QString() : canonical;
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
    if (canonicalTarget == canonicalRoot) {
        return true;
    }
    const QString prefix = canonicalRoot.endsWith(QLatin1Char('/'))
        ? canonicalRoot
        : (canonicalRoot + QLatin1Char('/'));
    return canonicalTarget.startsWith(prefix);
}

bool ProjectSandbox::resolveExistingPath(const QString &inputPath, QString *resolvedOut) const
{
    const QString canonicalRoot = projectRoot();
    const QString trimmed = inputPath.trimmed();
    if (canonicalRoot.isEmpty() || trimmed.isEmpty()) {
        return false;
    }

    const QString combined = QDir::isAbsolutePath(trimmed)
        ? trimmed
        : QDir(canonicalRoot).filePath(trimmed);

    const QString canonicalTarget = QFileInfo(combined).canonicalFilePath();
    if (!isWithinRoot(canonicalRoot, canonicalTarget)) {
        return false;
    }

    if (resolvedOut) {
        *resolvedOut = canonicalTarget;
    }
    return true;
}

bool ProjectSandbox::resolveNewPath(const QString &inputPath, QString *resolvedOut) const
{
    const QString canonicalRoot = projectRoot();
    const QString trimmed = inputPath.trimmed();
    if (canonicalRoot.isEmpty() || trimmed.isEmpty()) {
        return false;
    }

    const QString combined = QDir::isAbsolutePath(trimmed)
        ? trimmed
        : QDir(canonicalRoot).filePath(trimmed);

    const QFileInfo info(combined);
    const QString canonicalParent = info.absoluteDir().canonicalPath();
    const QString fileName = info.fileName();
    if (fileName.isEmpty() || fileName == QLatin1String(".") || fileName == QLatin1String("..")) {
        return false;
    }

    const QString candidate = QDir(canonicalParent).filePath(fileName);
    if (!isWithinRoot(canonicalRoot, candidate)) {
        return false;
    }

    if (resolvedOut) {
        *resolvedOut = candidate;
    }
    return true;
}
