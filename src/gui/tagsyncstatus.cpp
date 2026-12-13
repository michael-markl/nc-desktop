/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagsyncstatus.h"

#include "account.h"
#include "filetags.h"
#include "personaltags.h"
#include "systemtagssync.h"

#include <QLocale>

namespace OCC
{

TagSyncStatus::TagSyncStatus(AccountPtr account, QObject *parent)
    : QObject(parent)
    , _account(std::move(account))
{
    if (_account) {
        connect(_account.data(), &Account::capabilitiesChanged, this, &TagSyncStatus::changed);
        // Results from before a change of a setting no longer describe the current state.
        const auto forgetResults = [this] {
            _folderResults.clear();
            Q_EMIT changed();
        };
        connect(_account.data(), &Account::syncPersonalTagsChanged, this, forgetResults);
        connect(_account.data(), &Account::syncSharedTagsChanged, this, forgetResults);
        connect(_account.data(), &Account::syncHiddenTagsChanged, this, forgetResults);
    }
}

bool TagSyncStatus::isAvailable() const
{
    return personalTagsAvailable() || sharedTagsAvailable();
}

bool TagSyncStatus::personalTagsAvailable() const
{
    return FileTags::isLocalStorageSupported() && PersonalTags::isAvailable(_account);
}

bool TagSyncStatus::sharedTagsAvailable() const
{
    return FileTags::isLocalStorageSupported() && SystemTagsSync::isAvailable(_account);
}

bool TagSyncStatus::hiddenTagsAvailable() const
{
    return FileTags::isLocalStorageSupported() && SystemTagsSync::hiddenTagsAvailable(_account);
}

TagSyncStatus::State TagSyncStatus::state() const
{
    if (!isAvailable()) {
        return State::Unavailable;
    }
    const auto enabled = (personalTagsAvailable() && _account->syncPersonalTags()) || (sharedTagsAvailable() && _account->syncSharedTags());
    if (!enabled) {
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
            return tr("Tags cannot be stored on this computer.");
        }
        return tr("The server does not support synchronizing tags.");
    case State::Disabled:
        return tr("Tags are not synchronized.");
    case State::Waiting:
        return tr("Tags are synchronized with the next sync run.");
    case State::Synchronized:
    case State::Problems:
        break;
    }

    auto lastRun = QDateTime{};
    auto changes = 0;
    auto failedItems = 0;
    auto requestFailed = false;
    auto unsharedTags = 0;
    for (const auto &result : _folderResults) {
        unsharedTags += result.unsharedTags;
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
    if (unsharedTags > 0) {
        //: %n is the number of local "shared/" or "hidden/" tags the server did not accept, for example without permission
        text += u' ' + tr("%n tag(s) could not be shared with the server.", nullptr, unsharedTags);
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
