#ifndef INPUTBAR_H
#define INPUTBAR_H

#include <QWidget>
#include <QTextEdit>
#include <QTextCursor>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QComboBox>
#include <QString>
#include <QDir>
#include <QLabel>
#include <QTimer>

#include "literatureselection.h"

class FileMentionPopup;
class AgentLoop;

class InputBar : public QWidget
{
    Q_OBJECT

public:
    explicit InputBar(QWidget *parent = nullptr);
    ~InputBar() override;

    QString text() const { return m_inputEdit->toPlainText(); }
    void clear() { m_inputEdit->clear(); }
    void setText(const QString &text) { m_inputEdit->setPlainText(text); m_inputEdit->moveCursor(QTextCursor::End); m_inputEdit->setFocus(); }
    void setEnabled(bool enabled) { m_inputEdit->setEnabled(enabled); m_sendButton->setEnabled(enabled); }
    
    void setModels(const QStringList &models);
    QString currentModel() const { return m_modelCombo->currentText(); }
    void setCurrentModel(const QString &model) { 
        if (m_modelCombo->findText(model) >= 0) {
            m_modelCombo->setCurrentText(model);
        }
    }
    int findModel(const QString &model) { return m_modelCombo->findText(model); }
    void setCurrentModelIndex(int index) { if (index >= 0 && index < m_modelCombo->count()) m_modelCombo->setCurrentIndex(index); }
    void setRunningState(bool running);
    void setSystemPrompt(const QString &prompt);
    void setDoclingEnabled(bool enabled);
    QString currentProfile() const { return m_profileCombo->currentText(); }
    QSize minimumSizeHint() const override;
    QSize sizeHint() const override;
    void setAgentLoop(AgentLoop *agentLoop) { m_agentLoop = agentLoop; }
    void showErrorWithRetry(const QString &error);

    /**
     * @brief Shows which papers the agent currently treats as source material.
     *
     * Without this the popup's Accept button gives no feedback at all: the
     * selection would silently change what the agent reads and the user would
     * have no way to tell whether it took effect. The chips are display-only;
     * the authoritative list lives in the conversation thread.
     */
    void setLiteratureSelection(const LiteratureSelection &selection);
    LiteratureSelection literatureSelection() const { return m_literatureSelection; }

signals:
    void sendMessage(const QString &message);
    void stopRequested();
    void modelChanged(const QString &model);
    void systemPromptChanged(const QString &prompt);
    void retryRequested();
    void literatureRequested();

    /**
     * @brief Emitted when the user removes a paper from the selection chips.
     *
     * The selection itself is owned by the conversation, so the input bar only
     * reports the request and leaves changing it to the panel.
     */
    void literatureRemoveRequested(qint64 documentId);

private slots:
    void onSendClicked();
    void onReturnPressed();
    void onTextChanged();
    void onProfileChanged(int index);
    void updateLoadingIndicator();

private:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void showAutocompletePopup(int atIndex);
    void findFilesRecursive(const QDir &dir, const QString &prefix, QStringList &result, int depth);
    void insertFilePath(const QString &filePath);

    // Rebuilds the chip row from m_literatureSelection. Hidden entirely when
    // nothing is selected, so the input keeps its compact default height.
    void rebuildLiteratureChips();
    // Height the chip row contributes, 0 when it is hidden.
    int literatureChipHeight() const;
    
    QTextEdit *m_inputEdit;
    QPushButton *m_literatureButton;
    QPushButton *m_sendButton;
    QPushButton *m_retryButton;
    QComboBox *m_modelCombo;
    QComboBox *m_profileCombo;
    FileMentionPopup *m_filePopup = nullptr;
    AgentLoop *m_agentLoop = nullptr;
    QLabel *m_loadingIndicator;
    QTimer *m_loadingTimer;
    QWidget *m_literatureChipRow = nullptr;
    QHBoxLayout *m_literatureChipLayout = nullptr;
    LiteratureSelection m_literatureSelection;
    bool m_isRunning;
    bool m_doclingEnabled = false;
    int m_loadingDotCount;
    bool m_retryVisible;
    QString m_systemPrompt;
    QStringList m_availableTools = {"edit_file", "write_file", "grep", "terminal", "web_search", "url_fetch", "diagnostics", "find_path", "list_directory", "create_directory"};
};

#endif
