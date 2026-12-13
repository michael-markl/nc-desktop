/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QList>
#include <QString>

namespace OCC
{

/**
 * @brief A system tag of a file as the server lists it in `nc:system-tags`.
 */
struct RemoteSystemTag {
    QString id;
    QString name;
    /// Hidden tags are only listed for admins.
    bool userVisible = true;
    /// Whether the current user may assign and remove the tag.
    bool canAssign = true;

    bool operator==(const RemoteSystemTag &other) const = default;
};

using RemoteSystemTags = QList<RemoteSystemTag>;

}
