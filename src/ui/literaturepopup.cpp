#include "literaturepop.h"

#include <KLocalizedString>

#include <QAbstractItemView>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

LiteraturePopup::LiteraturePopup(QWidget *parent)
    : QDialog(parent)
{
    setupUi();

    // Placeholder content. Later development stages may call setEntries()
    // with an arbitrary (potentially much larger) list.
    setEntries(QStringList{
        i18n("test 1"),
        i18n("test 2"),
        i18n("test 3"),
        i18n("test 4"),
        i18n("test 5"),
    });
}

LiteraturePopup::~LiteraturePopup() = default;

void LiteraturePopup::setupUi()
{
    setWindowTitle(i18n("Literature"));
    setModal(true);
    resize(420, 380);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(8);

    m_listWidget = new QListWidget(this);
    // MultiSelection makes a plain click toggle an entry, which is the most
    // convenient behaviour for picking a handful of lines.
    m_listWidget->setSelectionMode(QAbstractItemView::MultiSelection);
    m_listWidget->setUniformItemSizes(true);
    m_listWidget->setAlternatingRowColors(true);
    m_listWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    mainLayout->addWidget(m_listWidget, 1);

    m_hintLabel = new QLabel(this);
    m_hintLabel->setWordWrap(true);
    mainLayout->addWidget(m_hintLabel);

    auto *buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(8);

    m_uploadButton = new QPushButton(i18n("Upload Files"), this);
    m_acceptButton = new QPushButton(i18n("Accept"), this);
    m_cancelButton = new QPushButton(i18n("Cancel"), this);

    m_acceptButton->setDefault(true);

    buttonLayout->addWidget(m_uploadButton);
    buttonLayout->addStretch(1);
    buttonLayout->addWidget(m_acceptButton);
    buttonLayout->addWidget(m_cancelButton);

    mainLayout->addLayout(buttonLayout);

    connect(m_listWidget, &QListWidget::itemSelectionChanged,
            this, &LiteraturePopup::onSelectionChanged);
    connect(m_uploadButton, &QPushButton::clicked,
            this, &LiteraturePopup::onUploadFilesClicked);
    connect(m_acceptButton, &QPushButton::clicked,
            this, &LiteraturePopup::onAcceptClicked);
    connect(m_cancelButton, &QPushButton::clicked,
            this, &LiteraturePopup::onCancelClicked);

    updateSelectionState();
}

void LiteraturePopup::setEntries(const QStringList &entries)
{
    m_listWidget->clear();
    m_selectionOrder.clear();

    for (const QString &entry : entries) {
        auto *item = new QListWidgetItem(entry, m_listWidget);
        item->setToolTip(entry);
    }

    updateSelectionState();
}

QStringList LiteraturePopup::selectedEntries() const
{
    QStringList entries;
    entries.reserve(m_selectionOrder.size());
    for (const QListWidgetItem *item : m_selectionOrder) {
        if (item) {
            entries.append(item->text());
        }
    }
    return entries;
}

void LiteraturePopup::onSelectionChanged()
{
    // Keep track of the selection order and enforce the maximum number of
    // selectable entries. Newly selected items are only kept while there is
    // room left; anything beyond the limit is deselected again.
    QList<QListWidgetItem *> current;
    current.reserve(m_listWidget->count());
    for (int i = 0; i < m_listWidget->count(); ++i) {
        QListWidgetItem *item = m_listWidget->item(i);
        if (item && item->isSelected()) {
            current.append(item);
        }
    }

    // Drop entries that the user deselected.
    for (int i = m_selectionOrder.size() - 1; i >= 0; --i) {
        if (!current.contains(m_selectionOrder.at(i))) {
            m_selectionOrder.removeAt(i);
        }
    }

    // Add newly selected entries, ignoring anything above the limit.
    {
        const QSignalBlocker blocker(m_listWidget);
        for (QListWidgetItem *item : current) {
            if (m_selectionOrder.contains(item)) {
                continue;
            }
            if (m_selectionOrder.size() < MaxSelection) {
                m_selectionOrder.append(item);
            } else {
                item->setSelected(false);
            }
        }
    }

    updateSelectionState();
}

void LiteraturePopup::updateSelectionState()
{
    const int count = m_selectionOrder.size();

    if (m_hintLabel) {
        if (count == 0) {
            m_hintLabel->setText(
                i18n("Select up to %1 entries.", MaxSelection));
        } else {
            m_hintLabel->setText(
                i18n("%1 of %2 entries selected.", count, MaxSelection));
        }
    }

    if (m_acceptButton) {
        m_acceptButton->setEnabled(count > 0);
    }
}

void LiteraturePopup::onUploadFilesClicked()
{
    // Not implemented yet - intentionally does nothing.
}

void LiteraturePopup::onAcceptClicked()
{
    const QStringList entries = selectedEntries();
    emit entriesAccepted(entries);
    accept();
}

void LiteraturePopup::onCancelClicked()
{
    reject();
}
