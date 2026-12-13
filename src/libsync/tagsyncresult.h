/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QMap>
#include <QMetaType>
#include <QStringList>

#include <optional>

namespace OCC
{

/**
 * @brief What one run of TagSyncJob did for one sync folder.
 */
struct TagSyncResult {
    QDateTime finishedAt;
    /// Files whose local tags were written.
    int localChanges = 0;
    /// Files whose tags were changed on the server.
    int remoteChanges = 0;
    /// Files whose tags could not be synchronized; they are retried in the next run.
    int failedItems = 0;
    /// A request for the change feed or a tag lookup failed, so some changes were not seen.
    bool requestFailed = false;
    /// Local system tags that could not be sent: no permission, or a hidden tag that does not exist.
    int unsharedTags = 0;
    /// Local tags the server would reject, each with the local paths of the files that have it; they are never sent.
    QMap<QString, QStringList> localOnlyTags;
    /// The sync folder's system tag ETags, if this run synchronized every change they announce.
    std::optional<QByteArray> rootSystemTagsEtag;
    std::optional<QByteArray> rootHiddenSystemTagsEtag;

    [[nodiscard]] bool hasProblems() const
    {
        return failedItems > 0 || requestFailed || unsharedTags > 0 || !localOnlyTags.isEmpty();
    }
};

}

Q_DECLARE_METATYPE(OCC::TagSyncResult)
