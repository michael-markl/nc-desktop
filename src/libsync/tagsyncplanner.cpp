/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagsyncplanner.h"

#include "filetags.h"
#include "tagreconciler.h"

#include <QHash>

using namespace Qt::StringLiterals;

namespace OCC
{

namespace
{

using Namespace = TagSyncPlanner::Namespace;

constexpr auto sharedPrefix = "shared/"_L1;
constexpr auto hiddenPrefix = "hidden/"_L1;
constexpr auto prefixLength = 7;
constexpr auto maxSystemTagBytes = 64;
constexpr auto allNamespaces = {Namespace::Personal, Namespace::Shared, Namespace::Hidden};

QStringList namesIn(const QStringList &localTags, Namespace ns)
{
    auto names = QStringList{};
    for (const auto &tag : localTags) {
        if (TagSyncPlanner::namespaceOf(tag) == ns) {
            names.append(TagSyncPlanner::nameOf(tag));
        }
    }
    return names;
}

QStringList tagsIn(const QStringList &localTags, Namespace ns)
{
    auto tags = QStringList{};
    for (const auto &tag : localTags) {
        if (TagSyncPlanner::namespaceOf(tag) == ns) {
            tags.append(tag);
        }
    }
    return tags;
}

QStringList inLocalForm(const QStringList &names, Namespace ns)
{
    auto tags = QStringList{};
    for (const auto &name : names) {
        tags.append(TagSyncPlanner::localTag(ns, name));
    }
    return tags;
}

// System tag names are unique ignoring case on the server; use the server's spelling where it has the tag.
QStringList canonical(const QStringList &names, const QStringList &serverNames)
{
    auto spelling = QHash<QString, QString>{};
    for (const auto &name : serverNames) {
        spelling.insert(name.toCaseFolded(), name);
    }
    auto result = QStringList{};
    for (const auto &name : names) {
        result.append(spelling.value(name.toCaseFolded(), name));
    }
    return result;
}

bool isSystem(Namespace ns)
{
    return ns != Namespace::Personal;
}

bool isEnabled(Namespace ns, const TagSyncPlanner::Options &options)
{
    switch (ns) {
    case Namespace::Personal:
        return options.personal;
    case Namespace::Shared:
        return options.shared;
    case Namespace::Hidden:
        return options.shared && options.hidden;
    }
    return false;
}

std::optional<RemoteSystemTags> systemTagsIn(const std::optional<RemoteSystemTags> &tags, Namespace ns)
{
    if (!tags) {
        return std::nullopt;
    }
    auto result = RemoteSystemTags{};
    for (const auto &tag : *tags) {
        if (tag.userVisible == (ns == Namespace::Shared)) {
            result.append(tag);
        }
    }
    return result;
}

QStringList namesOf(const RemoteSystemTags &tags)
{
    auto names = QStringList{};
    for (const auto &tag : tags) {
        names.append(tag.name);
    }
    return names;
}

std::optional<QStringList> remoteNames(const TagSyncPlanner::Input &input, Namespace ns)
{
    if (!isSystem(ns)) {
        return input.personalTags;
    }
    const auto tags = systemTagsIn(input.systemTags, ns);
    return tags ? std::optional<QStringList>(namesOf(*tags)) : std::nullopt;
}

TagReconciler::StorablePredicate storable(Namespace ns)
{
    return [ns](const QString &name) {
        return FileTags::isStorableLocally(TagSyncPlanner::localTag(ns, name));
    };
}

TagReconciler::ManageablePredicate manageable(Namespace ns)
{
    if (isSystem(ns)) {
        return &TagSyncPlanner::isSystemTagManageable;
    }
    return [](const QString &name) {
        return TagReconciler::isManageable(name) && !TagSyncPlanner::hasReservedPrefix(name);
    };
}

// Works on plans and const plans alike.
template<typename PlanType>
auto &planOf(PlanType &plan, Namespace ns)
{
    switch (ns) {
    case Namespace::Personal:
        return plan.personal;
    case Namespace::Shared:
        return plan.shared;
    case Namespace::Hidden:
        break;
    }
    return plan.hidden;
}

const QStringList &remoteAfterOf(const TagSyncPlanner::RemoteAfter &remoteAfter, Namespace ns)
{
    switch (ns) {
    case Namespace::Personal:
        return remoteAfter.personal;
    case Namespace::Shared:
        return remoteAfter.shared;
    case Namespace::Hidden:
        break;
    }
    return remoteAfter.hidden;
}

// Local tags of a system namespace whose prefix is not written in lower case.
bool hasNonCanonicalPrefix(const QStringList &localTags, Namespace ns)
{
    for (const auto &tag : localTags) {
        if (TagSyncPlanner::namespaceOf(tag) == ns && tag.left(prefixLength) != TagSyncPlanner::localTag(ns, QString{})) {
            return true;
        }
    }
    return false;
}

}

bool TagSyncPlanner::hasReservedPrefix(const QString &tag)
{
    return namespaceOf(tag) != Namespace::Personal;
}

TagSyncPlanner::Namespace TagSyncPlanner::namespaceOf(const QString &localTag)
{
    const auto prefix = localTag.left(prefixLength).toCaseFolded();
    if (prefix == sharedPrefix) {
        return Namespace::Shared;
    }
    if (prefix == hiddenPrefix) {
        return Namespace::Hidden;
    }
    return Namespace::Personal;
}

QString TagSyncPlanner::nameOf(const QString &localTag)
{
    return namespaceOf(localTag) == Namespace::Personal ? localTag : localTag.mid(prefixLength);
}

QString TagSyncPlanner::localTag(Namespace ns, const QString &name)
{
    switch (ns) {
    case Namespace::Personal:
        return name;
    case Namespace::Shared:
        return sharedPrefix + name;
    case Namespace::Hidden:
        break;
    }
    return hiddenPrefix + name;
}

bool TagSyncPlanner::isSystemTagManageable(const QString &name)
{
    return problemOf(sharedPrefix + name) == TagReconciler::TagProblem::None;
}

TagReconciler::TagProblem TagSyncPlanner::problemOf(const QString &localTag)
{
    using TagProblem = TagReconciler::TagProblem;
    const auto name = nameOf(localTag);
    if (!isSystem(namespaceOf(localTag))) {
        return TagReconciler::problemOf(name);
    }
    if (name.trimmed().isEmpty()) {
        return TagProblem::Empty;
    }
    if (name.contains(u'\n') || name.contains(u'\r') || name.contains(QChar::Null)) {
        return TagProblem::LineBreak;
    }
    if (name.toUtf8().size() > maxSystemTagBytes) {
        return TagProblem::TooLong;
    }
    return TagProblem::None;
}

QStringList TagSyncPlanner::localOnlyTags(const QStringList &localTags, const Options &options)
{
    auto result = QStringList{};
    for (const auto &tag : localTags) {
        if (isEnabled(namespaceOf(tag), options) && problemOf(tag) != TagReconciler::TagProblem::None) {
            result.append(tag);
        }
    }
    return FileTags::normalized(result);
}

bool TagSyncPlanner::needsReconcile(const std::optional<QStringList> &base,
                                    const std::optional<QStringList> &localTags,
                                    const std::optional<RemoteSystemTags> &systemTags,
                                    const Options &options)
{
    for (const auto ns : allNamespaces) {
        if (!isEnabled(ns, options)) {
            continue;
        }
        if (isSystem(ns) && localTags && hasNonCanonicalPrefix(*localTags, ns)) {
            return true;
        }
        const auto remote = isSystem(ns) ? remoteNames({base, {}, std::nullopt, systemTags, false}, ns) : std::nullopt;
        const auto spelling = remote.value_or(QStringList{});
        const auto baseNames = base ? std::optional<QStringList>(canonical(namesIn(*base, ns), spelling)) : std::nullopt;
        const auto localNames = localTags ? std::optional<QStringList>(canonical(namesIn(*localTags, ns), spelling)) : std::nullopt;
        // A local tag spelled differently from the server's tag is rewritten.
        if (localTags && localNames != namesIn(*localTags, ns)) {
            return true;
        }
        if (TagReconciler::needsReconcile(baseNames, localNames, remote, storable(ns), manageable(ns))) {
            return true;
        }
    }
    return false;
}

TagSyncPlanner::Plan TagSyncPlanner::plan(const Input &input, const Options &options)
{
    auto plan = Plan{};
    auto newLocal = QStringList{};
    for (const auto ns : allNamespaces) {
        const auto remote = remoteNames(input, ns);
        if (!isEnabled(ns, options) || !remote) {
            newLocal += tagsIn(input.localTags, ns);
            continue;
        }

        auto localNames = canonical(namesIn(input.localTags, ns), *remote);
        if (isSystem(ns)) {
            // Tags the user may not change on the server: a local removal is undone.
            const auto systemTags = systemTagsIn(input.systemTags, ns).value_or(RemoteSystemTags{});
            for (const auto &tag : systemTags) {
                if (!tag.canAssign && !localNames.contains(tag.name)) {
                    localNames.append(tag.name);
                }
            }
        }

        auto &namespacePlan = planOf(plan, ns);
        namespacePlan.planned = true;
        namespacePlan.base = input.base ? std::optional<QStringList>(canonical(namesIn(*input.base, ns), *remote)) : std::nullopt;
        const auto reconciled = TagReconciler::plan({namespacePlan.base, localNames, *remote, input.contentTransferred}, storable(ns), manageable(ns));
        namespacePlan.add = reconciled.remoteAdd;
        namespacePlan.remove = reconciled.remoteRemove;
        namespacePlan.baseUsed = reconciled.baseUsed;
        newLocal += inLocalForm(reconciled.newLocalTags.value_or(localNames), ns);
    }

    newLocal = FileTags::normalized(newLocal);
    if (newLocal != FileTags::normalized(input.localTags)) {
        plan.newLocalTags = newLocal;
    }
    return plan;
}

std::optional<QStringList> TagSyncPlanner::updatedBase(const Input &input, const Plan &plan, const QStringList &localTagsAfter, const RemoteAfter &remoteAfter)
{
    if (!plan.isPlanned()) {
        return input.base;
    }
    auto newBase = QStringList{};
    for (const auto ns : allNamespaces) {
        const auto &namespacePlan = planOf(plan, ns);
        if (!namespacePlan.planned) {
            if (input.base) {
                newBase += tagsIn(*input.base, ns);
            }
            continue;
        }
        const auto &remote = remoteAfterOf(remoteAfter, ns);
        const auto localNames = canonical(namesIn(localTagsAfter, ns), remote);
        const auto names =
            TagReconciler::updatedBase(namespacePlan.baseUsed ? namespacePlan.base : std::nullopt, localNames, remote, storable(ns), manageable(ns));
        newBase += inLocalForm(names, ns);
    }
    return FileTags::normalized(newBase);
}

}
