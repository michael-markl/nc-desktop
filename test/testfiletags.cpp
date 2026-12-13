/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetags.h"
#include "personaltagreconciler.h"

#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#include <sys/xattr.h>
#endif

#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#endif

using namespace OCC;
using namespace Qt::StringLiterals;

namespace
{

using Plan = PersonalTagReconciler::Plan;
using Input = PersonalTagReconciler::Input;
using OptionalTags = std::optional<QStringList>;

bool storableEverywhere(const QString &)
{
    return true;
}

// Stands in for a platform that cannot store a tag the server accepts.
bool storableExceptUnstorable(const QString &tag)
{
    return tag != u"unstorable"_s;
}

Plan planFor(const OptionalTags &base,
             const QStringList &local,
             const QStringList &remote,
             const PersonalTagReconciler::StorablePredicate &isStorable = storableEverywhere,
             bool contentTransferred = false)
{
    return PersonalTagReconciler::plan(Input{base, local, remote, contentTransferred}, isStorable);
}

// Tags the local file has after applying @p plan to @p local.
QStringList localAfter(const Plan &plan, const QStringList &local)
{
    return plan.newLocalTags ? *plan.newLocalTags : FileTags::normalized(local);
}

// Tags the server has after applying @p plan's additions and removals to @p remote.
QStringList remoteAfter(const Plan &plan, const QStringList &remote)
{
    auto tags = QSet<QString>{remote.cbegin(), remote.cend()};
    for (const auto &tag : plan.remoteAdd) {
        tags.insert(tag);
    }
    for (const auto &tag : plan.remoteRemove) {
        tags.remove(tag);
    }
    return FileTags::normalized({tags.cbegin(), tags.cend()});
}

#ifdef Q_OS_MACOS
QByteArray encodeMacEntries(const QStringList &entries)
{
    auto array = CFArrayCreateMutable(kCFAllocatorDefault, entries.size(), &kCFTypeArrayCallBacks);
    for (const auto &entry : entries) {
        const auto string = entry.toCFString();
        CFArrayAppendValue(array, string);
        CFRelease(string);
    }
    const auto data = CFPropertyListCreateData(kCFAllocatorDefault, array, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
    const auto result = QByteArray(reinterpret_cast<const char *>(CFDataGetBytePtr(data)), CFDataGetLength(data));
    CFRelease(data);
    CFRelease(array);
    return result;
}

QStringList decodeMacEntries(const QByteArray &bytes)
{
    const auto data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(bytes.constData()), bytes.size());
    const auto array = static_cast<CFArrayRef>(CFPropertyListCreateWithData(kCFAllocatorDefault, data, kCFPropertyListImmutable, nullptr, nullptr));
    auto result = QStringList{};
    for (auto index = CFIndex{0}; index < CFArrayGetCount(array); ++index) {
        result.append(QString::fromCFString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(array, index))));
    }
    CFRelease(array);
    CFRelease(data);
    return result;
}

constexpr auto macTagAttribute = "com.apple.metadata:_kMDItemUserTags";
#endif

}

