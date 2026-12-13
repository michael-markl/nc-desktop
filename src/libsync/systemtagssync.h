/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "owncloudlib.h"

#include <QByteArray>
#include <QString>

#include <functional>
#include <optional>

class QObject;

/**
 * @brief Access to the system tags sync server app, whose ETags announce changes of system tags.
 *
 * See doc/tag-synchronization.md.
 */
namespace OCC::SystemTagsSync
{

/// The API version of the system tags sync app this client speaks.
constexpr auto supportedApiVersion = 1;

/// XML namespace of the app's WebDAV properties.
constexpr auto namespaceUri = "https://github.com/michael-markl/advanced-tags-for-nextcloud/ns/systemtags-sync";

/// Whether the account's server runs a compatible, ready system tags sync app.
OWNCLOUDSYNC_EXPORT bool isAvailable(const AccountPtr &account);

/// Whether the app serves this account the ETag of hidden tags, which only admins can see.
OWNCLOUDSYNC_EXPORT bool hiddenTagsAvailable(const AccountPtr &account);

/**
 * @brief Reads the system tag ETags of the remote folder @p remotePath.
 *
 * @p callback receives std::nullopt values if the request failed or the server did not serve them.
 */
OWNCLOUDSYNC_EXPORT void probeEtags(const AccountPtr &account,
                                    const QString &remotePath,
                                    QObject *parent,
                                    const std::function<void(const std::optional<QByteArray> &etag, const std::optional<QByteArray> &hiddenEtag)> &callback);

}
