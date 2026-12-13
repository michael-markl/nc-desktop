/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "personaltagssettingspanel.h"

#include "account.h"
#include "accountmanager.h"
#include "localonlytagsdialog.h"
#include "personaltagsyncstatus.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace OCC
{

PersonalTagsSettingsPanel::PersonalTagsSettingsPanel(AccountPtr account, PersonalTagSyncStatus *status, QWidget *parent)
    : QFrame(parent)
    , _account(std::move(account))
    , _status(status)
{
    setObjectName(u"personalTagsPanel"_s);
    setFrameShape(QFrame::NoFrame);
    setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(this);

    auto *title = new QLabel(tr("Personal tags"), this);
    title->setObjectName(u"personalTagsPanelTitle"_s);
    auto titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    layout->addWidget(title);

    _enabledCheckBox = new QCheckBox(tr("Synchronize personal tags with the tags of local files"), this);
    _enabledCheckBox->setObjectName(u"personalTagsEnabledCheckBox"_s);
    layout->addWidget(_enabledCheckBox);

    _statusLabel = new QLabel(this);
    _statusLabel->setObjectName(u"personalTagsStatusLabel"_s);
    _statusLabel->setWordWrap(true);
    layout->addWidget(_statusLabel);

    _localOnlyTagsButton = new QPushButton(tr("Show tags that are not synchronized…"), this);
    _localOnlyTagsButton->setObjectName(u"personalTagsLocalOnlyButton"_s);
    auto *buttonLayout = new QHBoxLayout;
    buttonLayout->addWidget(_localOnlyTagsButton);
    buttonLayout->addStretch();
    layout->addLayout(buttonLayout);

    connect(_enabledCheckBox, &QCheckBox::toggled, this, &PersonalTagsSettingsPanel::setSyncEnabled);
    connect(_localOnlyTagsButton, &QPushButton::clicked, this, &PersonalTagsSettingsPanel::showLocalOnlyTags);
    if (_status) {
        connect(_status, &PersonalTagSyncStatus::changed, this, &PersonalTagsSettingsPanel::updateFromStatus);
    }
    updateFromStatus();
}

void PersonalTagsSettingsPanel::updateFromStatus()
{
    const auto available = _status && _status->isAvailable();
    setVisible(available);
    if (!available) {
        return;
    }

    const QSignalBlocker blocker(_enabledCheckBox);
    _enabledCheckBox->setChecked(_account->syncPersonalTags());
    _statusLabel->setText(_status->text());
    _localOnlyTagsButton->setVisible(!_status->localOnlyTags().isEmpty());
}

void PersonalTagsSettingsPanel::showLocalOnlyTags()
{
    if (!_status) {
        return;
    }
    auto *dialog = new LocalOnlyTagsDialog(_status->localOnlyTags(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void PersonalTagsSettingsPanel::setSyncEnabled(bool enabled)
{
    if (enabled == _account->syncPersonalTags()) {
        return;
    }
    _account->setSyncPersonalTags(enabled);
    AccountManager::instance()->saveAccount(_account);
}

}
