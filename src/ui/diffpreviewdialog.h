#ifndef DIFFPREVIEWDIALOG_H
#define DIFFPREVIEWDIALOG_H

#include <QDialog>
#include <QTextEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QScrollBar>
#include <QSplitter>
#include <QStringList>

class DiffPreviewDialog : public QDialog
{
    Q_OBJECT

public:
    explicit DiffPreviewDialog(const QString &filePath,
                               const QString &original,
                               const QString &modified,
                               QWidget *parent = nullptr);
    ~DiffPreviewDialog() override = default;

signals:
    void accepted();
    void rejected();

private slots:
    void onOriginalScrollChanged(int value);
    void onModifiedScrollChanged(int value);
    void onAcceptClicked();
    void onRejectClicked();
    void onAcceptAllClicked();

private:
    void setupUi();
    void populateDiffViews();
    QString escapeHtml(const QString &text) const;

    QString m_filePath;
    QString m_originalText;
    QString m_modifiedText;

    QTextEdit *m_originalEdit = nullptr;
    QTextEdit *m_modifiedEdit = nullptr;
    QScrollBar *m_originalScroll = nullptr;
    QScrollBar *m_modifiedScroll = nullptr;

    QLabel *m_headerLabel = nullptr;
    QPushButton *m_acceptButton = nullptr;
    QPushButton *m_rejectButton = nullptr;
    QPushButton *m_acceptAllButton = nullptr;

    QVBoxLayout *m_mainLayout = nullptr;
    QHBoxLayout *m_buttonsLayout = nullptr;
    bool m_syncingScroll = false;
};

#endif // DIFFPREVIEWDIALOG_H
