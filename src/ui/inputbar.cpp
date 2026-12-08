
#include "inputbar.h"
#include "filementionpopup.h"
#include "agentloop.h"
#include <KLocalizedString>
#include <QEvent>
#include <QKeyEvent>
#include <QDir>
#include <QMetaEnum>
#include <QAbstractTextDocumentLayout>
#include <QProcess>
#include <QTimer>
#include <QPainter>

InputBar::InputBar(QWidget *parent)
    : QWidget(parent)
    , m_isRunning(false)
    , m_retryVisible(false)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setMinimumWidth(0);
    
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(6);
    

    m_inputEdit = new QTextEdit(this);
    m_inputEdit->setPlaceholderText(i18n("Type a message... (@ for files) Enter sends the prompt"));
    m_inputEdit->setAcceptRichText(false);
    m_inputEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_inputEdit->setFrameStyle(QFrame::StyledPanel | QFrame::Plain);
    connect(m_inputEdit, &QTextEdit::textChanged, this, &InputBar::onTextChanged);

    // Chip row for the papers the agent currently treats as source material.
    // Sits above the editor and stays hidden until something is selected, so a
    // conversation that never uses literature looks exactly as before.
    m_literatureChipRow = new QWidget(this);
    m_literatureChipLayout = new QHBoxLayout(m_literatureChipRow);
    m_literatureChipLayout->setContentsMargins(0, 0, 0, 0);
    m_literatureChipLayout->setSpacing(4);
    m_literatureChipRow->setVisible(false);
    mainLayout->addWidget(m_literatureChipRow);

    mainLayout->addWidget(m_inputEdit, 1);
    

    QHBoxLayout *bottomRow = new QHBoxLayout();
    bottomRow->setSpacing(8);
    bottomRow->setContentsMargins(0, 4, 0, 0);
    

    m_modelCombo = new QComboBox(this);
    m_modelCombo->setMinimumWidth(100);
    m_modelCombo->setToolTip(i18n("Select model"));
    bottomRow->addWidget(m_modelCombo);
    

    m_profileCombo = new QComboBox(this);
    m_profileCombo->addItem(i18n("Write"));
    m_profileCombo->addItem(i18n("Ask"));
    m_profileCombo->addItem(i18n("Minimal"));
    connect(m_profileCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &InputBar::onProfileChanged);
    bottomRow->addWidget(m_profileCombo);
    
    bottomRow->addStretch();
    

    m_retryButton = new QPushButton(i18n("↻ Retry"), this);
    m_retryButton->setStyleSheet("QPushButton { background-color: #f39c12; color: white; border: none; padding: 6px 12px; border-radius: 4px; } QPushButton:hover { background-color: #e67e22; }");
    m_retryButton->setVisible(false);
    connect(m_retryButton, &QPushButton::clicked, this, &InputBar::retryRequested);
    bottomRow->addWidget(m_retryButton);
    

    m_literatureButton = new QPushButton(i18n("Literature"), this);
    m_literatureButton->setToolTip(i18n("Open Literature Management Dialog"));
    m_literatureButton->setStyleSheet("QPushButton { background-color: palette(button); color: palette(button-text); border: 1px solid palette(mid); border-radius: 4px; padding: 6px 12px; } QPushButton:hover { background-color: palette(light); } QPushButton:disabled { background-color: palette(mid); color: palette(midtext); }");
    m_literatureButton->setVisible(false);
    connect(m_literatureButton, &QPushButton::clicked, this, &InputBar::literatureRequested);
    bottomRow->addWidget(m_literatureButton);

    m_sendButton = new QPushButton(i18n("Send"), this);
    m_sendButton->setStyleSheet("QPushButton { background-color: palette(button); color: palette(button-text); border: 1px solid palette(mid); border-radius: 4px; padding: 6px 16px; font-weight: bold; } QPushButton:hover { background-color: palette(light); } QPushButton:disabled { background-color: palette(mid); color: palette(midtext); }");
    connect(m_sendButton, &QPushButton::clicked, this, &InputBar::onSendClicked);
    bottomRow->addWidget(m_sendButton);
    

    m_loadingIndicator = new QLabel(this);
    m_loadingIndicator->setFixedWidth(60);
    m_loadingIndicator->setAlignment(Qt::AlignCenter);
    m_loadingIndicator->setVisible(false);
    m_loadingTimer = new QTimer(this);
    m_loadingTimer->setInterval(150);
    connect(m_loadingTimer, &QTimer::timeout, this, &InputBar::updateLoadingIndicator);
    bottomRow->addWidget(m_loadingIndicator);
    
    mainLayout->addLayout(bottomRow);
    

    m_filePopup = new FileMentionPopup(this);
    // connect(m_filePopup, &FileMentionPopup::fileSelected, this, &InputBar::insertFilePath);
    m_filePopup->setInputEdit(m_inputEdit);
    m_inputEdit->installEventFilter(this);
    

    QString profile = m_profileCombo->currentText();
    AgentProfile profileEnum = stringToProfile(profile);
    m_systemPrompt = systemPromptForProfile(profileEnum);
    emit systemPromptChanged(m_systemPrompt);
}

