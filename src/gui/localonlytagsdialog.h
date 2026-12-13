/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "personaltagreconciler.h"

#include <QDialog>
#include <QMap>
#include <QStringList>

class QTreeWidget;

namespace OCC
{

/**
 * @brief Lists the local tags the server does not accept, why, and the files that have them.
 *
 * Activating a file shows it in the file manager.
 */
class LocalOnlyTagsDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p tags maps each tag to the local paths of the files that have it.
    explicit LocalOnlyTagsDialog(const QMap<QString, QStringList> &tags, QWidget *parent = nullptr);

    /// Explains @p problem to the user.
    [[nodiscard]] static QString reasonText(PersonalTagReconciler::TagProblem problem);

private:
    QTreeWidget *_tree = nullptr;
};

}
