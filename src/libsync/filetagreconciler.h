/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "owncloudlib.h"

#include <QStringList>

#include <functional>
#include <optional>

namespace OCC
{

/**
 * @brief Three-way merge of the tags of one file.
 *
 * Compares the local tags, the remote tags and the base (the last tag set both
 * sides agreed on) and decides what to write. All tag lists are normalized with
 * FileTags::normalized(). See doc/file-tag-synchronization.md for the rules.
 */
class OWNCLOUDSYNC_EXPORT FileTagReconciler
{
public:
    using StorablePredicate = std::function<bool(const QString &)>;

    /** @brief The tags of a file on the server. */
    struct RemoteTags {
        QStringList privateTags; //!< `oc:tags`, which the client can replace.
        QStringList systemTags; //!< `nc:system-tags`, which the client cannot change.

        [[nodiscard]] QStringList all() const;
    };

    /** @brief The inputs of one merge. */
    struct Input {
        std::optional<QStringList> base; //!< std::nullopt if the sides never agreed.
        QStringList localTags;
        RemoteTags remoteTags;
        bool contentTransferred = false; //!< The file was uploaded or downloaded in this sync run.
    };

    /** @brief The outcome of one merge. */
    struct Plan {
        QStringList result; //!< The tags both sides should have afterwards.
        std::optional<QStringList> newLocalTags; //!< Set if the local tags must be written.
        std::optional<QStringList> newPrivateTags; //!< Set if `oc:tags` must be replaced.
    };

    /**
     * @brief Whether the known tags of a file differ from its base.
     *
     * A side whose tags are std::nullopt was not read and does not count.
     */
    [[nodiscard]] static bool needsReconcile(const std::optional<QStringList> &base,
                                             const std::optional<QStringList> &localTags,
                                             const std::optional<QStringList> &remoteTags,
                                             const StorablePredicate &isStorableLocally);

    /** @brief Decide which tags to write to the local file and the server. */
    [[nodiscard]] static Plan plan(const Input &input, const StorablePredicate &isStorableLocally);

    /**
     * @brief Compute the new base from the tags both sides have after the writes.
     *
     * Tags on both sides are added, tags on neither side are dropped, and tags
     * on one side only keep their entry in @p oldBase.
     */
    [[nodiscard]] static QStringList updatedBase(const std::optional<QStringList> &oldBase,
                                                 const QStringList &localTags,
                                                 const QStringList &remoteTags,
                                                 const StorablePredicate &isStorableLocally);

    /** @brief Whether @p tag can be compared and written back unchanged by the client. */
    [[nodiscard]] static bool isManageable(const QString &tag);
};

}
