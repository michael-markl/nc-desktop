/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QDateTime>
#include <QMap>
#include <QMetaType>
#include <QStringList>

namespace OCC
{

/**
 * @brief What one run of PersonalTagSyncJob did for one sync folder.
 */
struct PersonalTagSyncResult {
    QDateTime finishedAt;
    /// Files whose local tags were written.
    int localChanges = 0;
    /// Files whose tags were changed on the server.
    int remoteChanges = 0;
    /// Files whose tags could not be synchronized; they are retried in the next run.
    int failedItems = 0;
    /// A request for the change feed or a tag lookup failed, so some changes were not seen.
    bool requestFailed = false;
    /// Local tags the server would reject, each with the local paths of the files that have it; they are never sent.
    QMap<QString, QStringList> localOnlyTags;

    [[nodiscard]] bool hasProblems() const
    {
        return failedItems > 0 || requestFailed || !localOnlyTags.isEmpty();
    }
};

}

Q_DECLARE_METATYPE(OCC::PersonalTagSyncResult)