InputBar::~InputBar() = default;

void InputBar::setModels(const QStringList &models)
{
    QString current = m_modelCombo->currentText();
    m_modelCombo->clear();
    m_modelCombo->addItems(models);
    if (models.contains(current)) {
        m_modelCombo->setCurrentText(current);
    }
}

void InputBar::onSendClicked()
{
    QString text = m_inputEdit->toPlainText().trimmed();
    if (!text.isEmpty() && !m_isRunning) {
        emit sendMessage(text);
    }
}

void InputBar::onTextChanged()
{
    bool hasText = !m_inputEdit->toPlainText().trimmed().isEmpty();
    m_sendButton->setEnabled(hasText && !m_isRunning);
    
    // Autocomplete functionality removed - using FileMentionPopup for @ mentions
    m_filePopup->hide();
}

void InputBar::setDoclingEnabled(bool enabled)
{
    m_doclingEnabled = enabled;
    m_literatureButton->setVisible(enabled && !m_isRunning);
}

void InputBar::setLiteratureSelection(const LiteratureSelection &selection)
{
    m_literatureSelection = selection;
    rebuildLiteratureChips();
}

void InputBar::rebuildLiteratureChips()
{
    if (!m_literatureChipRow || !m_literatureChipLayout) {
        return;
    }

    // Rebuild from scratch: the list is at most a handful of entries, and
    // diffing it in place would be more code than it saves.
    while (QLayoutItem *item = m_literatureChipLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->deleteLater();
        }
        delete item;
    }

    const QList<LiteratureSelectionEntry> entries = m_literatureSelection.entries();
    if (entries.isEmpty()) {
        m_literatureChipRow->setVisible(false);
        return;
    }

    auto *label = new QLabel(i18n("Literature:"), m_literatureChipRow);
    label->setToolTip(i18n("Papers the agent uses as source material for this chat"));
    m_literatureChipLayout->addWidget(label);

    for (const LiteratureSelectionEntry &entry : entries) {
        auto *chip = new QPushButton(m_literatureChipRow);
        chip->setToolTip(i18n("Remove \"%1\" from this chat", entry.displayText()));

        // A close glyph on the button itself keeps the chip a single click
        // target: removing and opening the popup are different gestures, and a
        // separate button per chip would crowd the row.
        chip->setText(QStringLiteral("%1 \u2715").arg(entry.displayText()));
        chip->setCursor(Qt::PointingHandCursor);
        chip->setStyleSheet(
            "QPushButton { background-color: palette(button); color: palette(button-text); "
            "border: 1px solid palette(mid); border-radius: 9px; padding: 2px 8px; } "
            "QPushButton:hover { background-color: palette(light); }");

        const qint64 documentId = entry.documentId;
        connect(chip, &QPushButton::clicked, this, [this, documentId]() {
            emit literatureRemoveRequested(documentId);
        });

        m_literatureChipLayout->addWidget(chip);
    }

    m_literatureChipLayout->addStretch();
    m_literatureChipRow->setVisible(true);
}

void InputBar::setRunningState(bool running)
{
    m_isRunning = running;
    
    if (running) {
        m_sendButton->setVisible(false);
        m_literatureButton->setVisible(false);
        m_loadingIndicator->setVisible(true);
        m_loadingTimer->start();
        m_loadingDotCount = 0;
        m_retryButton->setVisible(false);
    } else {
        m_sendButton->setVisible(true);
        m_literatureButton->setVisible(m_doclingEnabled);
        m_loadingIndicator->setVisible(false);
        m_loadingTimer->stop();
        m_sendButton->setText(i18n("Send"));
        m_inputEdit->setEnabled(true);
        m_inputEdit->setFocus();
        m_filePopup->hidePopup();
        onTextChanged();
    }
}

void InputBar::showErrorWithRetry(const QString &error)
{
    Q_UNUSED(error)
    m_isRunning = false;
    m_loadingTimer->stop();
    m_loadingIndicator->setVisible(false);
    m_sendButton->setText(i18n("Send"));
    m_retryButton->setVisible(true);
    m_literatureButton->setVisible(m_doclingEnabled);
    m_inputEdit->setEnabled(true);
    m_inputEdit->setFocus();
    onTextChanged();
}

void InputBar::updateLoadingIndicator()
{
    m_loadingDotCount = (m_loadingDotCount + 1) % 4;
    QString dots;
    for (int i = 0; i < m_loadingDotCount; ++i) {
        dots += ".";
    }
    m_loadingIndicator->setText(dots);
}

void InputBar::onReturnPressed()
{
    onSendClicked();
}

void InputBar::onProfileChanged(int /*index*/)
{
    QString profile = m_profileCombo->currentText();
    AgentProfile profileEnum = stringToProfile(profile);
    m_systemPrompt = systemPromptForProfile(profileEnum);
    emit systemPromptChanged(m_systemPrompt);
}

