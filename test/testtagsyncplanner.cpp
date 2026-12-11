/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetags.h"
#include "tagsyncplanner.h"

#include <QtTest>

using namespace OCC;
using namespace Qt::StringLiterals;

namespace
{

using Namespace = TagSyncPlanner::Namespace;
using OptionalTags = std::optional<QStringList>;

RemoteSystemTag visibleTag(const QString &id, const QString &name, bool canAssign = true)
{
    return {id, name, true, canAssign};
}

RemoteSystemTag hiddenTag(const QString &id, const QString &name)
{
    return {id, name, false, true};
}

TagSyncPlanner::Options sharedOnly()
{
    return {false, true, false};
}

TagSyncPlanner::Options everything()
{
    return {true, true, true};
}

TagSyncPlanner::Input
input(const OptionalTags &base, const QStringList &local, const std::optional<RemoteSystemTags> &systemTags, const OptionalTags &personalTags = std::nullopt)
{
    return {base, local, personalTags, systemTags, false};
}

}

class TestTagSyncPlanner : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        if (!FileTags::isLocalStorageSupported()) {
            QSKIP("No local tag storage on this platform");
        }
    }

    void testPrefixes()
    {
        QCOMPARE(TagSyncPlanner::namespaceOf(u"Work"_s), Namespace::Personal);
        QCOMPARE(TagSyncPlanner::namespaceOf(u"shared:Work"_s), Namespace::Shared);
        QCOMPARE(TagSyncPlanner::namespaceOf(u"Shared:Work"_s), Namespace::Shared);
        QCOMPARE(TagSyncPlanner::namespaceOf(u"HIDDEN:Work"_s), Namespace::Hidden);
        QCOMPARE(TagSyncPlanner::namespaceOf(u"not shared:Work"_s), Namespace::Personal);
        QCOMPARE(TagSyncPlanner::nameOf(u"Shared:Work"_s), u"Work"_s);
        QCOMPARE(TagSyncPlanner::nameOf(u"Work"_s), u"Work"_s);
        QCOMPARE(TagSyncPlanner::localTag(Namespace::Hidden, u"Work"_s), u"hidden:Work"_s);
        QVERIFY(TagSyncPlanner::hasReservedPrefix(u"hidden:"_s));
        QVERIFY(!TagSyncPlanner::hasReservedPrefix(u"hidden"_s));
    }

    void testSystemTagManageability()
    {
        QVERIFY(TagSyncPlanner::isSystemTagManageable(u"a,b"_s));
        QVERIFY(TagSyncPlanner::isSystemTagManageable(QString(64, u'a')));
        QVERIFY(!TagSyncPlanner::isSystemTagManageable(QString(65, u'a')));
        QVERIFY(!TagSyncPlanner::isSystemTagManageable(u" "_s));
        QVERIFY(!TagSyncPlanner::isSystemTagManageable(u"a\nb"_s));
    }

    void testLocalOnlyTags()
    {
        using TagProblem = TagReconciler::TagProblem;
        const auto longName = QString(65, u'x');

        // Each namespace has its server's rules: system tags may contain commas but are shorter.
        QCOMPARE(TagSyncPlanner::problemOf(u"a,b"_s), TagProblem::Comma);
        QCOMPARE(TagSyncPlanner::problemOf(u"trail "_s), TagProblem::OuterWhitespace);
        QCOMPARE(TagSyncPlanner::problemOf(u"shared:a,b"_s), TagProblem::None);
        QCOMPARE(TagSyncPlanner::problemOf(u"shared:"_s + longName), TagProblem::TooLong);
        QCOMPARE(TagSyncPlanner::problemOf(longName), TagProblem::None);
        QCOMPARE(TagSyncPlanner::problemOf(u"hidden: "_s), TagProblem::Empty);
        QCOMPARE(TagSyncPlanner::problemOf(u"shared:a\nb"_s), TagProblem::LineBreak);

        // Only tags of enabled namespaces are reported, sorted and in NFC.
        const auto local = QStringList{u"ok"_s, u"x,y"_s, u"shared:"_s + longName, u"hidden:\n"_s, u"e\u0301,"_s, u"x,y"_s};
        QCOMPARE(TagSyncPlanner::localOnlyTags(local, everything()),
                 FileTags::normalized({u"x,y"_s, u"shared:"_s + longName, u"hidden:\n"_s, u"\u00e9,"_s}));
        QCOMPARE(TagSyncPlanner::localOnlyTags(local, sharedOnly()), QStringList{u"shared:"_s + longName});
        QCOMPARE(TagSyncPlanner::localOnlyTags(local, {true, false, false}), FileTags::normalized({u"x,y"_s, u"\u00e9,"_s}));
        QCOMPARE(TagSyncPlanner::localOnlyTags({u"ok"_s, u"shared:fine"_s}, everything()), QStringList{});
    }

    void testFirstSyncUnitesBothSides()
    {
        const auto plan =
            TagSyncPlanner::plan(input(std::nullopt, {u"shared:local"_s, u"personal"_s}, RemoteSystemTags{visibleTag(u"1"_s, u"remote"_s)}), sharedOnly());

        QVERIFY(plan.shared.planned);
        QVERIFY(!plan.personal.planned);
        QCOMPARE(plan.shared.add, QStringList{u"local"_s});
        QVERIFY(plan.shared.remove.isEmpty());
        QCOMPARE(plan.newLocalTags, OptionalTags(FileTags::normalized({u"personal"_s, u"shared:local"_s, u"shared:remote"_s})));
    }

    void testRemovalsUseTheBase()
    {
        const auto base = QStringList{u"shared:a"_s, u"shared:b"_s};
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"a"_s), visibleTag(u"2"_s, u"b"_s)};

        // Removed locally.
        auto plan = TagSyncPlanner::plan(input(base, {u"shared:a"_s}, tags), sharedOnly());
        QCOMPARE(plan.shared.remove, QStringList{u"b"_s});
        QVERIFY(!plan.newLocalTags);

        // Removed on the server.
        plan = TagSyncPlanner::plan(input(base, base, RemoteSystemTags{visibleTag(u"1"_s, u"a"_s)}), sharedOnly());
        QVERIFY(plan.shared.remove.isEmpty());
        QCOMPARE(plan.newLocalTags, OptionalTags(QStringList{u"shared:a"_s}));
    }

    void testNamesCompareIgnoringCase()
    {
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"Work"_s)};

        auto plan = TagSyncPlanner::plan(input(std::nullopt, {u"shared:work"_s}, tags), sharedOnly());
        QVERIFY(plan.shared.add.isEmpty());
        QCOMPARE(plan.newLocalTags, OptionalTags(QStringList{u"shared:Work"_s}));

        // A prefix in another case is written in lower case.
        plan = TagSyncPlanner::plan(input(QStringList{u"shared:Work"_s}, {u"Shared:Work"_s}, tags), sharedOnly());
        QVERIFY(plan.shared.add.isEmpty());
        QVERIFY(plan.shared.remove.isEmpty());
        QCOMPARE(plan.newLocalTags, OptionalTags(QStringList{u"shared:Work"_s}));
        QVERIFY(TagSyncPlanner::needsReconcile(QStringList{u"shared:Work"_s}, QStringList{u"Shared:Work"_s}, tags, sharedOnly()));
        QVERIFY(TagSyncPlanner::needsReconcile(QStringList{u"shared:Work"_s}, QStringList{u"shared:work"_s}, tags, sharedOnly()));
    }

    void testTagsTheUserMayNotAssignAreReadOnly()
    {
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"Approved"_s, false)};

        // Removed locally: comes back, the server is not asked.
        const auto plan = TagSyncPlanner::plan(input(QStringList{u"shared:Approved"_s}, {}, tags), sharedOnly());
        QVERIFY(plan.shared.remove.isEmpty());
        QCOMPARE(plan.newLocalTags, OptionalTags(QStringList{u"shared:Approved"_s}));
    }

    void testHiddenTagsOnlyWhenEnabled()
    {
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"Work"_s), hiddenTag(u"2"_s, u"Retention"_s)};
        const auto local = QStringList{u"hidden:Local"_s};

        // Off: hidden tags on either side are left alone.
        auto plan = TagSyncPlanner::plan(input(std::nullopt, local, tags), sharedOnly());
        QVERIFY(!plan.hidden.planned);
        QCOMPARE(plan.newLocalTags, OptionalTags(FileTags::normalized({u"hidden:Local"_s, u"shared:Work"_s})));

        // On: synchronized like shared tags.
        plan = TagSyncPlanner::plan(input(std::nullopt, local, tags), everything());
        QVERIFY(plan.hidden.planned);
        QCOMPARE(plan.hidden.add, QStringList{u"Local"_s});
        QCOMPARE(plan.newLocalTags, OptionalTags(FileTags::normalized({u"hidden:Local"_s, u"hidden:Retention"_s, u"shared:Work"_s})));

        // Hidden tags need shared tags to be on.
        plan = TagSyncPlanner::plan(input(std::nullopt, local, tags), {false, false, true});
        QVERIFY(!plan.hidden.planned);
    }

    void testUnknownServerSideIsLeftAlone()
    {
        const auto plan = TagSyncPlanner::plan(input(QStringList{u"shared:a"_s}, {}, std::nullopt), sharedOnly());
        QVERIFY(!plan.isPlanned());
        QVERIFY(!plan.newLocalTags);
    }

    void testNamespacesStaySeparate()
    {
        const auto in = input(QStringList{u"Personal"_s, u"shared:Shared"_s},
                              {u"Personal"_s, u"shared:Shared"_s, u"New"_s},
                              RemoteSystemTags{visibleTag(u"1"_s, u"Shared"_s)},
                              QStringList{u"Personal"_s, u"shared:legacy"_s});
        const auto plan = TagSyncPlanner::plan(in, everything());

        QCOMPARE(plan.personal.add, QStringList{u"New"_s});
        QVERIFY(plan.personal.remove.isEmpty());
        QVERIFY(plan.shared.add.isEmpty());
        // A personal tag with a reserved prefix is never written locally as a personal tag.
        QVERIFY(!plan.newLocalTags);
    }

    void testOverlongAndUnstorableTags()
    {
        // Too long for a system tag: stays local, never sent.
        const auto longName = QString(65, u'x');
        auto plan = TagSyncPlanner::plan(input(std::nullopt, {u"shared:"_s + longName}, RemoteSystemTags{}), sharedOnly());
        QVERIFY(plan.shared.add.isEmpty());
        QVERIFY(!plan.newLocalTags);

        // A server tag Linux cannot store: never written locally, never removed for missing locally.
        if (FileTags::isStorableLocally(u"shared:a,b"_s)) {
            QSKIP("Commas can be stored locally on this platform");
        }
        plan = TagSyncPlanner::plan(input(QStringList{u"shared:a,b"_s}, {}, RemoteSystemTags{visibleTag(u"1"_s, u"a,b"_s)}), sharedOnly());
        QVERIFY(plan.shared.remove.isEmpty());
        QVERIFY(!plan.newLocalTags);
    }

    void testUpdatedBaseKeepsUnplannedNamespaces()
    {
        const auto in = input(QStringList{u"Personal"_s, u"shared:Old"_s}, {u"Personal"_s, u"shared:Old"_s, u"shared:New"_s}, RemoteSystemTags{});
        const auto plan = TagSyncPlanner::plan(in, sharedOnly());
        QCOMPARE(plan.shared.add, QStringList{u"New"_s});
        QCOMPARE(plan.shared.remove, QStringList{});

        // "Old" was removed on the server while the client added "New".
        const auto local = QStringList{u"Personal"_s, u"shared:New"_s};
        const auto base = TagSyncPlanner::updatedBase(in, plan, local, {{}, {u"New"_s}, {}});
        QCOMPARE(base, OptionalTags(FileTags::normalized({u"Personal"_s, u"shared:New"_s})));

        // Nothing planned: the base stays as it was.
        const auto unplanned = TagSyncPlanner::plan(in, {});
        QCOMPARE(TagSyncPlanner::updatedBase(in, unplanned, local, {}), in.base);
    }

    void testNeedsReconcile()
    {
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"Work"_s)};
        QVERIFY(!TagSyncPlanner::needsReconcile(QStringList{u"shared:Work"_s}, QStringList{u"shared:Work"_s}, tags, sharedOnly()));
        QVERIFY(TagSyncPlanner::needsReconcile(QStringList{}, QStringList{}, tags, sharedOnly()));
        QVERIFY(TagSyncPlanner::needsReconcile(QStringList{u"shared:Work"_s}, QStringList{}, std::nullopt, sharedOnly()));
        // A new download: local tags not read yet, but the server has tags.
        QVERIFY(TagSyncPlanner::needsReconcile(std::nullopt, std::nullopt, tags, sharedOnly()));
        // Nothing enabled, nothing to do.
        QVERIFY(!TagSyncPlanner::needsReconcile(std::nullopt, QStringList{u"shared:Work"_s}, tags, {}));
        // Personal tags on the server are unknown at discovery; only local changes count.
        QVERIFY(TagSyncPlanner::needsReconcile(QStringList{}, QStringList{u"Personal"_s}, std::nullopt, {true, false, false}));
        QVERIFY(!TagSyncPlanner::needsReconcile(QStringList{}, QStringList{u"shared:x"_s}, std::nullopt, {true, false, false}));
    }

    // Applying a plan and then planning again changes nothing.
    void testPlansReachAFixedPoint()
    {
        const auto tags = RemoteSystemTags{visibleTag(u"1"_s, u"a"_s), visibleTag(u"2"_s, u"Locked"_s, false), hiddenTag(u"3"_s, u"h"_s)};
        const auto in = input(QStringList{u"shared:a"_s, u"shared:Locked"_s}, {u"shared:A"_s, u"shared:b"_s, u"Personal"_s}, tags, QStringList{});
        const auto plan = TagSyncPlanner::plan(in, everything());
        const auto localAfter = plan.newLocalTags.value_or(in.localTags);

        auto shared = QStringList{u"a"_s, u"Locked"_s};
        shared += plan.shared.add;
        auto personal = plan.personal.add;
        auto hidden = QStringList{u"h"_s};
        const auto base = TagSyncPlanner::updatedBase(in, plan, localAfter, {personal, shared, hidden});

        auto systemAfter =
            RemoteSystemTags{visibleTag(u"1"_s, u"a"_s), visibleTag(u"2"_s, u"Locked"_s, false), hiddenTag(u"3"_s, u"h"_s), visibleTag(u"4"_s, u"b"_s)};
        const auto next = TagSyncPlanner::plan(input(base, localAfter, systemAfter, personal), everything());
        QVERIFY(next.personal.add.isEmpty());
        QVERIFY(next.shared.add.isEmpty());
        QVERIFY(next.shared.remove.isEmpty());
        QVERIFY(next.hidden.add.isEmpty());
        QVERIFY(!next.newLocalTags);
        QVERIFY(!TagSyncPlanner::needsReconcile(base, localAfter, systemAfter, everything()));
    }
};

QTEST_GUILESS_MAIN(TestTagSyncPlanner)
#include "testtagsyncplanner.moc"
