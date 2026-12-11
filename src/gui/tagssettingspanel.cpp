/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagssettingspanel.h"

#include "account.h"
#include "accountmanager.h"
#include "localonlytagsdialog.h"
#include "tagsyncstatus.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace OCC
{

TagsSettingsPanel::TagsSettingsPanel(AccountPtr account, TagSyncStatus *status, QWidget *parent)
    : QFrame(parent)
    , _account(std::move(account))
    , _status(status)
{
    setObjectName(u"tagsPanel"_s);
    setFrameShape(QFrame::NoFrame);
    setAttribute(Qt::WA_StyledBackground, true);

    auto *layout = new QVBoxLayout(this);

    auto *title = new QLabel(tr("Tags"), this);
    title->setObjectName(u"tagsPanelTitle"_s);
    auto titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    layout->addWidget(title);

    _personalCheckBox = new QCheckBox(tr("Synchronize personal tags with the tags of local files"), this);
    _personalCheckBox->setObjectName(u"personalTagsEnabledCheckBox"_s);
    layout->addWidget(_personalCheckBox);

    _sharedCheckBox = new QCheckBox(tr("Synchronize shared tags (shown locally as \"shared:Name\")"), this);
    _sharedCheckBox->setObjectName(u"sharedTagsEnabledCheckBox"_s);
    layout->addWidget(_sharedCheckBox);

    _hiddenCheckBox = new QCheckBox(tr("Enable sync for hidden tags (admins only)"), this);
    _hiddenCheckBox->setObjectName(u"hiddenTagsEnabledCheckBox"_s);
    layout->addWidget(_hiddenCheckBox);

    _hiddenNoteLabel = new QLabel(tr("Hidden tags are shown locally as \"hidden:Name\". They can control retention and access rules on the server."), this);
    _hiddenNoteLabel->setObjectName(u"hiddenTagsNoteLabel"_s);
    _hiddenNoteLabel->setWordWrap(true);
    layout->addWidget(_hiddenNoteLabel);

    _statusLabel = new QLabel(this);
    _statusLabel->setObjectName(u"tagsStatusLabel"_s);
    _statusLabel->setWordWrap(true);
    layout->addWidget(_statusLabel);

    _localOnlyTagsButton = new QPushButton(tr("Show tags that are not synchronized…"), this);
    _localOnlyTagsButton->setObjectName(u"tagsLocalOnlyButton"_s);
    auto *buttonLayout = new QHBoxLayout;
    buttonLayout->addWidget(_localOnlyTagsButton);
    buttonLayout->addStretch();
    layout->addLayout(buttonLayout);

    connect(_personalCheckBox, &QCheckBox::toggled, this, &TagsSettingsPanel::setSyncPersonalTags);
    connect(_sharedCheckBox, &QCheckBox::toggled, this, &TagsSettingsPanel::setSyncSharedTags);
    connect(_hiddenCheckBox, &QCheckBox::toggled, this, &TagsSettingsPanel::setSyncHiddenTags);
    connect(_localOnlyTagsButton, &QPushButton::clicked, this, &TagsSettingsPanel::showLocalOnlyTags);
    if (_status) {
        connect(_status, &TagSyncStatus::changed, this, &TagsSettingsPanel::updateFromStatus);
    }
    updateFromStatus();
}

void TagsSettingsPanel::updateFromStatus()
{
    const auto available = _status && _status->isAvailable();
    setVisible(available);
    if (!available) {
        return;
    }

    const QSignalBlocker personalBlocker(_personalCheckBox);
    const QSignalBlocker sharedBlocker(_sharedCheckBox);
    const QSignalBlocker hiddenBlocker(_hiddenCheckBox);
    _personalCheckBox->setVisible(_status->personalTagsAvailable());
    _personalCheckBox->setChecked(_account->syncPersonalTags());
    _sharedCheckBox->setVisible(_status->sharedTagsAvailable());
    _sharedCheckBox->setChecked(_account->syncSharedTags());
    const auto hiddenAvailable = _status->hiddenTagsAvailable();
    _hiddenCheckBox->setVisible(hiddenAvailable);
    _hiddenNoteLabel->setVisible(hiddenAvailable);
    _hiddenCheckBox->setEnabled(_account->syncSharedTags());
    _hiddenCheckBox->setChecked(_account->syncHiddenTags());
    _statusLabel->setText(_status->text());
    _localOnlyTagsButton->setVisible(!_status->localOnlyTags().isEmpty());
}

void TagsSettingsPanel::showLocalOnlyTags()
{
    if (!_status) {
        return;
    }
    auto *dialog = new LocalOnlyTagsDialog(_status->localOnlyTags(), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void TagsSettingsPanel::setSyncPersonalTags(bool enabled)
{
    if (enabled == _account->syncPersonalTags()) {
        return;
    }
    _account->setSyncPersonalTags(enabled);
    AccountManager::instance()->saveAccount(_account);
}

void TagsSettingsPanel::setSyncSharedTags(bool enabled)
{
    if (enabled == _account->syncSharedTags()) {
        return;
    }
    _account->setSyncSharedTags(enabled);
    AccountManager::instance()->saveAccount(_account);
}

void TagsSettingsPanel::setSyncHiddenTags(bool enabled)
{
    if (enabled == _account->syncHiddenTags()) {
        return;
    }
    _account->setSyncHiddenTags(enabled);
    AccountManager::instance()->saveAccount(_account);
}
}
