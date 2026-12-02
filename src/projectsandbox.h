#ifndef PROJECTSANDBOX_H
#define PROJECTSANDBOX_H

#include <QObject>
#include <QPointer>
#include <QString>
#include <KTextEditor/MainWindow>

class ProjectSandbox : public QObject
{
    Q_OBJECT

public:
    explicit ProjectSandbox(QObject *parent = nullptr);

    void setMainWindow(KTextEditor::MainWindow *mainWindow);
    KTextEditor::MainWindow *mainWindow() const;

    QString projectRoot() const;

    bool resolveExistingPath(const QString &inputPath, QString *resolvedOut = nullptr) const;
    bool resolveNewPath(const QString &inputPath, QString *resolvedOut = nullptr) const;

private:
    static QString resolveRootFromWindow(KTextEditor::MainWindow *mainWindow);
    static bool isWithinRoot(const QString &canonicalRoot, const QString &canonicalTarget);

    QPointer<KTextEditor::MainWindow> m_mainWindow;
};

#endif // PROJECTSANDBOX_H
