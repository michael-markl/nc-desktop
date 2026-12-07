/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetags.h"
#include "syncenginetestutils.h"

#include <QtTest>

using namespace Qt::StringLiterals;
using namespace OCC;

namespace
{

QStringList sorted(QStringList tags)
{
    tags.sort();
    return tags;
}

}

class TestSyncFileTags : public QObject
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

    // Tag changes on the server do not change etags; only a listed folder reports them.
    void setRemoteTags(FakeFolder &fakeFolder, const QString &path, const QStringList &tags, const QStringList &systemTags = {})
    {
        const auto parent = path.contains(u'/') ? path.left(path.lastIndexOf(u'/')) : QString{};
        fakeFolder.remoteModifier().findInvalidatingEtags(parent);
        auto file = fakeFolder.remoteModifier().find(path);
        QVERIFY(file);
        file->tags = tags;
        file->systemTags = systemTags;
    }

    QStringList remoteTags(FakeFolder &fakeFolder, const QString &path)
    {
        const auto file = fakeFolder.remoteModifier().find(path);
        return file ? sorted(file->tags) : QStringList{u"<missing>"_s};
    }

    void enableTagSync(FakeFolder &fakeFolder, bool enabled = true)
    {
        auto options = fakeFolder.syncEngine().syncOptions();
        options._syncFileTags = enabled;
        fakeFolder.syncEngine().setSyncOptions(options);
    }

    // Counts PROPPATCH requests and, while failProppatch is set, answers them with an error.
    struct ProppatchCounter {
        int count = 0;
        bool fail = false;
        QList<QByteArray> bodies;
    };

    void installProppatchCounter(FakeFolder &fakeFolder, ProppatchCounter &counter)
    {
        fakeFolder.setServerOverride(
            [&counter](QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData) -> QNetworkReply * {
                if (request.attribute(QNetworkRequest::CustomVerbAttribute).toString() != "PROPPATCH"_L1) {
                    return nullptr;
                }
                ++counter.count;
                counter.bodies.append(outgoingData->peek(outgoingData->bytesAvailable()));
                if (counter.fail) {
                    return new FakeErrorReply(op, request, nullptr, 500);
                }
                return nullptr;
            });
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
        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);

        setRemoteTags(fakeFolder, u"A/a1"_s, {u"remote"_s});
        setLocalTags(fakeFolder, u"A/a2"_s, {u"local"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{});
        QCOMPARE(remoteTags(fakeFolder, u"A/a2"_s), QStringList{});
        QCOMPARE(counter.count, 0);
        QVERIFY(!tagBase(fakeFolder, u"A/a1"_s));
    }

    void testFirstSyncUnitesBothSides()
    {
        // The initial sync ran without tag synchronization, so no base is known.
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);

        setRemoteTags(fakeFolder, u"A/a1"_s, {u"blue"_s, u"shared"_s});
        setLocalTags(fakeFolder, u"A/a1"_s, {u"red"_s, u"shared"_s});
        QVERIFY(fakeFolder.syncOnce());

        const auto expected = QStringList{u"blue"_s, u"red"_s, u"shared"_s};
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>{expected});
        QCOMPARE(counter.count, 1);
        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());

        // A second run has nothing to do.
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(counter.count, 1);
    }

    void testLocalOnlyTagsAreUploadedWithoutListing()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);

        setLocalTags(fakeFolder, u"B/b1"_s, {u"work"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"B/b1"_s), QStringList{u"work"_s});
        QCOMPARE(tagBase(fakeFolder, u"B/b1"_s), std::optional<QStringList>{QStringList{u"work"_s}});
        QCOMPARE(counter.count, 1);
    }

    void testLocalRemovalPropagates()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"keep"_s, u"drop"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), (QStringList{u"drop"_s, u"keep"_s}));

        setLocalTags(fakeFolder, u"A/a1"_s, {u"keep"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), QStringList{u"keep"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"keep"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>{QStringList{u"keep"_s}});
    }

    void testRemoteChangesPropagate()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"old"_s, u"stays"_s});
        QVERIFY(fakeFolder.syncOnce());

        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);
        setRemoteTags(fakeFolder, u"A/a1"_s, {u"new"_s, u"stays"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"new"_s, u"stays"_s}));
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), (QStringList{u"new"_s, u"stays"_s}));
        QCOMPARE(counter.count, 0);
    }

    void testConcurrentChangesAreMerged()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"base"_s, u"localDrop"_s, u"remoteDrop"_s});
        QVERIFY(fakeFolder.syncOnce());

        setLocalTags(fakeFolder, u"A/a1"_s, {u"base"_s, u"localAdd"_s, u"remoteDrop"_s});
        setRemoteTags(fakeFolder, u"A/a1"_s, {u"base"_s, u"localDrop"_s, u"remoteAdd"_s});
        QVERIFY(fakeFolder.syncOnce());

        const auto expected = QStringList{u"base"_s, u"localAdd"_s, u"remoteAdd"_s};
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), expected);
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>{expected});
    }

    void testSystemTagsAreKeptAndNotCopied()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);

        setRemoteTags(fakeFolder, u"A/a1"_s, {u"private"_s}, {u"approved"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"approved"_s, u"private"_s}));
        QCOMPARE(counter.count, 0);

        // Removing a system tag locally cannot remove it on the server and must not touch private tags.
        setLocalTags(fakeFolder, u"A/a1"_s, {u"private"_s, u"mine"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), (QStringList{u"mine"_s, u"private"_s}));
        QCOMPARE(fakeFolder.remoteModifier().find(u"A/a1"_s)->systemTags, QStringList{u"approved"_s});
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"approved"_s, u"mine"_s, u"private"_s}));
        QCOMPARE(counter.count, 1);
        QVERIFY(!counter.bodies.constLast().contains("approved"));
    }

    void testTagsAreEscaped()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);

        const auto tag = u"R&D <draft> \"x\" ü"_s;
        setLocalTags(fakeFolder, u"A/a1"_s, {tag});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), QStringList{tag});
    }

    void testFailedProppatchKeepsLocalTagsAndRetries()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"one"_s});
        QVERIFY(fakeFolder.syncOnce());

        ProppatchCounter counter;
        counter.fail = true;
        installProppatchCounter(fakeFolder, counter);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"one"_s, u"two"_s});
        fakeFolder.syncOnce();

        QCOMPARE(counter.count, 1);
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"one"_s, u"two"_s}));
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), QStringList{u"one"_s});
        QCOMPARE(tagBase(fakeFolder, u"A/a1"_s), std::optional<QStringList>{QStringList{u"one"_s}});

        counter.fail = false;
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), (QStringList{u"one"_s, u"two"_s}));
    }

    void testUnstorableRemoteTagsArePreserved()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);

        const auto unstorable = u" padded "_s;
        if (FileTags::isStorableLocally(unstorable)) {
            QSKIP("Every tag of this test can be stored locally on this platform");
        }

        setRemoteTags(fakeFolder, u"A/a1"_s, {unstorable, u"plain"_s});
        QVERIFY(fakeFolder.syncOnce());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"plain"_s});

        setLocalTags(fakeFolder, u"A/a1"_s, {u"plain"_s, u"added"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), sorted({unstorable, u"added"_s, u"plain"_s}));
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), (QStringList{u"added"_s, u"plain"_s}));
    }

    void testDownloadKeepsLocalTags()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);
        setLocalTags(fakeFolder, u"A/a1"_s, {u"tagged"_s});
        QVERIFY(fakeFolder.syncOnce());

        ProppatchCounter counter;
        installProppatchCounter(fakeFolder, counter);
        fakeFolder.remoteModifier().appendByte(u"A/a1"_s);
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());
        QCOMPARE(localTags(fakeFolder, u"A/a1"_s), QStringList{u"tagged"_s});
        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), QStringList{u"tagged"_s});
        QCOMPARE(counter.count, 0);
    }

    void testNewFilesGetTagsBothWays()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);

        fakeFolder.remoteModifier().insert(u"A/fromServer"_s);
        fakeFolder.remoteModifier().find(u"A/fromServer"_s)->tags = QStringList{u"server"_s};
        fakeFolder.localModifier().insert(u"B/fromClient"_s);
        setLocalTags(fakeFolder, u"B/fromClient"_s, {u"client"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(localTags(fakeFolder, u"A/fromServer"_s), QStringList{u"server"_s});
        QCOMPARE(remoteTags(fakeFolder, u"B/fromClient"_s), QStringList{u"client"_s});
        QCOMPARE(fakeFolder.currentLocalState(), fakeFolder.currentRemoteState());
    }

    void testSyncFolderBelowServerRoot()
    {
        const auto localTree = FileInfo{QString{}, {{u"a1"_s, 4}, {u"a2"_s, 4}}};
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12(), localTree, u"/A"_s};
        enableTagSync(fakeFolder);

        setLocalTags(fakeFolder, u"a1"_s, {u"nested"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"A/a1"_s), QStringList{u"nested"_s});
        QCOMPARE(tagBase(fakeFolder, u"a1"_s), std::optional<QStringList>{QStringList{u"nested"_s}});
    }

    void testDirectoryTags()
    {
        FakeFolder fakeFolder{FileInfo::A12_B12_C12_S12()};
        enableTagSync(fakeFolder);

        setLocalTags(fakeFolder, u"C"_s, {u"folder"_s});
        QVERIFY(fakeFolder.syncOnce());

        QCOMPARE(remoteTags(fakeFolder, u"C"_s), QStringList{u"folder"_s});
    }
};

QTEST_GUILESS_MAIN(TestSyncFileTags)
#include "testsyncfiletags.moc"