class TestFileTags : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testNormalized()
    {
        QCOMPARE(FileTags::normalized({u"b"_s, u"a"_s, QString{}, u"b"_s, u"B"_s}), (QStringList{u"B"_s, u"a"_s, u"b"_s}));
        // Composed and decomposed spellings are the same tag.
        QCOMPARE(FileTags::normalized({u"a\u0308"_s, u"\u00e4"_s}), QStringList{u"\u00e4"_s});
    }

    void testXdgFormat()
    {
        QCOMPARE(FileTags::parseXdgTags("red,project"), (QStringList{u"project"_s, u"red"_s}));
        QCOMPARE(FileTags::parseXdgTags(" red , ,project,red\0"_ba), (QStringList{u"project"_s, u"red"_s}));
        QCOMPARE(FileTags::parseXdgTags(""), QStringList{});
        QCOMPARE(FileTags::parseXdgTags("\xc3\xa4rger"), QStringList{u"ärger"_s});
        QCOMPARE(FileTags::formatXdgTags({u"project"_s, u"red"_s}), "project,red"_ba);
        QCOMPARE(FileTags::parseXdgTags(FileTags::formatXdgTags({u"a b"_s, u"c&d"_s})), (QStringList{u"a b"_s, u"c&d"_s}));
    }

    void testStorability()
    {
        QVERIFY(FileTags::isStorableAsXdgTag(u"a b"_s));
        QVERIFY(!FileTags::isStorableAsXdgTag(u"a,b"_s));
        QVERIFY(!FileTags::isStorableAsXdgTag(u" a"_s));
        QVERIFY(!FileTags::isStorableAsXdgTag(u"a\nb"_s));
        QVERIFY(!FileTags::isStorableAsXdgTag(QString{}));

        QVERIFY(FileTags::isStorableAsMacTag(u"a,b"_s));
        QVERIFY(FileTags::isStorableAsMacTag(u" a"_s));
        QVERIFY(!FileTags::isStorableAsMacTag(u"a\nb"_s));
        QVERIFY(!FileTags::isStorableAsMacTag(QString{}));
    }

    void testMacEntryNames()
    {
        QCOMPARE(FileTags::tagNameFromMacEntry(u"Work"_s), u"Work"_s);
        QCOMPARE(FileTags::tagNameFromMacEntry(u"Work\n4"_s), u"Work"_s);
        QCOMPARE(FileTags::tagNameFromMacEntry(u"\n4"_s), QString{});
    }

    void testMergeMacTagEntriesKeepsColors()
    {
        const auto existing = QStringList{u"Red\n6"_s, u"Work"_s, u"Project\n4"_s};

        // Unchanged tags keep their entries byte for byte and in order.
        QCOMPARE(FileTags::mergeMacTagEntries(existing, {u"Project"_s, u"Red"_s, u"Work"_s}), existing);

        // A removed tag disappears, the others keep their color, new tags are appended without one.
        QCOMPARE(FileTags::mergeMacTagEntries(existing, {u"New"_s, u"Project"_s, u"Red"_s}), (QStringList{u"Red\n6"_s, u"Project\n4"_s, u"New"_s}));

        QCOMPARE(FileTags::mergeMacTagEntries(existing, {}), QStringList{});
        QCOMPARE(FileTags::mergeMacTagEntries({}, {u"A"_s, u"B"_s}), (QStringList{u"A"_s, u"B"_s}));

        // Duplicate entries for one name collapse into the first.
        QCOMPARE(FileTags::mergeMacTagEntries({u"Red\n6"_s, u"Red\n2"_s}, {u"Red"_s}), QStringList{u"Red\n6"_s});
    }

    void testIsManageable()
    {
        QVERIFY(PersonalTagReconciler::isManageable(u"tag"_s));
        QVERIFY(PersonalTagReconciler::isManageable(QString(255, u'a')));
        QVERIFY(!PersonalTagReconciler::isManageable(QString(256, u'a')));
        // 128 two-byte characters exceed 255 bytes of UTF-8.
        QVERIFY(!PersonalTagReconciler::isManageable(QString(128, QChar(0xE4))));
        QVERIFY(!PersonalTagReconciler::isManageable(QString{}));
        QVERIFY(!PersonalTagReconciler::isManageable(u"a\nb"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"a\rb"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"a"_s + QChar::Null));
        QVERIFY(!PersonalTagReconciler::isManageable(u"a,b"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u","_s));
        // Only the ASCII comma is excluded.
        QVERIFY(PersonalTagReconciler::isManageable(u"a\uFF0Cb"_s));
        // Spaces may only appear inside a tag.
        QVERIFY(PersonalTagReconciler::isManageable(u"two  spaces"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u" lead"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"trail "_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"tab\t"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"\u00A0nbsp"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u"ideographic\u3000"_s));
        QVERIFY(!PersonalTagReconciler::isManageable(u" "_s));
    }

    void testNeedsReconcile()
    {
        const auto t = QStringList{u"t"_s};
        const auto none = QStringList{};
        const auto unknown = OptionalTags{};

        QVERIFY(!PersonalTagReconciler::needsReconcile(unknown, unknown, unknown, storableEverywhere));
        QVERIFY(!PersonalTagReconciler::needsReconcile(unknown, none, none, storableEverywhere));
        QVERIFY(PersonalTagReconciler::needsReconcile(unknown, t, unknown, storableEverywhere));
        QVERIFY(PersonalTagReconciler::needsReconcile(unknown, unknown, t, storableEverywhere));

        QVERIFY(!PersonalTagReconciler::needsReconcile(t, t, t, storableEverywhere));
        QVERIFY(!PersonalTagReconciler::needsReconcile(t, t, unknown, storableEverywhere));
        QVERIFY(!PersonalTagReconciler::needsReconcile(none, none, none, storableEverywhere));
        QVERIFY(PersonalTagReconciler::needsReconcile(t, none, unknown, storableEverywhere));
        QVERIFY(PersonalTagReconciler::needsReconcile(t, unknown, none, storableEverywhere));
        QVERIFY(PersonalTagReconciler::needsReconcile(none, t, t, storableEverywhere));

        // A tag of the base the local side cannot store is not a local difference.
        const auto unstorable = QStringList{u"unstorable"_s};
        QVERIFY(!PersonalTagReconciler::needsReconcile(unstorable, none, unstorable, storableExceptUnstorable));
        QVERIFY(!PersonalTagReconciler::needsReconcile(unstorable, none, unknown, storableExceptUnstorable));

        // Tags the server cannot hold are ignored.
        QVERIFY(!PersonalTagReconciler::needsReconcile(none, QStringList{u"a\nb"_s}, none, storableEverywhere));
        QVERIFY(!PersonalTagReconciler::needsReconcile(none, QStringList{u"red,blue"_s}, none, storableEverywhere));
    }

    void testPlanTable_data()
    {
        QTest::addColumn<bool>("inLocal");
        QTest::addColumn<bool>("inRemote");
        QTest::addColumn<bool>("inBase");
        QTest::addColumn<bool>("kept");

        QTest::newRow("absent everywhere") << false << false << false << false;
        QTest::newRow("present everywhere") << true << true << true << true;
        QTest::newRow("added on both sides") << true << true << false << true;
        QTest::newRow("added locally") << true << false << false << true;
        QTest::newRow("added remotely") << false << true << false << true;
        QTest::newRow("removed on both sides") << false << false << true << false;
        QTest::newRow("removed locally") << false << true << true << false;
        QTest::newRow("removed remotely") << true << false << true << false;
    }

    void testPlanTable()
    {
        QFETCH(bool, inLocal);
        QFETCH(bool, inRemote);
        QFETCH(bool, inBase);
        QFETCH(bool, kept);

        const auto other = u"other"_s;
        const auto tag = u"t"_s;
        auto local = QStringList{other};
        auto remote = QStringList{other};
        auto base = QStringList{other};
        if (inLocal) {
            local.append(tag);
        }
        if (inRemote) {
            remote.append(tag);
        }
        if (inBase) {
            base.append(tag);
        }

        const auto plan = planFor(FileTags::normalized(base), FileTags::normalized(local), FileTags::normalized(remote));
        const auto expected = kept ? QStringList{other, tag} : QStringList{other};
        QCOMPARE(plan.result, expected);
        QCOMPARE(localAfter(plan, local), expected);
        QCOMPARE(remoteAfter(plan, remote), expected);
        QCOMPARE(plan.newLocalTags.has_value(), inLocal != kept);
        QCOMPARE(plan.remoteAdd, (kept && !inRemote) ? QStringList{tag} : QStringList{});
        QCOMPARE(plan.remoteRemove, (!kept && inRemote) ? QStringList{tag} : QStringList{});
        QVERIFY(plan.baseUsed);
    }

    void testUnknownBaseNeverRemoves()
    {
        const auto plan = planFor({}, {u"local"_s, u"both"_s}, {u"remote"_s, u"both"_s});
        const auto expected = QStringList{u"both"_s, u"local"_s, u"remote"_s};
        QCOMPARE(plan.result, expected);
        QCOMPARE(plan.newLocalTags, OptionalTags(expected));
        QCOMPARE(plan.remoteAdd, QStringList{u"local"_s});
        QVERIFY(plan.remoteRemove.isEmpty());
        QVERIFY(!plan.baseUsed);
    }

    void testNothingToDo()
    {
        const auto tags = QStringList{u"a"_s, u"b"_s};
        const auto plan = planFor(tags, tags, tags);
        QCOMPARE(plan.result, tags);
        QVERIFY(!plan.newLocalTags);
        QVERIFY(!plan.changesRemote());
    }

    void testUnmanageableTagsArePreserved()
    {
        // A local tag the server cannot hold stays on the local file and is never sent.
        const auto odd = u"line\nbreak"_s;
        auto plan = planFor(QStringList{u"a"_s}, {odd, u"a"_s}, {u"a"_s, u"b"_s});
        QCOMPARE(plan.newLocalTags, OptionalTags(FileTags::normalized({odd, u"a"_s, u"b"_s})));
        QVERIFY(!plan.changesRemote());

        // A Finder tag with a comma stays local, and others are added around it.
        plan = planFor(QStringList{}, {u"x,y"_s, u"a"_s}, {u"b"_s}, FileTags::isStorableAsMacTag);
        QCOMPARE(plan.newLocalTags, OptionalTags(FileTags::normalized({u"x,y"_s, u"a"_s, u"b"_s})));
        QCOMPARE(plan.remoteAdd, QStringList{u"a"_s});
        QVERIFY(plan.remoteRemove.isEmpty());

        // Removing it locally changes nothing on the server.
        plan = planFor(QStringList{u"a"_s, u"b"_s}, {u"a"_s, u"b"_s}, {u"a"_s, u"b"_s}, FileTags::isStorableAsMacTag);
        QVERIFY(!plan.newLocalTags);
        QVERIFY(!plan.changesRemote());
    }

    void testTagProblems()
    {
        using TagProblem = PersonalTagReconciler::TagProblem;
        QCOMPARE(PersonalTagReconciler::problemOf(u"two  spaces"_s), TagProblem::None);
        QCOMPARE(PersonalTagReconciler::problemOf(QString(255, u'a')), TagProblem::None);
        QCOMPARE(PersonalTagReconciler::problemOf(QString{}), TagProblem::Empty);
        QCOMPARE(PersonalTagReconciler::problemOf(QString(256, u'a')), TagProblem::TooLong);
        QCOMPARE(PersonalTagReconciler::problemOf(u"a\nb"_s), TagProblem::LineBreak);
        QCOMPARE(PersonalTagReconciler::problemOf(u"a"_s + QChar::Null), TagProblem::LineBreak);
        QCOMPARE(PersonalTagReconciler::problemOf(u"a,b"_s), TagProblem::Comma);
        QCOMPARE(PersonalTagReconciler::problemOf(u"trail "_s), TagProblem::OuterWhitespace);
        // The first problem found is reported.
        QCOMPARE(PersonalTagReconciler::problemOf(u" a,b"_s), TagProblem::Comma);

        // Only rejected tags stay local, sorted and in NFC.
        QCOMPARE(PersonalTagReconciler::localOnlyTags({u"ok"_s, u"x,y"_s, u" lead"_s, u"x,y"_s}), (QStringList{u" lead"_s, u"x,y"_s}));
        QCOMPARE(PersonalTagReconciler::localOnlyTags({u"ok"_s}), QStringList{});
        QCOMPARE(PersonalTagReconciler::localOnlyTags({u"e\u0301,"_s}), QStringList{u"\u00e9,"_s});
    }

    void testTagsNotStorableLocally()
    {
        const auto unstorable = u"unstorable"_s;

        // Never written locally and never treated as a local removal.
        auto plan = planFor(QStringList{unstorable}, {}, {unstorable}, storableExceptUnstorable);
        QCOMPARE(plan.result, QStringList{unstorable});
        QVERIFY(!plan.newLocalTags);
        QVERIFY(!plan.changesRemote());

        plan = planFor({}, {u"a"_s}, {unstorable}, storableExceptUnstorable);
        QVERIFY(!plan.newLocalTags);
        QCOMPARE(plan.remoteAdd, QStringList{u"a"_s});
        QVERIFY(plan.remoteRemove.isEmpty());

        // Removed remotely: it simply disappears from the result.
        plan = planFor(QStringList{unstorable}, {}, {}, storableExceptUnstorable);
        QCOMPARE(plan.result, QStringList{});
        QVERIFY(!plan.newLocalTags);
        QVERIFY(!plan.changesRemote());
    }

    void testLostTagsGuard()
    {
        const auto tags = QStringList{u"a"_s, u"b"_s};

        // Content transferred and every local tag gone: restore instead of removing remotely.
        auto plan = planFor(tags, {}, tags, storableEverywhere, true);
        QCOMPARE(plan.result, tags);
        QCOMPARE(plan.newLocalTags, OptionalTags(tags));
        QVERIFY(!plan.changesRemote());
        QVERIFY(!plan.baseUsed);

        // A transferred file missing only some tags lost them too.
        plan = planFor(tags, {u"a"_s}, tags, storableEverywhere, true);
        QCOMPARE(plan.result, tags);
        QVERIFY(!plan.changesRemote());

        // Without a transfer, removing tags is a deliberate change.
        plan = planFor(tags, {}, tags, storableEverywhere, false);
        QCOMPARE(plan.result, QStringList{});
        QCOMPARE(plan.remoteRemove, tags);

        // A transfer with every base tag in place still propagates a remote removal.
        plan = planFor(tags, tags, {u"a"_s}, storableEverywhere, true);
        QCOMPARE(plan.result, QStringList{u"a"_s});
        QCOMPARE(plan.newLocalTags, OptionalTags(QStringList{u"a"_s}));
        QVERIFY(plan.baseUsed);
    }

    void testUpdatedBase()
    {
        const auto a = u"a"_s;
        const auto b = u"b"_s;

        QCOMPARE(PersonalTagReconciler::updatedBase(QStringList{}, {a, b}, {a, b}, storableEverywhere), (QStringList{a, b}));
        QCOMPARE(PersonalTagReconciler::updatedBase(std::nullopt, {a, b}, {a}, storableEverywhere), QStringList{a});

        // A side that still differs keeps the old entry.
        QCOMPARE(PersonalTagReconciler::updatedBase(QStringList{b}, {a}, {a, b}, storableEverywhere), (QStringList{a, b}));
        QCOMPARE(PersonalTagReconciler::updatedBase(QStringList{}, {a}, {a, b}, storableEverywhere), QStringList{a});

        // A remote tag the local side cannot store counts as present on both sides.
        QCOMPARE(PersonalTagReconciler::updatedBase(QStringList{}, {a}, {a, u"unstorable"_s}, storableExceptUnstorable),
                 FileTags::normalized({a, u"unstorable"_s}));

        // Once removed remotely, such a tag leaves the base, so it is not reported as removed again.
        QCOMPARE(PersonalTagReconciler::updatedBase(QStringList{a, u"unstorable"_s}, {a}, {a}, storableExceptUnstorable), QStringList{a});
    }

    // Checks the safety invariants for every combination of three tags, one of which the local side
    // cannot store, in local, remote and base, with and without a content transfer.
    void testInvariantsExhaustively()
    {
        const auto unstorable = u"unstorable"_s;
        const auto universe = QStringList{u"a"_s, u"b"_s, unstorable};
        auto subsets = QList<QStringList>{};
        for (auto mask = 0; mask < (1 << universe.size()); ++mask) {
            auto subset = QStringList{};
            for (auto index = 0; index < universe.size(); ++index) {
                if (mask & (1 << index)) {
                    subset.append(universe.at(index));
                }
            }
            subsets.append(FileTags::normalized(subset));
        }
        auto bases = QList<OptionalTags>{std::nullopt};
        for (const auto &subset : subsets) {
            bases.append(subset);
        }
        const auto isStorable = storableExceptUnstorable;

        for (const auto transferred : {false, true}) {
            for (const auto &base : bases) {
                for (const auto &remote : subsets) {
                    for (const auto &local : subsets) {
                        if (local.contains(unstorable)) {
                            continue;
                        }
                        const auto plan = planFor(base, local, remote, isStorable, transferred);
                        const auto newLocal = localAfter(plan, local);
                        const auto newRemote = remoteAfter(plan, remote);
                        QCOMPARE(newRemote, plan.result);
                        QVERIFY(!newLocal.contains(unstorable));

                        for (const auto &tag : universe) {
                            const auto removed = (local.contains(tag) || remote.contains(tag)) && !plan.result.contains(tag);
                            if (removed) {
                                QVERIFY2(base && base->contains(tag), "removed without a base entry");
                                QVERIFY2(!(local.contains(tag) && remote.contains(tag)), "removed although both sides have it");
                            }
                            if (!plan.baseUsed) {
                                QVERIFY2(!removed, "removed without a usable base");
                            }
                        }

                        // Applying the plan reaches a fixed point: the next run changes nothing.
                        const auto newBase = PersonalTagReconciler::updatedBase(plan.baseUsed ? base : std::nullopt, newLocal, newRemote, isStorable);
                        QVERIFY(!PersonalTagReconciler::needsReconcile(newBase, newLocal, newRemote, isStorable));
                        const auto next = planFor(newBase, newLocal, newRemote, isStorable);
                        QVERIFY(!next.newLocalTags);
                        QVERIFY(!next.changesRemote());
                    }
                }
            }
        }
    }

    void testLocalTagsOnDisk()
    {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"file.txt"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("content");
        file.close();

        const auto initial = FileTags::readLocalTags(path);
        if (!initial || !FileTags::writeLocalTags(path, {u"probe"_s})) {
            QSKIP("The temporary directory does not support user extended attributes");
        }
        QCOMPARE(*initial, QStringList{});

        QVERIFY(FileTags::writeLocalTags(path, {u"red"_s, u"project"_s, u"ärger"_s}));
        QCOMPARE(FileTags::readLocalTags(path), OptionalTags(FileTags::normalized({u"red"_s, u"project"_s, u"ärger"_s})));

        const auto copy = dir.filePath(u"copy.txt"_s);
        QVERIFY(QFile::copy(path, copy));
        QVERIFY(FileTags::writeLocalTags(copy, {}));
        QVERIFY(FileTags::copyLocalTags(path, copy));
        QCOMPARE(FileTags::readLocalTags(copy), FileTags::readLocalTags(path));

        // Removing all tags removes the attribute; a missing attribute reads as no tags.
        QVERIFY(FileTags::writeLocalTags(path, {}));
        QCOMPARE(FileTags::readLocalTags(path), OptionalTags(QStringList{}));
        QVERIFY(FileTags::writeLocalTags(path, {}));

        // Copying from a file without tags leaves the target alone.
        QVERIFY(FileTags::copyLocalTags(path, copy));
        QVERIFY(!FileTags::readLocalTags(copy)->isEmpty());

        // A missing file cannot be read, which is different from having no tags.
        QCOMPARE(FileTags::readLocalTags(dir.filePath(u"missing"_s)), OptionalTags{});
#else
        QCOMPARE(FileTags::readLocalTags(QDir::tempPath()), OptionalTags{});
        QSKIP("No local tag storage on this platform");
#endif
    }

    void testLinuxAttributeFormat()
    {
#ifdef Q_OS_LINUX
        QTemporaryDir dir;
        const auto path = dir.filePath(u"file.txt"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        const auto encodedPath = QFile::encodeName(path);
        const auto value = " red, project ,,"_ba;
        if (setxattr(encodedPath.constData(), "user.xdg.tags", value.constData(), value.size(), 0) != 0) {
            QSKIP("The temporary directory does not support user extended attributes");
        }
        QCOMPARE(FileTags::readLocalTags(path), OptionalTags(QStringList{u"project"_s, u"red"_s}));

        QVERIFY(FileTags::writeLocalTags(path, {u"red"_s, u"blue"_s}));
        char buffer[64] = {};
        const auto size = getxattr(encodedPath.constData(), "user.xdg.tags", buffer, sizeof(buffer));
        QCOMPARE(QByteArray(buffer, static_cast<int>(size)), "blue,red"_ba);
#else
        QSKIP("Linux only");
#endif
    }

    void testMacColorsArePreserved()
    {
#ifdef Q_OS_MACOS
        QTemporaryDir dir;
        const auto path = dir.filePath(u"file.txt"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();

        const auto encodedPath = QFile::encodeName(path);
        const auto value = encodeMacEntries({u"Red\n6"_s, u"Work"_s, u"Project\n4"_s});
        QCOMPARE(setxattr(encodedPath.constData(), macTagAttribute, value.constData(), value.size(), 0, 0), 0);
        QCOMPARE(FileTags::readLocalTags(path), OptionalTags(QStringList{u"Project"_s, u"Red"_s, u"Work"_s}));

        QVERIFY(FileTags::writeLocalTags(path, {u"Red"_s, u"Project"_s, u"New"_s}));

        const auto size = getxattr(encodedPath.constData(), macTagAttribute, nullptr, 0, 0, 0);
        QVERIFY(size > 0);
        auto written = QByteArray(size, Qt::Uninitialized);
        QCOMPARE(getxattr(encodedPath.constData(), macTagAttribute, written.data(), written.size(), 0, 0), size);
        QCOMPARE(decodeMacEntries(written), (QStringList{u"Red\n6"_s, u"Project\n4"_s, u"New"_s}));

        // Content that is not an array of strings is never overwritten.
        const auto foreign = "not a property list"_ba;
        QCOMPARE(setxattr(encodedPath.constData(), macTagAttribute, foreign.constData(), foreign.size(), 0, 0), 0);
        QCOMPARE(FileTags::readLocalTags(path), OptionalTags{});
        QVERIFY(!FileTags::writeLocalTags(path, {u"Red"_s}));
#else
        QSKIP("macOS only");
#endif
    }
};

QTEST_GUILESS_MAIN(TestFileTags)
#include "testfiletags.moc"
