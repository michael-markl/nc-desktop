/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagreconciler.h"

#include "filetags.h"

#include <QSet>

namespace OCC
{

namespace
{

using TagSet = QSet<QString>;

constexpr auto maxTagBytes = 255;

TagSet toSet(const QStringList &tags)
{
    return {tags.cbegin(), tags.cend()};
}

QStringList toList(const TagSet &tags)
{
    return FileTags::normalized({tags.cbegin(), tags.cend()});
}

TagSet manageable(const QStringList &tags, const TagReconciler::ManageablePredicate &isManageableTag)
{
    auto result = TagSet{};
    for (const auto &tag : tags) {
        if (isManageableTag(tag)) {
            result.insert(tag.normalized(QString::NormalizationForm_C));
        }
    }
    return result;
}

// Adds the tags of @p others that the local side cannot store: their absence locally says nothing.
TagSet withUnstorableTags(TagSet localTags, const TagSet &others, const TagReconciler::StorablePredicate &isStorableLocally)
{
    for (const auto &tag : others) {
        if (!isStorableLocally(tag)) {
            localTags.insert(tag);
        }
    }
    return localTags;
}

}

TagReconciler::TagProblem TagReconciler::problemOf(const QString &tag)
{
    const auto normalizedTag = tag.normalized(QString::NormalizationForm_C);
    if (normalizedTag.isEmpty()) {
        return TagProblem::Empty;
    }
    if (normalizedTag.contains(u'\n') || normalizedTag.contains(u'\r') || normalizedTag.contains(QChar::Null)) {
        return TagProblem::LineBreak;
    }
    if (normalizedTag.contains(u',')) {
        return TagProblem::Comma;
    }
    if (normalizedTag != normalizedTag.trimmed()) {
        return TagProblem::OuterWhitespace;
    }
    if (normalizedTag.toUtf8().size() > maxTagBytes) {
        return TagProblem::TooLong;
    }
    return TagProblem::None;
}

bool TagReconciler::isManageable(const QString &tag)
{
    return problemOf(tag) == TagProblem::None;
}

bool TagReconciler::needsReconcile(const std::optional<QStringList> &base,
                                   const std::optional<QStringList> &localTags,
                                   const std::optional<QStringList> &remoteTags,
                                   const StorablePredicate &isStorableLocally,
                                   const ManageablePredicate &isManageableTag)
{
    const auto local = localTags ? std::optional<TagSet>(manageable(*localTags, isManageableTag)) : std::nullopt;
    const auto remote = remoteTags ? std::optional<TagSet>(manageable(*remoteTags, isManageableTag)) : std::nullopt;

    if (!base) {
        return (local && !local->isEmpty()) || (remote && !remote->isEmpty());
    }

    const auto baseSet = manageable(*base, isManageableTag);
    auto others = baseSet;
    if (remote) {
        others.unite(*remote);
    }
    const auto localDiffers = local && withUnstorableTags(*local, others, isStorableLocally) != baseSet;
    const auto remoteDiffers = remote && *remote != baseSet;
    return localDiffers || remoteDiffers;
}

TagReconciler::Plan TagReconciler::plan(const Input &input, const StorablePredicate &isStorableLocally, const ManageablePredicate &isManageableTag)
{
    const auto localSet = toSet(FileTags::normalized(input.localTags));
    auto local = TagSet{};
    for (const auto &tag : localSet) {
        if (isManageableTag(tag) && isStorableLocally(tag)) {
            local.insert(tag);
        }
    }
    const auto remote = manageable(input.remoteTags, isManageableTag);
    auto base = input.base ? std::optional<TagSet>(manageable(*input.base, isManageableTag)) : std::nullopt;

    const auto othersWith = [&remote](const std::optional<TagSet> &knownBase) {
        auto others = remote;
        if (knownBase) {
            others.unite(*knownBase);
        }
        return others;
    };

    // Lost-tags guard: a replaced file that misses tags of the base lost them, it did not remove them.
    if (input.contentTransferred && base) {
        const auto effectiveLocal = withUnstorableTags(local, othersWith(base), isStorableLocally);
        if (!effectiveLocal.contains(*base)) {
            base.reset();
        }
    }
    const auto others = othersWith(base);
    const auto effectiveLocal = withUnstorableTags(local, others, isStorableLocally);

    auto result = TagSet{};
    const auto candidates = TagSet{effectiveLocal}.unite(others);
    for (const auto &tag : candidates) {
        const auto inLocal = effectiveLocal.contains(tag);
        const auto inRemote = remote.contains(tag);
        const auto keep = base ? (inLocal && inRemote) || ((inLocal || inRemote) && !base->contains(tag)) : inLocal || inRemote;
        if (keep) {
            result.insert(tag);
        }
    }

    auto plan = Plan{};
    plan.result = toList(result);
    plan.baseUsed = base.has_value();

    // Local tags the server cannot hold stay as they are.
    auto newLocal = localSet - local;
    for (const auto &tag : std::as_const(result)) {
        if (isStorableLocally(tag)) {
            newLocal.insert(tag);
        }
    }
    if (newLocal != localSet) {
        plan.newLocalTags = toList(newLocal);
    }

    plan.remoteAdd = toList(result - remote);
    plan.remoteRemove = toList(remote - result);
    return plan;
}

QStringList TagReconciler::updatedBase(const std::optional<QStringList> &oldBase,
                                       const QStringList &localTagsAfter,
                                       const QStringList &remoteTagsAfter,
                                       const StorablePredicate &isStorableLocally,
                                       const ManageablePredicate &isManageableTag)
{
    const auto remote = manageable(remoteTagsAfter, isManageableTag);
    const auto base = oldBase ? manageable(*oldBase, isManageableTag) : TagSet{};
    // After a run, the tags the local side cannot store are exactly those the server has.
    const auto local = withUnstorableTags(manageable(localTagsAfter, isManageableTag), remote, isStorableLocally);

    auto newBase = TagSet{local}.intersect(remote);
    for (const auto &tag : base) {
        if (local.contains(tag) != remote.contains(tag)) {
            newBase.insert(tag);
        }
    }
    return toList(newBase);
}

}
