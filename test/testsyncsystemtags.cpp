/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fakepersonaltagsserver.h"
#include "fakesystemtagsserver.h"
#include "filetags.h"
#include "syncenginetestutils.h"

#include <QtTest>

using namespace Qt::StringLiterals;
using namespace OCC;

class TestSyncSystemTags : public QObject
{
    Q_OBJECT

    QStringList localTags(FakeFolder &fakeFolder, const QString &path)
    {
        return FileTags::readLocalTags(fakeFolder.localPath() + path).value_or(QStringList{u"<unreadable>"_s});
    }

    void setLocalTags(FakeFolder &fakeFolder, const QString &path, const QStringList &tags)
    {
        QVERIFY(FileTags::writeLocalTags(fakeFolder.localPath() + path, tags));
    }

    std::optional<QStringList> tagBase(FakeFolder &fakeFolder, const QString &path)
    {
        SyncJournalFileRecord record;
        if (!fakeFolder.syncJournal().getFileRecord(path, &record) || !record.isValid()) {
            return QStringList{u"<no record>"_s};
        }
        return record._tagBase;
    }

    void setUp(FakeFolder &fakeFolder, FakeSystemTagsServer &server, bool shared = true, bool hidden = false, bool personal = false)
    {
        fakeFolder.setServerOverride([&server, &fakeFolder](QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData) {
            return server.handle(op, request, outgoingData, &fakeFolder.syncEngine());
        });
        auto options = fakeFolder.syncEngine().syncOptions();
        options._syncPersonalTags = personal;
        options._syncSharedTags = shared;
        options._syncHiddenTags = hidden;
        fakeFolder.syncEngine().setSyncOptions(options);
    }

    bool tagsSupportedIn(const QString &directory)
    {
        if (!FileTags::isLocalStorageSupported()) {
            return false;
        }
        QFile probe(directory + u"/.tagprobe"_s);
        if (!probe.open(QIODevice::WriteOnly)) {
            return false;
        }
        probe.close();
        const auto supported = FileTags::writeLocalTags(probe.fileName(), {u"probe"_s});
        probe.remove();
        return supported;
    }

    TagSyncResult syncAndGetResult(FakeFolder &fakeFolder)
    {
        QSignalSpy spy(&fakeFolder.syncEngine(), &SyncEngine::tagSyncFinished);
        fakeFolder.syncOnce();
        return spy.isEmpty() ? TagSyncResult{} : spy.constLast().constFirst().value<TagSyncResult>();
    }

private Q_SLOTS:
    void initTestCase()
    {
        Logger::instance()->setLogFlush(true);
        Logger::instance()->setLogDebug(true);
        QStandardPaths::setTestModeEnabled(true);
    }

    void init()
    {
        QTemporaryDir dir;
        if (!tagsSupportedIn(dir.path())) {
            QSKIP("Local tags cannot be stored on this platform or file system");
        }
    }

