/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "account.h"
#include "filetags.h"
#include "tagsyncstatus.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace OCC;

namespace
{

QVariantMap personalTagsCapabilities()
{
    return {{u"personal_tags"_s, QVariantMap{{u"api-version"_s, 1}}}};
}

TagSyncResult resultAt(const QTime &time, int localChanges = 0, int remoteChanges = 0, int failedItems = 0, bool requestFailed = false)
{
    auto result = TagSyncResult{};
    result.finishedAt = QDateTime(QDate(2026, 12, 8), time);
    result.localChanges = localChanges;
    result.remoteChanges = remoteChanges;
    result.failedItems = failedItems;
    result.requestFailed = requestFailed;
    return result;
}

}

class TestTagSyncStatus : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QLocale::setDefault(QLocale::c());
    }

    void init()
    {
        if (!FileTags::isLocalStorageSupported()) {
            QSKIP("Local tags cannot be stored on this platform");
        }
    }

    void testUnavailableWithoutTheApp()
    {
        const auto account = Account::create();
        TagSyncStatus status(account);
        QCOMPARE(status.state(), TagSyncStatus::State::Unavailable);
        QVERIFY(!status.isAvailable());
        QCOMPARE(status.text(), u"The server does not support synchronizing tags."_s);

        // An unknown API version counts as missing.
        account->setCapabilities({{u"personal_tags"_s, QVariantMap{{u"api-version"_s, 2}}}});
        QCOMPARE(status.state(), TagSyncStatus::State::Unavailable);
    }

    void testFollowsCapabilitiesAndSetting()
    {
        const auto account = Account::create();
        TagSyncStatus status(account);
        QSignalSpy changed(&status, &TagSyncStatus::changed);

        account->setCapabilities(personalTagsCapabilities());
        QCOMPARE(changed.size(), 1);
        QVERIFY(status.isAvailable());
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);

        account->setSyncPersonalTags(false);
        QCOMPARE(changed.size(), 2);
        QCOMPARE(status.state(), TagSyncStatus::State::Disabled);
        QVERIFY(status.isAvailable());
        QCOMPARE(status.text(), u"Tags are not synchronized."_s);

        account->setSyncPersonalTags(true);
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);
    }

    void testCombinesFolderResults()
    {
        const auto account = Account::create();
        account->setCapabilities(personalTagsCapabilities());
        TagSyncStatus status(account);
        QSignalSpy changed(&status, &TagSyncStatus::changed);

        status.setFolderResult(u"one"_s, resultAt(QTime(9, 30)));
        QCOMPARE(changed.size(), 1);
        QCOMPARE(status.state(), TagSyncStatus::State::Synchronized);
        const auto first = QDateTime(QDate(2026, 12, 8), QTime(9, 30)).toLocalTime().time();
        QCOMPARE(status.text(), u"Last synchronized at %1."_s.arg(QLocale().toString(first, QLocale::ShortFormat)));

        // The newest run is shown, with the changes of every folder's latest run.
        status.setFolderResult(u"two"_s, resultAt(QTime(10, 42), 2, 1));
        const auto second = QDateTime(QDate(2026, 12, 8), QTime(10, 42)).toLocalTime().time();
        QCOMPARE(status.text(), u"Last synchronized at %1. 3 file(s) updated."_s.arg(QLocale().toString(second, QLocale::ShortFormat)));

        // A later run of a folder replaces its earlier one.
        status.setFolderResult(u"two"_s, resultAt(QTime(10, 43), 0, 0, 2));
        QCOMPARE(status.state(), TagSyncStatus::State::Problems);
        QVERIFY(status.text().contains(u"The tags of 2 file(s) could not be synchronized and will be retried."_s));
        QVERIFY(!status.text().contains(u"updated"_s));

        status.setFolderResult(u"one"_s, resultAt(QTime(10, 44), 0, 0, 0, true));
        QVERIFY(status.text().contains(u"Some tag changes could not be fetched from the server and will be retried."_s));

        // Removing the folders with problems clears them.
        status.removeFolder(u"two"_s);
        QCOMPARE(status.state(), TagSyncStatus::State::Problems);
        status.removeFolder(u"one"_s);
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);

        const auto signals_ = changed.size();
        status.removeFolder(u"unknown"_s);
        QCOMPARE(changed.size(), signals_);
    }

    void testSystemTagsAloneMakeItAvailable()
    {
        const auto account = Account::create();
        TagSyncStatus status(account);

        // Not ready yet: clients must not rely on the app's ETags.
        account->setCapabilities({{u"systemtags_sync"_s, QVariantMap{{u"api-version"_s, 1}, {u"ready"_s, false}}}});
        QVERIFY(!status.isAvailable());

        account->setCapabilities({{u"systemtags_sync"_s, QVariantMap{{u"api-version"_s, 1}, {u"ready"_s, true}, {u"hidden-tags"_s, false}}}});
        QVERIFY(status.isAvailable());
        QVERIFY(status.sharedTagsAvailable());
        QVERIFY(!status.personalTagsAvailable());
        QVERIFY(!status.hiddenTagsAvailable());
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);

        // Turning off the only available kind disables synchronization; turning off an unavailable kind does not.
        account->setSyncPersonalTags(false);
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);
        account->setSyncSharedTags(false);
        QCOMPARE(status.state(), TagSyncStatus::State::Disabled);

        account->setCapabilities({{u"systemtags_sync"_s, QVariantMap{{u"api-version"_s, 1}, {u"ready"_s, true}, {u"hidden-tags"_s, true}}}});
        QVERIFY(status.hiddenTagsAvailable());
    }

    void testUnsharedTagsAreReported()
    {
        const auto account = Account::create();
        account->setCapabilities(personalTagsCapabilities());
        TagSyncStatus status(account);
        auto result = resultAt(QTime(9, 0));
        result.unsharedTags = 2;
        status.setFolderResult(u"one"_s, result);

        QCOMPARE(status.state(), TagSyncStatus::State::Problems);
        QVERIFY(status.text().contains(u"2 tag(s) could not be shared with the server."_s));
    }

    void testCombinesLocalOnlyTags()
    {
        const auto account = Account::create();
        account->setCapabilities(personalTagsCapabilities());
        TagSyncStatus status(account);
        QVERIFY(status.localOnlyTags().isEmpty());

        auto first = resultAt(QTime(9, 30));
        first.localOnlyTags = {{u"a,b"_s, {u"/one/z.txt"_s}}, {u"long"_s, {u"/one/a.txt"_s}}};
        auto second = resultAt(QTime(9, 31));
        second.localOnlyTags = {{u"a,b"_s, {u"/two/b.txt"_s}}};
        status.setFolderResult(u"one"_s, first);
        status.setFolderResult(u"two"_s, second);

        QCOMPARE(status.state(), TagSyncStatus::State::Problems);
        QCOMPARE(status.localOnlyTags(), (QMap<QString, QStringList>{{u"a,b"_s, {u"/one/z.txt"_s, u"/two/b.txt"_s}}, {u"long"_s, {u"/one/a.txt"_s}}}));
        QVERIFY(status.text().contains(u"2 tag(s) are kept only on this computer because the server does not accept them."_s));

        // Switched off, nothing is reported.
        account->setSyncPersonalTags(false);
        QVERIFY(status.localOnlyTags().isEmpty());
        QVERIFY(!status.text().contains(u"kept only"_s));
    }

    void testChangingTheSettingForgetsResults()
    {
        const auto account = Account::create();
        account->setCapabilities(personalTagsCapabilities());
        TagSyncStatus status(account);
        status.setFolderResult(u"one"_s, resultAt(QTime(9, 0), 0, 0, 1));
        QCOMPARE(status.state(), TagSyncStatus::State::Problems);

        account->setSyncPersonalTags(false);
        account->setSyncPersonalTags(true);
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);

        status.setFolderResult(u"one"_s, resultAt(QTime(9, 0), 0, 0, 1));
        account->setSyncHiddenTags(true);
        QCOMPARE(status.state(), TagSyncStatus::State::Waiting);
    }
};

QTEST_GUILESS_MAIN(TestTagSyncStatus)
#include "testtagsyncstatus.moc"
