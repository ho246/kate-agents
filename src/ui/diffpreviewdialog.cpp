#include "diffpreviewdialog.h"
#include <KLocalizedString>
#include <QDir>
#include <QStringList>

DiffPreviewDialog::DiffPreviewDialog(const QString &filePath,
                                     const QString &original,
                                     const QString &modified,
                                     QWidget *parent)
    : QDialog(parent)
    , m_filePath(filePath)
    , m_originalText(original)
    , m_modifiedText(modified)
{
    setWindowTitle(i18n("Diff Preview: %1", QDir::toNativeSeparators(m_filePath)));
    resize(900, 500);

    setupUi();
    populateDiffViews();

    connect(m_originalScroll, &QScrollBar::valueChanged, this, &DiffPreviewDialog::onOriginalScrollChanged);
    connect(m_modifiedScroll, &QScrollBar::valueChanged, this, &DiffPreviewDialog::onModifiedScrollChanged);
    connect(m_acceptButton, &QPushButton::clicked, this, &DiffPreviewDialog::onAcceptClicked);
    connect(m_rejectButton, &QPushButton::clicked, this, &DiffPreviewDialog::onRejectClicked);
    connect(m_acceptAllButton, &QPushButton::clicked, this, &DiffPreviewDialog::onAcceptAllClicked);
}

void DiffPreviewDialog::setupUi()
{
    m_mainLayout = new QVBoxLayout(this);
    m_mainLayout->setContentsMargins(10, 10, 10, 10);
    m_mainLayout->setSpacing(10);

    const int lineCount = m_originalText.isEmpty() ? 0 : m_originalText.count(QLatin1Char('\n')) + 1;
    m_headerLabel = new QLabel(i18n("Original: %1 lines", lineCount), this);
    m_headerLabel->setObjectName(QStringLiteral("diffPreviewHeader"));
    m_mainLayout->addWidget(m_headerLabel);

    auto *splitter = new QSplitter(Qt::Horizontal, this);

    m_originalEdit = new QTextEdit(splitter);
    m_originalEdit->setReadOnly(true);
    m_originalScroll = m_originalEdit->verticalScrollBar();

    m_modifiedEdit = new QTextEdit(splitter);
    m_modifiedEdit->setReadOnly(true);
    m_modifiedScroll = m_modifiedEdit->verticalScrollBar();

    splitter->addWidget(m_originalEdit);
    splitter->addWidget(m_modifiedEdit);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);

    m_mainLayout->addWidget(splitter, 1);

    m_buttonsLayout = new QHBoxLayout();
    m_buttonsLayout->addStretch();

    m_acceptButton = new QPushButton(i18n("Accept"), this);
    m_acceptButton->setObjectName(QStringLiteral("diffActionButton"));

    m_rejectButton = new QPushButton(i18n("Reject"), this);
    m_rejectButton->setObjectName(QStringLiteral("diffActionButton"));

    m_acceptAllButton = new QPushButton(i18n("Accept All"), this);
    m_acceptAllButton->setObjectName(QStringLiteral("diffActionButton"));

    m_buttonsLayout->addWidget(m_acceptButton);
    m_buttonsLayout->addWidget(m_rejectButton);
    m_buttonsLayout->addWidget(m_acceptAllButton);
    m_buttonsLayout->addStretch();

    m_mainLayout->addLayout(m_buttonsLayout);
}

void DiffPreviewDialog::populateDiffViews()
{
    const QStringList origLines = m_originalText.split(QLatin1Char('\n'));
    const QStringList modLines = m_modifiedText.split(QLatin1Char('\n'));
    const int maxLines = qMax(origLines.size(), modLines.size());

    QString origHtml;
    QString modHtml;

    for (int i = 0; i < maxLines; ++i) {
        const bool hasOrig = i < origLines.size();
        const bool hasMod = i < modLines.size();
        const QString origEsc = hasOrig ? escapeHtml(origLines.at(i)) : QString();
        const QString modEsc = hasMod ? escapeHtml(modLines.at(i)) : QString();

        if (hasOrig && hasMod && origLines.at(i) == modLines.at(i)) {
            origHtml += QStringLiteral("<div><span style='color:#888;'>%1:</span> %2</div>")
                            .arg(i + 1)
                            .arg(origEsc.isEmpty() ? QStringLiteral("&nbsp;") : origEsc);
            modHtml += QStringLiteral("<div><span style='color:#888;'>%1:</span> %2</div>")
                           .arg(i + 1)
                           .arg(modEsc.isEmpty() ? QStringLiteral("&nbsp;") : modEsc);
        } else {
            if (hasOrig) {
                origHtml += QStringLiteral("<div style='background:#ffebee;color:#c62828;'><span style='color:#888;'>%1:</span> - %2</div>")
                                .arg(i + 1)
                                .arg(origEsc.isEmpty() ? QStringLiteral("&nbsp;") : origEsc);
            } else {
                origHtml += QStringLiteral("<div style='background:#f5f5f5;'>&nbsp;</div>");
            }

            if (hasMod) {
                modHtml += QStringLiteral("<div style='background:#e8f5e9;color:#2e7d32;'><span style='color:#888;'>%1:</span> + %2</div>")
                               .arg(i + 1)
                               .arg(modEsc.isEmpty() ? QStringLiteral("&nbsp;") : modEsc);
            } else {
                modHtml += QStringLiteral("<div style='background:#f5f5f5;'>&nbsp;</div>");
            }
        }
    }

    m_originalEdit->setHtml(origHtml);
    m_modifiedEdit->setHtml(modHtml);
}

QString DiffPreviewDialog::escapeHtml(const QString &text) const
{
    return text.toHtmlEscaped();
}

void DiffPreviewDialog::onOriginalScrollChanged(int value)
{
    if (m_syncingScroll || !m_modifiedScroll) {
        return;
    }
    m_syncingScroll = true;
    m_modifiedScroll->setValue(value);
    m_syncingScroll = false;
}

void DiffPreviewDialog::onModifiedScrollChanged(int value)
{
    if (m_syncingScroll || !m_originalScroll) {
        return;
    }
    m_syncingScroll = true;
    m_originalScroll->setValue(value);
    m_syncingScroll = false;
}

void DiffPreviewDialog::onAcceptClicked()
{
    accept();
}

void DiffPreviewDialog::onRejectClicked()
{
    reject();
}

void DiffPreviewDialog::onAcceptAllClicked()
{
    accept();
}