void InputBar::showAutocompletePopup(int atIndex)
{
    QString text = m_inputEdit->toPlainText();
    QString filterText = text.mid(atIndex + 1);
    
    QStringList items;
    
    for (const QString &tool : m_availableTools) {
        items.append(tool);
    }
    
    QDir projectDir = QDir::current();
    if (projectDir.exists()) {
        QStringList files;
        findFilesRecursive(projectDir, "", files, 2);
        items.append(files);
    }
    
    QStringList filtered;
    for (const QString &item : items) {
        if (item.contains(filterText, Qt::CaseInsensitive)) {
            filtered.append(item);
        }
    }
    filtered.sort();
    
    m_filePopup->m_filteredPaths = filtered;
    m_filePopup->m_model->setStringList(filtered);
    
    if (!filtered.isEmpty()) {
        int inputHeight = m_inputEdit->height();
        int inputY = m_inputEdit->mapToGlobal(QPoint(0, inputHeight)).y();
        int inputX = m_inputEdit->mapToGlobal(QPoint(0, 0)).x();
        
        int yPos = inputY + m_inputEdit->fontMetrics().lineSpacing();
        QPoint globalPos(inputX, yPos);
        
        m_filePopup->showAt(globalPos);
    } else {
        m_filePopup->hide();
    }
}

void InputBar::findFilesRecursive(const QDir &dir, const QString &prefix, QStringList &result, int depth)
{
    if (depth <= 0 || result.count() >= 200) {
        return;
    }
    
    if (!dir.exists() || !dir.isReadable()) {
        return;
    }
    
    QFileInfoList fileInfoList = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    QSet<QString> seenPaths;
    
    for (const QFileInfo &fileInfo : fileInfoList) {
        QString absPath = fileInfo.absoluteFilePath();
        
        if (seenPaths.contains(absPath)) {
            continue;
        }
        
        if (!QFile::exists(absPath)) {
            continue;
        }
        
        if (!fileInfo.isFile() && !fileInfo.isDir()) {
            continue;
        }
        
        if (fileInfo.fileName().startsWith('.')) {
            continue;
        }
        
        seenPaths.insert(absPath);
        
        QString path = prefix.isEmpty() ? fileInfo.fileName() : prefix + "/" + fileInfo.fileName();
        result.append(path);
        
        if (fileInfo.isDir() && depth > 1) {
            QDir subDir(absPath);
            if (subDir.exists() && subDir.isReadable()) {
                findFilesRecursive(subDir, path, result, depth - 1);
            }
        }
    }
}

void InputBar::insertFilePath(const QString &filePath)
{
    QString text = m_inputEdit->toPlainText();
    int atIndex = text.lastIndexOf('@');
    
    if (atIndex >= 0) {
        QString before = text.left(atIndex);
        QString after = text.mid(atIndex + 1);
        
        int endPos = 0;
        while (endPos < after.length() && !after[endPos].isSpace()) {
            endPos++;
        }
        
        after = after.mid(endPos);
        QString newText = before + "@" + filePath + " " + after;
        
        m_inputEdit->setPlainText(newText);
        QTextCursor cursor = m_inputEdit->textCursor();
        cursor.setPosition(atIndex + 1 + filePath.length() + 1);
        m_inputEdit->setTextCursor(cursor);
        m_filePopup->hidePopup();
        m_inputEdit->setFocus();
    }
}

bool InputBar::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_inputEdit && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);
        const bool isEnter = keyEvent->key() == Qt::Key_Return
                          || keyEvent->key() == Qt::Key_Enter;

        if (isEnter) {
            // Shift+Enter inserts a line break: let the text edit handle it
            if (keyEvent->modifiers() & Qt::ShiftModifier) {
                return QWidget::eventFilter(obj, event);
            }

            // While the file mention popup is open, Enter selects the entry
            if (m_filePopup && m_filePopup->isVisible()) {
                return QWidget::eventFilter(obj, event);
            }

            // Ignore key auto-repeat (holding Enter down) so we send only once
            if (keyEvent->isAutoRepeat()) {
                return true;
            }

            // Plain Enter (and Ctrl+Enter, kept for backwards compatibility) sends
            onSendClicked();
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

QSize InputBar::minimumSizeHint() const
{
    int editMinHeight = m_inputEdit->fontMetrics().lineSpacing() * 2;  // Reduced from 3 to 2 lines
    int bottomRowAndMargins = 55;
    return QSize(0, editMinHeight + bottomRowAndMargins + literatureChipHeight());
}

int InputBar::literatureChipHeight() const
{
    // The chip row is a real part of the layout, so it has to be part of the
    // height calculations too: otherwise selecting papers squeezes the editor
    // by exactly the height of the chips.
    if (!m_literatureChipRow || !m_literatureChipRow->isVisible()) {
        return 0;
    }
    return m_literatureChipRow->sizeHint().height() + 6; // + layout spacing
}

QSize InputBar::sizeHint() const
{
    int contentHeight = m_inputEdit->document()->documentLayout()->documentSize().height();
    int bottomRowAndMargins = 55;
    int totalHeight = contentHeight + bottomRowAndMargins + literatureChipHeight();
    if (totalHeight > 250) {
        totalHeight = 250;
    }
    QSize min = minimumSizeHint();
    if (totalHeight < min.height()) {
        totalHeight = min.height();
    }
    return QSize(0, totalHeight);
}
