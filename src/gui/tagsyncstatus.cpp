/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagsyncstatus.h"

#include "account.h"
#include "filetags.h"
#include "personaltags.h"

#include <QLocale>

namespace OCC
{

TagSyncStatus::TagSyncStatus(AccountPtr account, QObject *parent)
    : QObject(parent)
    , _account(std::move(account))
{
    if (_account) {
        connect(_account.data(), &Account::capabilitiesChanged, this, &TagSyncStatus::changed);
        connect(_account.data(), &Account::syncPersonalTagsChanged, this, [this] {
            // Results from before a change of the setting no longer describe the current state.
            _folderResults.clear();
            Q_EMIT changed();
        });
    }
}

bool TagSyncStatus::isAvailable() const
{
    return FileTags::isLocalStorageSupported() && PersonalTags::isAvailable(_account);
}

TagSyncStatus::State TagSyncStatus::state() const
{
    if (!isAvailable()) {
        return State::Unavailable;
    }
    if (!_account->syncPersonalTags()) {
        return State::Disabled;
    }
    if (_folderResults.isEmpty()) {
        return State::Waiting;
    }
    for (const auto &result : _folderResults) {
        if (result.hasProblems()) {
            return State::Problems;
        }
    }
    return State::Synchronized;
}

QString TagSyncStatus::text() const
{
    switch (state()) {
    case State::Unavailable:
        if (!FileTags::isLocalStorageSupported()) {
            return tr("Personal tags cannot be stored on this computer.");
        }
        return tr("The server does not support personal tags.");
    case State::Disabled:
        return tr("Personal tags are not synchronized.");
    case State::Waiting:
        return tr("Personal tags are synchronized with the next sync run.");
    case State::Synchronized:
    case State::Problems:
        break;
    }

    auto lastRun = QDateTime{};
    auto changes = 0;
    auto failedItems = 0;
    auto requestFailed = false;
    for (const auto &result : _folderResults) {
        lastRun = std::max(lastRun, result.finishedAt);
        changes += result.localChanges + result.remoteChanges;
        failedItems += result.failedItems;
        requestFailed = requestFailed || result.requestFailed;
    }

    //: %1 is the time of the latest synchronization, for example "10:42"
    auto text = tr("Last synchronized at %1.").arg(QLocale().toString(lastRun.toLocalTime().time(), QLocale::ShortFormat));
    if (changes > 0) {
        //: %n is the number of files whose tags were changed in the latest synchronization
        text += u' ' + tr("%n file(s) updated.", nullptr, changes);
    }
    if (failedItems > 0) {
        //: %n is the number of files whose tags could not be synchronized
        text += u' ' + tr("The tags of %n file(s) could not be synchronized and will be retried.", nullptr, failedItems);
    }
    if (requestFailed) {
        text += u' ' + tr("Some tag changes could not be fetched from the server and will be retried.");
    }
    if (const auto localOnly = localOnlyTags().size(); localOnly > 0) {
        //: %n is the number of distinct local tags that are not synchronized because the server rejects them
        text += u' ' + tr("%n tag(s) are kept only on this computer because the server does not accept them.", nullptr, localOnly);
    }
    return text;
}

QMap<QString, QStringList> TagSyncStatus::localOnlyTags() const
{
    const auto currentState = state();
    if (currentState != State::Synchronized && currentState != State::Problems) {
        return {};
    }
    auto tags = QMap<QString, QStringList>{};
    for (const auto &result : _folderResults) {
        for (auto it = result.localOnlyTags.cbegin(); it != result.localOnlyTags.cend(); ++it) {
            tags[it.key()].append(it.value());
        }
    }
    for (auto &paths : tags) {
        paths.sort();
    }
    return tags;
}

void TagSyncStatus::setFolderResult(const QString &folderId, const TagSyncResult &result)
{
    _folderResults.insert(folderId, result);
    Q_EMIT changed();
}

void TagSyncStatus::removeFolder(const QString &folderId)
{
    if (_folderResults.remove(folderId) > 0) {
        Q_EMIT changed();
    }
}

}