    void testServerTagsAppearLocally()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);

        server.assign(u"A/a1"_s, u"Work"_s);
        server.assign(u"B"_s, u"Folder"_s);
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Work"_s});
        QCOMPARE(localTags(fakeFolder, u"B"_s), QStringList{u"shared/Folder"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>(QStringList{u"shared/Work"_s}));
        QCOMPARE(server.relationRequests, 0);
    }

    void testATagChangeAloneListsOnlyTheChangedFolders()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        QVERIFY(fakeFolder.syncOnce());

        // Nothing changed: no folder below the root is listed.
        server.listedPaths.clear();
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(!server.listedPaths.contains(u"A"_s));
        QVERIFY(!server.listedPaths.contains(u"B"_s));

        // A tag change without any content change lists the folder that holds the file.
        server.assign(u"B/b1"_s, u"Project"_s);
        server.listedPaths.clear();
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"B/b1"_s), QStringList{u"shared/Project"_s});
        QVERIFY(server.listedPaths.contains(u"B"_s));
        QVERIFY(!server.listedPaths.contains(u"A"_s));
    }

    void testLocalChangesReachTheServer()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.createTag(u"Work"_s);
        QVERIFY(fakeFolder.syncOnce());

        // An existing tag is assigned, a new one is created.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"shared/Work"_s, u"shared/New"_s, u"Personal"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(u"A/a1"_s), (QStringList{u"New"_s, u"Work"_s}));
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), FileTags::normalized({u"Personal"_s, u"shared/New"_s, u"shared/Work"_s}));

        // A local removal is removed on the server; the personal tag stays untouched.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"shared/New"_s, u"Personal"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"New"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), FileTags::normalized({u"Personal"_s, u"shared/New"_s}));
    }

    void testNamesAndPrefixesIgnoreCase()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.createTag(u"Work"_s);
        QVERIFY(fakeFolder.syncOnce());

        setLocalTags(fakeFolder, u"A/a1"_s, {u"Shared/work"_s});
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"Work"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Work"_s});
    }

    void testServerRenameBecomesALocalRename()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.assign(u"A/a1"_s, u"Work"_s);
        QVERIFY(fakeFolder.syncOnce());

        server.renameTag(server.tagId(u"Work"_s), u"Projects"_s);
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Projects"_s});
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"Projects"_s});
    }

    void testTagsTheUserMayNotAssignComeBack()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.createTag(u"Approved"_s, true, false);
        server.assign(u"A/a1"_s, u"Approved"_s);
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Approved"_s});

        setLocalTags(fakeFolder, u"A/a1"_s, {});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Approved"_s});
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"Approved"_s});
        QCOMPARE(server.relationRequests, 0);
    }

    void testForbiddenCreationIsReportedAndKeptLocally()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.creationForbidden = true;
        QVERIFY(fakeFolder.syncOnce());

        setLocalTags(fakeFolder, u"A/a1"_s, {u"shared/Brand"_s});
        const auto result = syncAndGetResult(fakeFolder);

        QCOMPARE(result.unsharedTags, 1);
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"shared/Brand"_s});
    }

    void testSharedTagsTheServerRejectsAreReported()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        QVERIFY(fakeFolder.syncOnce());

        // System tag names are at most 64 bytes.
        const auto tooLong = u"shared/"_s + QString(65, u'x');
        setLocalTags(fakeFolder, u"A/a1"_s, {tooLong, u"shared/Fine"_s});
        const auto result = syncAndGetResult(fakeFolder);

        QCOMPARE(result.localOnlyTags, (QMap<QString, QStringList>{{tooLong, {fakeFolder.localPath() + u"A/a1"_s}}}));
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"Fine"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), FileTags::normalized({tooLong, u"shared/Fine"_s}));
        QVERIFY(result.hasProblems());
    }

    void testHiddenTagsNeedTheOptionAndAdminRights()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        server.assign(u"A/a1"_s, u"Retention"_s, false);

        // Not an admin: hidden tags are never seen.
        setUp(fakeFolder, server, true, true);
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});

        // An admin without the option: still untouched.
        server.admin = true;
        server.refresh();
        setUp(fakeFolder, server, true, false);
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});

        // An admin with the option: synchronized both ways.
        setUp(fakeFolder, server, true, true);
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"hidden/Retention"_s});

        setLocalTags(fakeFolder, u"A/a1"_s, {});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(u"A/a1"_s, false), QStringList{});

        // A hidden tag that does not exist is not created.
        setLocalTags(fakeFolder, u"A/a2"_s, {u"hidden/Made up"_s});
        const auto result = syncAndGetResult(fakeFolder);
        QCOMPARE(result.unsharedTags, 1);
        QCOMPARE(server.tagId(u"Made up"_s), QString{});
    }

    void testFailedChangeIsRetriedWithTheFolderListedAgain()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer server(fakeFolder.remoteModifier());
        setUp(fakeFolder, server);
        server.createTag(u"Work"_s);
        QVERIFY(fakeFolder.syncOnce());

        server.failRelationsWith = 500;
        server.assign(u"A/a2"_s, u"Remote"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"shared/Work"_s});
        const auto failed = syncAndGetResult(fakeFolder);
        QCOMPARE(failed.failedItems, 1);
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{});
        QCOMPARE(localTags(fakeFolder, u"A/a2"_s), QStringList{u"shared/Remote"_s});

        server.failRelationsWith = 0;
        server.listedPaths.clear();
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(server.listedPaths.contains(u"A"_s));
        QCOMPARE(server.tags(u"A/a1"_s), QStringList{u"Work"_s});
    }

    void testDisabledSystemTagsLeavePrefixedTagsAlone()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer systemServer(fakeFolder.remoteModifier());
        FakePersonalTagsServer personalServer;
        systemServer.assign(u"A/a1"_s, u"Work"_s);
        setUp(fakeFolder, systemServer, false, false, true);
        fakeFolder.setServerOverride([&](QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData) {
            return personalServer.handle(op, request, outgoingData, &fakeFolder.syncEngine());
        });

        setLocalTags(fakeFolder, u"A/a2"_s, {u"Mine"_s, u"shared/Ours"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(personalServer.tags(fakeFolder.remoteModifier().find(u"A/a2"_s)->numericFileId().toLongLong()), QStringList{u"Mine"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a2"_s), FileTags::normalized({u"Mine"_s, u"shared/Ours"_s}));
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});
        QCOMPARE(systemServer.tags(u"A/a2"_s), QStringList{});
    }

    void testPersonalAndSharedTagsTogether()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakeSystemTagsServer systemServer(fakeFolder.remoteModifier());
        FakePersonalTagsServer personalServer;
        setUp(fakeFolder, systemServer, true, false, true);
        fakeFolder.setServerOverride([&](QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData) -> QNetworkReply * {
            if (auto *reply = systemServer.handle(op, request, outgoingData, &fakeFolder.syncEngine())) {
                return reply;
            }
            return personalServer.handle(op, request, outgoingData, &fakeFolder.syncEngine());
        });
        const auto fileId = fakeFolder.remoteModifier().find(u"A/a1"_s)->numericFileId().toLongLong();
        personalServer.setTags(fileId, {u"Theirs"_s});
        systemServer.assign(u"A/a1"_s, u"Team"_s);

        setLocalTags(fakeFolder, u"A/a1"_s, {u"Mine"_s, u"shared/Ours"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(personalServer.tags(fileId), (QStringList{u"Mine"_s, u"Theirs"_s}));
        QCOMPARE(systemServer.tags(u"A/a1"_s), (QStringList{u"Ours"_s, u"Team"_s}));
        const auto expected = FileTags::normalized({u"Mine"_s, u"Theirs"_s, u"shared/Ours"_s, u"shared/Team"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>(expected));
    }
};

QTEST_GUILESS_MAIN(TestSyncSystemTags)
#include "testsyncsystemtags.moc"
