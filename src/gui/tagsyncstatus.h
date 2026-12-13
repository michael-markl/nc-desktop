/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "tagsyncresult.h"

#include <QHash>
#include <QObject>
#include <QString>

namespace OCC
{

/**
 * @brief The state of tag synchronization for one account, combined from its sync folders.
 *
 * Each sync folder reports the result of its latest run; the status shows the newest run and
 * whether any folder's latest run had problems.
 */
class TagSyncStatus : public QObject
{
    Q_OBJECT

public:
    enum class State {
        /// The server has neither a compatible personal tags app nor system tags sync app, or this computer cannot store local tags.
        Unavailable,
        /// The user turned synchronization off for the account.
        Disabled,
        /// Synchronization is on, but no folder has reported a run yet.
        Waiting,
        /// The latest run of every folder succeeded.
        Synchronized,
        /// The latest run of some folder could not synchronize everything.
        Problems,
    };
    Q_ENUM(State)

    explicit TagSyncStatus(AccountPtr account, QObject *parent = nullptr);

    [[nodiscard]] State state() const;

    /// Whether the account can synchronize some kind of tags on this computer, enabled or not.
    [[nodiscard]] bool isAvailable() const;
    [[nodiscard]] bool personalTagsAvailable() const;
    [[nodiscard]] bool sharedTagsAvailable() const;
    /// Whether hidden system tags can be synchronized: only for admins.
    [[nodiscard]] bool hiddenTagsAvailable() const;

    /// A short description of the state for the account settings.
    [[nodiscard]] QString text() const;

    /// The local tags the server would reject, each with the local paths of the files that have it,
    /// from the latest run of every sync folder; empty unless synchronization is on.
    [[nodiscard]] QMap<QString, QStringList> localOnlyTags() const;

    /// Records the latest run of the sync folder @p folderId.
    void setFolderResult(const QString &folderId, const TagSyncResult &result);

    /// Forgets the sync folder @p folderId, for example after it was removed.
    void removeFolder(const QString &folderId);

Q_SIGNALS:
    void changed();

private:
    AccountPtr _account;
    QHash<QString, TagSyncResult> _folderResults;
};

}
