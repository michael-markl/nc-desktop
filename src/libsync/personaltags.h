/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "owncloudlib.h"

#include <QString>

#include <functional>

class QObject;

/**
 * @brief Access to the personal tags server app, whose tags are synchronized with local file tags.
 *
 * See doc/tag-synchronization.md.
 */
namespace OCC
{
class JsonApiJob;
}

namespace OCC::PersonalTags
{

/// The API version of the personal tags app this client speaks.
constexpr auto supportedApiVersion = 1;

/// The largest page of the change feed the server accepts.
constexpr auto changesPageSize = 500;

/// The most file IDs one tag lookup may contain.
constexpr auto lookupBatchSize = 1000;

/// Key in a folder's journal for the change feed revision the folder is synchronized to.
constexpr auto revisionKey = "personalTagsRevision";

/// Whether the account's server runs a compatible personal tags app.
OWNCLOUDSYNC_EXPORT bool isAvailable(const AccountPtr &account);

/// The OCS path of an endpoint of the app's API, such as `changes` or `files/12/tags`.
OWNCLOUDSYNC_EXPORT QString apiPath(const QString &endpoint);

/// The notify_push message the app sends when the user's tags change.
OWNCLOUDSYNC_EXPORT QString pushMessage(const AccountPtr &account);

/**
 * @brief Asks the change feed whether there are changes after @p since.
 *
 * @p callback receives true if there are, or if the feed was purged up to @p since;
 * false if there are none or the request failed. The job deletes itself.
 */
OWNCLOUDSYNC_EXPORT JsonApiJob *probeChanges(const AccountPtr &account, qint64 since, QObject *parent, const std::function<void(bool changed)> &callback);

}
