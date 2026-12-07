/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetagreconciler.h"

#include "filetags.h"

#include <QSet>

namespace OCC
{

namespace
{

using TagSet = QSet<QString>;

TagSet toSet(const QStringList &tags)
{
    return {tags.cbegin(), tags.cend()};
}

QStringList toList(const TagSet &tags)
{
    return FileTags::normalized({tags.cbegin(), tags.cend()});
}

TagSet manageable(const QStringList &tags)
{
    auto result = TagSet{};
    for (const auto &tag : tags) {
        if (FileTagReconciler::isManageable(tag)) {
            result.insert(tag);
        }
    }
    return result;
}

// Adds the tags of @p others that the local side cannot store: their absence locally says nothing.
TagSet withUnstorableTags(TagSet localTags, const TagSet &others, const FileTagReconciler::StorablePredicate &isStorableLocally)
{
    for (const auto &tag : others) {
        if (!isStorableLocally(tag)) {
            localTags.insert(tag);
        }
    }
    return localTags;
}

TagSet manageableLocalTags(const QStringList &localTags, const FileTagReconciler::StorablePredicate &isStorableLocally)
{
    auto result = TagSet{};
    for (const auto &tag : localTags) {
        if (FileTagReconciler::isManageable(tag) && isStorableLocally(tag)) {
            result.insert(tag);
        }
    }
    return result;
}

}

QStringList FileTagReconciler::RemoteTags::all() const
{
    return FileTags::normalized(privateTags + systemTags);
}

bool FileTagReconciler::isManageable(const QString &tag)
{
    return !tag.isEmpty() && !tag.contains(u'\n') && !tag.contains(u'\r') && !tag.contains(QChar::Null);
}

bool FileTagReconciler::needsReconcile(const std::optional<QStringList> &base,
                                       const std::optional<QStringList> &localTags,
                                       const std::optional<QStringList> &remoteTags,
                                       const StorablePredicate &isStorableLocally)
{
    const auto local = localTags ? std::optional<TagSet>(manageable(*localTags)) : std::nullopt;
    const auto remote = remoteTags ? std::optional<TagSet>(manageable(*remoteTags)) : std::nullopt;

    if (!base) {
        return (local && !local->isEmpty()) || (remote && !remote->isEmpty());
    }

    const auto baseSet = manageable(*base);
    auto others = baseSet;
    if (remote) {
        others.unite(*remote);
    }
    const auto localDiffers = local && withUnstorableTags(*local, others, isStorableLocally) != baseSet;
    const auto remoteDiffers = remote && *remote != baseSet;
    return localDiffers || remoteDiffers;
}

FileTagReconciler::Plan FileTagReconciler::plan(const Input &input, const StorablePredicate &isStorableLocally)
{
    const auto localSet = toSet(input.localTags);
    const auto local = manageableLocalTags(input.localTags, isStorableLocally);
    const auto privateSet = toSet(input.remoteTags.privateTags);
    const auto privateTags = manageable(input.remoteTags.privateTags);
    const auto systemTags = manageable(input.remoteTags.systemTags);
    const auto remote = TagSet{privateTags}.unite(systemTags);

    auto base = input.base ? std::optional<TagSet>(manageable(*input.base)) : std::nullopt;
    if (input.contentTransferred && local.isEmpty() && base && !base->isEmpty()) {
        base.reset();
    }

    auto others = remote;
    if (base) {
        others.unite(*base);
    }
    const auto effectiveLocal = withUnstorableTags(local, others, isStorableLocally);

    auto result = TagSet{};
    const auto candidates = TagSet{effectiveLocal}.unite(others);
    for (const auto &tag : candidates) {
        const auto inLocal = effectiveLocal.contains(tag);
        const auto inRemote = remote.contains(tag);
        const auto keep = base ? (inLocal && inRemote) || (inLocal && !base->contains(tag)) || (inRemote && !base->contains(tag)) : inLocal || inRemote;
        if (keep) {
            result.insert(tag);
        }
    }
    result.unite(systemTags);

    auto plan = Plan{};
    plan.result = toList(result);

    auto newLocal = localSet - local;
    for (const auto &tag : std::as_const(result)) {
        if (isStorableLocally(tag)) {
            newLocal.insert(tag);
        }
    }
    if (newLocal != localSet) {
        plan.newLocalTags = toList(newLocal);
    }

    const auto removals = remote - result;
    const auto additions = result - remote;
    auto newPrivate = (privateSet - removals).unite(additions);
    if (newPrivate != privateSet) {
        plan.newPrivateTags = toList(newPrivate);
    }

    return plan;
}

QStringList FileTagReconciler::updatedBase(const std::optional<QStringList> &oldBase,
                                           const QStringList &localTags,
                                           const QStringList &remoteTags,
                                           const StorablePredicate &isStorableLocally)
{
    const auto remote = manageable(remoteTags);
    const auto base = oldBase ? manageable(*oldBase) : TagSet{};
    const auto local = withUnstorableTags(manageable(localTags), TagSet{remote}.unite(base), isStorableLocally);

    auto newBase = TagSet{local}.intersect(remote);
    for (const auto &tag : base) {
        if (local.contains(tag) != remote.contains(tag)) {
            newBase.insert(tag);
        }
    }
    return toList(newBase);
}

}
