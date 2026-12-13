/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"

#include <QFrame>
#include <QPointer>

class QCheckBox;
class QLabel;
class QPushButton;

namespace OCC
{

class TagSyncStatus;

/**
 * @brief The "Tags" panel of an account's settings: which kinds of tags are synchronized, and their status.
 *
 * Each checkbox is shown only if the server and this computer support that kind of tags; the panel
 * is hidden if they support none.
 */
class TagsSettingsPanel : public QFrame
{
    Q_OBJECT

public:
    TagsSettingsPanel(AccountPtr account, TagSyncStatus *status, QWidget *parent = nullptr);

private:
    void updateFromStatus();
    void setSyncPersonalTags(bool enabled);
    void setSyncSharedTags(bool enabled);
    void setSyncHiddenTags(bool enabled);
    void showLocalOnlyTags();

    AccountPtr _account;
    QPointer<TagSyncStatus> _status;
    QCheckBox *_personalCheckBox = nullptr;
    QCheckBox *_sharedCheckBox = nullptr;
    QCheckBox *_hiddenCheckBox = nullptr;
    QLabel *_hiddenNoteLabel = nullptr;
    QLabel *_statusLabel = nullptr;
    QPushButton *_localOnlyTagsButton = nullptr;
};

}
