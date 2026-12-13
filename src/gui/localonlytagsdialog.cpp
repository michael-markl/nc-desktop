/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "localonlytagsdialog.h"

#include "openfilemanager.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace OCC
{

namespace
{

constexpr auto pathRole = Qt::UserRole;

}

LocalOnlyTagsDialog::LocalOnlyTagsDialog(const QMap<QString, QStringList> &tags, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(u"localOnlyTagsDialog"_s);
    setWindowTitle(tr("Tags kept on this computer"));

    auto *layout = new QVBoxLayout(this);

    auto *explanation = new QLabel(tr("The server does not accept these tags, so they stay on this computer only. "
                                      "The files' other tags are synchronized as usual. To synchronize these tags, rename them in your file manager."),
                                   this);
    explanation->setWordWrap(true);
    layout->addWidget(explanation);

    _tree = new QTreeWidget(this);
    _tree->setObjectName(u"localOnlyTagsTree"_s);
    _tree->setHeaderLabels({tr("Tag"), tr("Reason")});
    _tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (auto it = tags.cbegin(); it != tags.cend(); ++it) {
        auto *tagItem = new QTreeWidgetItem(_tree, {it.key(), reasonText(PersonalTagReconciler::problemOf(it.key()))});
        for (const auto &path : it.value()) {
            auto *fileItem = new QTreeWidgetItem(tagItem, {QDir::toNativeSeparators(path)});
            fileItem->setData(0, pathRole, path);
            fileItem->setToolTip(0, tr("Show in the file manager"));
        }
    }
    _tree->expandAll();
    layout->addWidget(_tree);

    connect(_tree, &QTreeWidget::itemActivated, this, [](QTreeWidgetItem *item) {
        if (const auto path = item->data(0, pathRole).toString(); !path.isEmpty()) {
            showInFileManager(path);
        }
    });

    auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttonBox);
}

QString LocalOnlyTagsDialog::reasonText(PersonalTagReconciler::TagProblem problem)
{
    using TagProblem = PersonalTagReconciler::TagProblem;
    switch (problem) {
    case TagProblem::None:
        break;
    case TagProblem::Empty:
        return tr("The tag is empty.");
    case TagProblem::TooLong:
        return tr("The tag is longer than 255 bytes.");
    case TagProblem::LineBreak:
        return tr("The tag contains a line break.");
    case TagProblem::Comma:
        return tr("The tag contains a comma.");
    case TagProblem::OuterWhitespace:
        return tr("The tag starts or ends with a space.");
    }
    return {};
}

}
