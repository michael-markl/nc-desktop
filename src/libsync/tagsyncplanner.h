/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "common/remotesystemtag.h"
#include "owncloudlib.h"
#include "tagreconciler.h"

#include <QStringList>

#include <optional>

namespace OCC
{

/**
 * @brief Plans the tag changes of one file across personal tags, system tags and hidden system tags.
 *
 * Local tags carry their kind in a prefix: `Work` is a personal tag, `shared/Work` the visible
 * system tag `Work`, `hidden/Work` the hidden system tag `Work`. Each kind (namespace) is
 * reconciled on its own with TagReconciler; the other namespaces' local tags are carried through
 * unchanged. The tag base keeps one list in local form. See doc/tag-synchronization.md.
 */
class OWNCLOUDSYNC_EXPORT TagSyncPlanner
{
public:
    enum class Namespace {
        Personal,
        Shared,
        Hidden,
    };

    struct Options {
        bool personal = false;
        bool shared = false;
        bool hidden = false;
    };

    struct Input {
        /// The tags both sides last agreed on, in local form; std::nullopt if they never did.
        std::optional<QStringList> base;
        /// The local tags, in local form.
        QStringList localTags;
        /// The file's personal tags on the server; std::nullopt if unknown.
        std::optional<QStringList> personalTags;
        /// The file's system tags on the server; std::nullopt if unknown.
        std::optional<RemoteSystemTags> systemTags;
        /// The local file was replaced in this sync run, so missing tags may have been lost, not removed.
        bool contentTransferred = false;
    };

    struct NamespacePlan {
        /// False if the namespace is off or its server side is unknown; it is then left alone.
        bool planned = false;
        /// Tag names to add on the server.
        QStringList add;
        /// Tag names to remove on the server.
        QStringList remove;
        /// The namespace's part of the base, as names; used to compute the new base.
        std::optional<QStringList> base;
        /// False if the base was unknown or set aside.
        bool baseUsed = false;
    };

    struct Plan {
        /// The complete new local tags, if they differ from the current ones.
        std::optional<QStringList> newLocalTags;
        NamespacePlan personal;
        NamespacePlan shared;
        NamespacePlan hidden;

        [[nodiscard]] bool isPlanned() const
        {
            return personal.planned || shared.planned || hidden.planned;
        }
    };

    /// The tag names each side has on the server after the changes, for the planned namespaces.
    struct RemoteAfter {
        QStringList personal;
        QStringList shared;
        QStringList hidden;
    };

    /// Whether @p tag starts with `shared/` or `hidden/`, in any case.
    [[nodiscard]] static bool hasReservedPrefix(const QString &tag);
    [[nodiscard]] static Namespace namespaceOf(const QString &localTag);
    /// The tag name without the prefix.
    [[nodiscard]] static QString nameOf(const QString &localTag);
    /// The local form of a tag name, with the namespace's prefix in lower case.
    [[nodiscard]] static QString localTag(Namespace ns, const QString &name);
    /// Whether the server accepts @p name as a system tag: not empty, at most 64 bytes of UTF-8, no line breaks or NUL.
    [[nodiscard]] static bool isSystemTagManageable(const QString &name);
    /// Why the server would reject the local tag @p localTag in its namespace, or TagProblem::None if it accepts it.
    [[nodiscard]] static TagReconciler::TagProblem problemOf(const QString &localTag);
    /// The tags of @p localTags in enabled namespaces that the server would reject, which stay local; sorted, without duplicates.
    [[nodiscard]] static QStringList localOnlyTags(const QStringList &localTags, const Options &options);

    /**
     * @brief Whether a file needs reconciling, from what discovery knows.
     *
     * Personal tags on the server are unknown at that point; system tags are known if the
     * file's folder was listed.
     */
    [[nodiscard]] static bool needsReconcile(const std::optional<QStringList> &base,
                                             const std::optional<QStringList> &localTags,
                                             const std::optional<RemoteSystemTags> &systemTags,
                                             const Options &options);

    [[nodiscard]] static Plan plan(const Input &input, const Options &options);

    /// The new base from the tags each side has after the changes.
    [[nodiscard]] static std::optional<QStringList>
    updatedBase(const Input &input, const Plan &plan, const QStringList &localTagsAfter, const RemoteAfter &remoteAfter);
};

}
