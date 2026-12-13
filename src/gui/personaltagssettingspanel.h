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

class PersonalTagSyncStatus;

/**
 * @brief The "Personal tags" panel of an account's settings: the account's setting and its status.
 *
 * Hidden while the account cannot synchronize personal tags on this computer.
 */
class PersonalTagsSettingsPanel : public QFrame
{
    Q_OBJECT

public:
    PersonalTagsSettingsPanel(AccountPtr account, PersonalTagSyncStatus *status, QWidget *parent = nullptr);

private:
    void updateFromStatus();
    void setSyncEnabled(bool enabled);
    void showLocalOnlyTags();

    AccountPtr _account;
    QPointer<PersonalTagSyncStatus> _status;
    QCheckBox *_enabledCheckBox = nullptr;
    QLabel *_statusLabel = nullptr;
    QPushButton *_localOnlyTagsButton = nullptr;
};

}
