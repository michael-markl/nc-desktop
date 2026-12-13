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
 * @brief Three-way merge of a file's local and personal tags against the tags both sides last agreed on.
 *
 * Per tag, with base B, local L and remote R: a tag stays if both sides have it, or if one side
 * has it and the base does not (added there); it goes if the base has it and one side removed it.
 * With an unknown base, tags are only added. Tags the local side cannot store count as present
 * locally, local tags the server cannot hold stay local, and a file whose content was replaced
 * never causes removals. See doc/tag-synchronization.md.
 */
class OWNCLOUDSYNC_EXPORT TagReconciler
{
public:
    using StorablePredicate = std::function<bool(const QString &)>;
    /// Whether the server accepts a tag; defaults to the personal tags app's rules.
    using ManageablePredicate = std::function<bool(const QString &)>;

    /// Why the server would reject a tag.
    enum class TagProblem {
        None,
        Empty,
        /// Longer than 255 bytes of UTF-8 in NFC.
        TooLong,
        /// Contains a line break or NUL.
        LineBreak,
        Comma,
        /// Starts or ends with whitespace.
        OuterWhitespace,
    };

    struct Input {
        /// The tags both sides last agreed on; std::nullopt if they never did.
        std::optional<QStringList> base;
        /// The local tags, including tags the server cannot hold.
        QStringList localTags;
        /// The tags on the server.
        QStringList remoteTags;
        /// The local file was replaced (downloaded) in this sync run, so missing tags may have been lost, not removed.
        bool contentTransferred = false;
    };

    struct Plan {
        /// The tags both sides should have afterwards, among those the server can hold.
        QStringList result;
        /// The complete new local tags, if they differ from the current ones.
        std::optional<QStringList> newLocalTags;
        /// Tags to add on the server.
        QStringList remoteAdd;
        /// Tags to remove on the server.
        QStringList remoteRemove;
        /// False if the base was unknown or set aside; the new base must then be computed without it.
        bool baseUsed = false;

        [[nodiscard]] bool changesRemote() const
        {
            return !remoteAdd.isEmpty() || !remoteRemove.isEmpty();
        }
    };

    /// Why the server would reject @p tag, or TagProblem::None if it accepts it.
    [[nodiscard]] static TagProblem problemOf(const QString &tag);

    /// Whether the server accepts @p tag: not empty, at most 255 bytes of UTF-8 in NFC, no line breaks, NUL or commas,
    /// and no whitespace at the start or end.
    [[nodiscard]] static bool isManageable(const QString &tag);

    /// Whether the known sides differ from the base; a side that is std::nullopt was not observed.
    [[nodiscard]] static bool needsReconcile(const std::optional<QStringList> &base,
                                             const std::optional<QStringList> &localTags,
                                             const std::optional<QStringList> &remoteTags,
                                             const StorablePredicate &isStorableLocally,
                                             const ManageablePredicate &isManageableTag = &TagReconciler::isManageable);

    [[nodiscard]] static Plan
    plan(const Input &input, const StorablePredicate &isStorableLocally, const ManageablePredicate &isManageableTag = &TagReconciler::isManageable);

    /**
     * @brief The new base from the tags each side actually has after a run.
     *
     * Tags both sides have are agreed. A tag of @p oldBase that only one side has stays in the base,
     * so the next run still sees it as removed on the other side.
     */
    [[nodiscard]] static QStringList updatedBase(const std::optional<QStringList> &oldBase,
                                                 const QStringList &localTagsAfter,
                                                 const QStringList &remoteTagsAfter,
                                                 const StorablePredicate &isStorableLocally,
                                                 const ManageablePredicate &isManageableTag = &TagReconciler::isManageable);
};

}
