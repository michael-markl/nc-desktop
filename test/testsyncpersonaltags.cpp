/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fakepersonaltagsserver.h"
#include "filetags.h"
#include "personaltags.h"
#include "syncenginetestutils.h"

#include <QtTest>

using namespace Qt::StringLiterals;
using namespace OCC;

namespace
{

using OptionalTags = std::optional<QStringList>;

/// A file ID no journal of these tests contains.
constexpr auto foreignFileId = qint64{987654};

}

class TestSyncPersonalTags : public QObject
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

    OptionalTags tagBase(FakeFolder &fakeFolder, const QString &path)
    {
        SyncJournalFileRecord record;
        if (!fakeFolder.syncJournal().getFileRecord(path, &record) || !record.isValid()) {
            return QStringList{u"<no record>"_s};
        }
        return record._tagBase;
    }

    qint64 fileId(FakeFolder &fakeFolder, const QString &remotePath)
    {
        const auto file = fakeFolder.remoteModifier().find(remotePath);
        return file ? file->numericFileId().toLongLong() : 0;
    }

    qint64 storedRevision(FakeFolder &fakeFolder)
    {
        return fakeFolder.syncJournal().keyValueStoreGetInt(QString::fromLatin1(PersonalTags::revisionKey), 0);
    }

    // Connects @p server to @p fakeFolder and turns tag synchronization on.
    void setUp(FakeFolder &fakeFolder, FakePersonalTagsServer &server, bool enabled = true)
    {
        fakeFolder.setServerOverride([&server, &fakeFolder](QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData) {
            return server.handle(op, request, outgoingData, &fakeFolder.syncEngine());
        });
        auto options = fakeFolder.syncEngine().syncOptions();
        options._syncPersonalTags = enabled;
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

    void testFeatureOffChangesNothing()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server, false);

        server.setTags(fileId(fakeFolder, u"A/a1"_s), {u"remote"_s});
        setLocalTags(fakeFolder, u"A/a2"_s, {u"local"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});
        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a2"_s)), QStringList{});
        QCOMPARE(server.changesRequests, 0);
        QVERIFY(!tagBase(fakeFolder, u"A/a1"_s));
    }

    void testFirstSyncUnitesBothSides()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);

        server.setTags(id, {u"blue"_s, u"shared"_s});
        setLocalTags(fakeFolder, u"A/a1"_s, {u"red"_s, u"shared"_s});
        QVERIFY(fakeFolder.syncOnce());

        const auto expected = QStringList{u"blue"_s, u"red"_s, u"shared"_s};
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(server.tags(id), expected);
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{expected});
        QCOMPARE(server.patchBodies.size(), 1);
        QCOMPARE(server.patchBodies.constFirst().value("add"_L1).toArray(), QJsonArray{u"red"_s});
        QCOMPARE(server.patchBodies.constFirst().value("remove"_L1).toArray(), QJsonArray{});
        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());

        // A second run only takes note of the client's own change.
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.patchBodies.size(), 1);
        QCOMPARE(storedRevision(fakeFolder), server.revision());
    }

    void testLocalTagsAreUploaded()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);

        setLocalTags(fakeFolder, u"B/b1"_s, {u"work"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(fileId(fakeFolder, u"B/b1"_s)), QStringList{u"work"_s});
        QCOMPARE(tagBase(fakeFolder, u"B/b1"_s), OptionalTags{QStringList{u"work"_s}});
        QCOMPARE(server.patchBodies.size(), 1);
        // The feed reports the client's own change, which then needs nothing more.
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.patchBodies.size(), 1);
        QCOMPARE(storedRevision(fakeFolder), server.revision());
    }

    void testLocalRemovalPropagates()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"keep"_s, u"drop"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(id), (QStringList{u"drop"_s, u"keep"_s}));

        setLocalTags(fakeFolder, u"A/a1"_s, {u"keep"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(id), QStringList{u"keep"_s});
        QCOMPARE(server.patchBodies.constLast().value("remove"_L1).toArray(), QJsonArray{u"drop"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"keep"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{QStringList{u"keep"_s}});
    }

    void testRemoteChangesPropagateWithoutEtagChange()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"old"_s, u"stays"_s});
        QVERIFY(fakeFolder.syncOnce());
        const auto patches = server.patchBodies.size();

        server.setTags(id, {u"new"_s, u"stays"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"new"_s, u"stays"_s}));
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{(QStringList{u"new"_s, u"stays"_s})});
        QCOMPARE(server.patchBodies.size(), patches);
    }

    void testRemoteRemovalOfAllTags()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        server.setTags(id, {u"a"_s, u"b"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"a"_s, u"b"_s}));

        server.setTags(id, {});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{QStringList{}});
    }

    void testConcurrentChangesAreMerged()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"base"_s, u"localDrop"_s, u"remoteDrop"_s});
        QVERIFY(fakeFolder.syncOnce());

        setLocalTags(fakeFolder, u"A/a1"_s, {u"base"_s, u"localAdd"_s, u"remoteDrop"_s});
        server.setTags(id, {u"base"_s, u"localDrop"_s, u"remoteAdd"_s});
        QVERIFY(fakeFolder.syncOnce());

        const auto expected = QStringList{u"base"_s, u"localAdd"_s, u"remoteAdd"_s};
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(server.tags(id), expected);
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{expected});
    }

    void testSpecialCharacters()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);

        const auto tag = u"R&D <draft> \"x\" ü"_s;
        setLocalTags(fakeFolder, u"A/a1"_s, {tag});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{tag});
    }

    void testFailedChangeKeepsLocalTagsAndRetries()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"one"_s});
        QVERIFY(fakeFolder.syncOnce());

        server.failPatchWith = 500;
        setLocalTags(fakeFolder, u"A/a1"_s, {u"one"_s, u"two"_s});
        fakeFolder.syncOnce();

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"one"_s, u"two"_s}));
        QCOMPARE(server.tags(id), QStringList{u"one"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{QStringList{u"one"_s}});

        server.failPatchWith = 0;
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(id), (QStringList{u"one"_s, u"two"_s}));
    }

    void testFailedFeedChangeIsFetchedAgain()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        const auto otherId = fileId(fakeFolder, u"A/a2"_s);
        server.setTags(fileId(fakeFolder, u"B/b1"_s), {u"synced"_s});
        QVERIFY(fakeFolder.syncOnce());
        const auto revisionBefore = storedRevision(fakeFolder);
        QCOMPARE(revisionBefore, server.revision());

        // Both sides change a1, so its change on the server fails; a2's change after it succeeds.
        server.setTags(id, {u"remote"_s});
        server.setTags(otherId, {u"other"_s});
        setLocalTags(fakeFolder, u"A/a1"_s, {u"local"_s});
        server.failPatchWith = 500;
        fakeFolder.syncOnce();

        QCOMPARE(localTags(fakeFolder, u"A/a2"_s), QStringList{u"other"_s});
        QCOMPARE(storedRevision(fakeFolder), revisionBefore);

        server.failPatchWith = 0;
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(id), (QStringList{u"local"_s, u"remote"_s}));
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"local"_s, u"remote"_s}));
        QVERIFY(storedRevision(fakeFolder) > revisionBefore);
    }

    void testFeedFailureStillUploadsLocalChanges()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        server.setTags(fileId(fakeFolder, u"B/b1"_s), {u"synced"_s});
        QVERIFY(fakeFolder.syncOnce());
        const auto revisionBefore = storedRevision(fakeFolder);
        QCOMPARE(revisionBefore, server.revision());

        server.failChangesWith = 503;
        setLocalTags(fakeFolder, u"A/a1"_s, {u"local"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{u"local"_s});
        QCOMPARE(storedRevision(fakeFolder), revisionBefore);
    }

    void testFailedLookupSkipsFileWithoutChangingIt()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        QVERIFY(fakeFolder.syncOnce());

        server.failLookupWith = 500;
        setLocalTags(fakeFolder, u"A/a1"_s, {u"local"_s});
        QVERIFY(fakeFolder.syncOnce());

        QVERIFY(server.patchBodies.isEmpty());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"local"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), OptionalTags{});

        server.failLookupWith = 0;
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{u"local"_s});
    }

    void testPurgedFeedResynchronizesEverything()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        const auto keptId = fileId(fakeFolder, u"B/b1"_s);
        server.setTags(id, {u"gone"_s});
        server.setTags(keptId, {u"kept"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"gone"_s});

        // The removal's change record is purged before the client sees it.
        server.setTags(fileId(fakeFolder, u"C/c1"_s), {u"later"_s});
        server.setTags(id, {});
        server.purgeUpTo(server.revision());
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});
        QCOMPARE(localTags(fakeFolder, u"B/b1"_s), QStringList{u"kept"_s});
        QCOMPARE(localTags(fakeFolder, u"C/c1"_s), QStringList{u"later"_s});
        QCOMPARE(server.tags(keptId), QStringList{u"kept"_s});
    }

    void testFeedIsPaged()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        // Changes of files outside the sync folder fill the first page.
        for (auto offset = 0; offset < PersonalTags::changesPageSize + 10; ++offset) {
            server.setTags(foreignFileId + offset, {u"elsewhere"_s});
        }
        server.setTags(fileId(fakeFolder, u"A/a1"_s), {u"mine"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.changesRequests, 2);
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"mine"_s});
        QCOMPARE(storedRevision(fakeFolder), server.revision());
        QVERIFY(server.patchBodies.isEmpty());
    }

    void testInaccessibleFileIsSkipped()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        QVERIFY(fakeFolder.syncOnce());

        server.setAccessibleFiles({fileId(fakeFolder, u"A/a2"_s)});
        setLocalTags(fakeFolder, u"A/a1"_s, {u"one"_s});
        setLocalTags(fakeFolder, u"A/a2"_s, {u"two"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{});
        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a2"_s)), QStringList{u"two"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"one"_s});
    }

    void testLocalTagsWithOuterWhitespaceStayLocal()
    {
        const auto padded = u" padded "_s;
        if (!FileTags::isStorableLocally(padded)) {
            QSKIP("Tags with outer whitespace cannot be stored locally on this platform");
        }
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);

        setLocalTags(fakeFolder, u"A/a1"_s, {padded, u"plain"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(id), QStringList{u"plain"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), FileTags::normalized({padded, u"plain"_s}));
        for (const auto &body : std::as_const(server.patchBodies)) {
            QVERIFY(!body.value("add"_L1).toArray().contains(padded));
        }

        // Removing it locally changes nothing on the server.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"plain"_s});
        const auto patches = server.patchBodies.size();
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(id), QStringList{u"plain"_s});
        QCOMPARE(server.patchBodies.size(), patches);
    }

    void testLocalOnlyTagsAreReported()
    {
        // Longer than the server's 255 bytes, but storable on every platform with local tags.
        const auto tooLong = QString(300, u'x');
        if (!FileTags::isStorableLocally(tooLong)) {
            QSKIP("Local tags cannot be stored on this platform");
        }
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        QSignalSpy spy(&fakeFolder.syncEngine(), &SyncEngine::personalTagSyncFinished);
        const auto lastResult = [&spy] {
            return spy.constLast().constFirst().value<PersonalTagSyncResult>();
        };
        const auto localPath = [&fakeFolder](const QString &path) {
            return fakeFolder.localPath() + path;
        };

        setLocalTags(fakeFolder, u"A/a1"_s, {tooLong, u"plain"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{u"plain"_s});
        QCOMPARE(lastResult().localOnlyTags, (QMap<QString, QStringList>{{tooLong, {localPath(u"A/a1"_s)}}}));
        QVERIFY(lastResult().hasProblems());

        // Still reported by a run that does not look at the file.
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(lastResult().localOnlyTags, (QMap<QString, QStringList>{{tooLong, {localPath(u"A/a1"_s)}}}));

        // A rejected tag added on its own is noticed, and nothing is sent for it.
        const auto patches = server.patchBodies.size();
        setLocalTags(fakeFolder, u"A/a2"_s, {tooLong});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(lastResult().localOnlyTags, (QMap<QString, QStringList>{{tooLong, {localPath(u"A/a1"_s), localPath(u"A/a2"_s)}}}));
        QCOMPARE(server.patchBodies.size(), patches);

        // Removing it locally, or deleting the file, ends the report.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"plain"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(lastResult().localOnlyTags, (QMap<QString, QStringList>{{tooLong, {localPath(u"A/a2"_s)}}}));
        fakeFolder.localModifier().remove(u"A/a2"_s);
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(lastResult().localOnlyTags.isEmpty());
        QVERIFY(!lastResult().hasProblems());
        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{u"plain"_s});
    }

    void testDownloadKeepsLocalTags()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        const auto id = fileId(fakeFolder, u"A/a1"_s);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"tagged"_s});
        QVERIFY(fakeFolder.syncOnce());
        const auto patches = server.patchBodies.size();

        fakeFolder.remoteModifier().appendByte(u"A/a1"_s);
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"tagged"_s});
        QCOMPARE(server.tags(id), QStringList{u"tagged"_s});
        QCOMPARE(server.patchBodies.size(), patches);
    }

    void testNewFilesGetTagsBothWays()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        QVERIFY(fakeFolder.syncOnce());

        fakeFolder.remoteModifier().insert(u"A/fromServer"_s);
        server.setTags(fileId(fakeFolder, u"A/fromServer"_s), {u"server"_s});
        fakeFolder.localModifier().insert(u"B/fromClient"_s);
        setLocalTags(fakeFolder, u"B/fromClient"_s, {u"client"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/fromServer"_s), QStringList{u"server"_s});
        QCOMPARE(server.tags(fileId(fakeFolder, u"B/fromClient"_s)), QStringList{u"client"_s});
        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());
    }

    void testSyncFolderBelowServerRoot()
    {
        const auto localTree = FileInfo{QString{}, {{u"a1"_s, 4}, {u"a2"_s, 4}}};
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12(), localTree, u"/A"_s};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        // A tag outside the sync folder is none of its business.
        server.setTags(fileId(fakeFolder, u"B/b1"_s), {u"outside"_s});

        setLocalTags(fakeFolder, u"a1"_s, {u"nested"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(server.tags(fileId(fakeFolder, u"A/a1"_s)), QStringList{u"nested"_s});
        QCOMPARE(tagBase(fakeFolder, u"a1"_s), OptionalTags{QStringList{u"nested"_s}});
        QCOMPARE(server.tags(fileId(fakeFolder, u"B/b1"_s)), QStringList{u"outside"_s});
    }

    void testDirectoryTags()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);

        setLocalTags(fakeFolder, u"C"_s, {u"folder"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(server.tags(fileId(fakeFolder, u"C"_s)), QStringList{u"folder"_s});

        server.setTags(fileId(fakeFolder, u"B"_s), {u"remote folder"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"B"_s), QStringList{u"remote folder"_s});
    }

    void testRunResultsAreReported()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);
        QSignalSpy spy(&fakeFolder.syncEngine(), &SyncEngine::personalTagSyncFinished);
        const auto lastResult = [&spy] {
            return spy.constLast().constFirst().value<PersonalTagSyncResult>();
        };

        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(spy.size(), 1);
        QVERIFY(lastResult().finishedAt.isValid());
        QCOMPARE(lastResult().localChanges, 0);
        QCOMPARE(lastResult().remoteChanges, 0);
        QVERIFY(!lastResult().hasProblems());

        // One file changed locally, two on the server.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"local"_s});
        server.setTags(fileId(fakeFolder, u"B/b1"_s), {u"remote"_s});
        server.setTags(fileId(fakeFolder, u"B/b2"_s), {u"remote"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(lastResult().remoteChanges, 1);
        QCOMPARE(lastResult().localChanges, 2);
        QVERIFY(!lastResult().hasProblems());

        server.failPatchWith = 500;
        setLocalTags(fakeFolder, u"A/a2"_s, {u"x"_s});
        setLocalTags(fakeFolder, u"A/a1"_s, {u"local"_s, u"more"_s});
        fakeFolder.syncOnce();
        QCOMPARE(lastResult().failedItems, 2);
        QVERIFY(!lastResult().requestFailed);
        QVERIFY(lastResult().hasProblems());

        server.failPatchWith = 0;
        server.failChangesWith = 503;
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(lastResult().requestFailed);
        QCOMPARE(lastResult().failedItems, 0);
        QCOMPARE(lastResult().remoteChanges, 2);

        server.failChangesWith = 0;
        server.failLookupWith = 500;
        setLocalTags(fakeFolder, u"C/c1"_s, {u"lookup"_s});
        QVERIFY(fakeFolder.syncOnce());
        QVERIFY(lastResult().requestFailed);
    }

    void testDisabledSyncReportsNothing()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server, false);
        QSignalSpy spy(&fakeFolder.syncEngine(), &SyncEngine::personalTagSyncFinished);
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(spy.size(), 0);
    }

    void testProbeChanges()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        FakePersonalTagsServer server;
        setUp(fakeFolder, server);

        const auto probe = [&](qint64 since) {
            auto result = std::optional<bool>{};
            PersonalTags::probeChanges(fakeFolder.account(), since, &fakeFolder.syncEngine(), [&result](bool changed) {
                result = changed;
            });
            [[maybe_unused]] const auto answered = QTest::qWaitFor([&result] {
                return result.has_value();
            });
            return result;
        };

        QCOMPARE(probe(0), std::optional<bool>{false});
        server.setTags(fileId(fakeFolder, u"A/a1"_s), {u"t"_s});
        QCOMPARE(probe(0), std::optional<bool>{true});
        QCOMPARE(probe(server.revision()), std::optional<bool>{false});

        server.setTags(fileId(fakeFolder, u"A/a2"_s), {u"t"_s});
        server.purgeUpTo(server.revision());
        QCOMPARE(probe(1), std::optional<bool>{true});

        server.failChangesWith = 500;
        QCOMPARE(probe(server.revision()), std::optional<bool>{false});
    }
};

QTEST_GUILESS_MAIN(TestSyncPersonalTags)
#include "testsyncpersonaltags.moc"
