/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagssettingspanel.h"

#include "account.h"
#include "accountmanager.h"
#include "tagsyncstatus.h"

#include <QCheckBox>
#include <QLabel>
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

    connect(_enabledCheckBox, &QCheckBox::toggled, this, &TagsSettingsPanel::setSyncEnabled);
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

    const QSignalBlocker blocker(_enabledCheckBox);
    _enabledCheckBox->setChecked(_account->syncPersonalTags());
    _statusLabel->setText(_status->text());
}

void TagsSettingsPanel::setSyncEnabled(bool enabled)
{
    if (enabled == _account->syncPersonalTags()) {
        return;
    }
    _account->setSyncPersonalTags(enabled);
    AccountManager::instance()->saveAccount(_account);
}

}
