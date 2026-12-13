/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QTemporaryDir>
#include <QtTest>

#include "account.h"
#include "accountmanager.h"
#include "accountstate.h"
#include "common/syncjournaldb.h"
#include "configfile.h"
#include "folderman.h"
#include "logger.h"
#include "settings/migration.h"
#include "theme.h"

using namespace OCC;

/**
 * Takes over the configuration of the Nextcloud client in a process of its own: the settings
 * helpers cache the configuration file's path on first use, so this client's configuration
 * folder is set before anything reads it, next to the Nextcloud client's folder.
 */
class TestTakeover : public QObject
{
    Q_OBJECT

    QTemporaryDir _temporaryDir;

private Q_SLOTS:
    void initTestCase()
    {
        Logger::instance()->setLogFlush(true);
        Logger::instance()->setLogDebug(true);
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(ConfigFile::setConfDir(QDir(_temporaryDir.path()).filePath(Theme::instance()->appName())));
    }

    // A client with another name takes over the accounts and folders of the Nextcloud client:
    // the folders keep their sync journal and the Nextcloud client's configuration stays.
    void testTakeoverFromUnbrandedClient()
    {
        using namespace Qt::StringLiterals;
        if (!Theme::instance()->isBranded()) {
            QSKIP("Only a client with another name takes over the Nextcloud client's configuration.");
        }

        QDir root(_temporaryDir.path());

        // The Nextcloud client's sync folder with its journal.
        const auto localPath = root.filePath(u"Nextcloud-files"_s);
        QVERIFY(root.mkpath(localPath));
        const auto journalName = u".sync_takeover.db"_s;
        {
            SyncJournalDb journal(localPath + u'/' + journalName);
            SyncJournalFileRecord record;
            record._path = "kept";
            record._type = ItemTypeFile;
            record._etag = "etag";
            record._modtime = 1;
            record._fileId = "00000001ocabc";
            record._remotePerm = RemotePermissions::fromDbValue("RW");
            QVERIFY(journal.setFileRecord(record));
        }

        // The Nextcloud client's configuration, where this client looks for it.
        QVERIFY(root.mkpath(QString::fromLatin1(ConfigFile::unbrandedAppName)));
        const auto unbrandedConfigPath = root.filePath(QString::fromLatin1(ConfigFile::unbrandedAppName) + u"/nextcloud.cfg"_s);
        {
            QSettings unbranded(unbrandedConfigPath, QSettings::IniFormat);
            unbranded.setValue(u"clientVersion"_s, u"35.0.5"_s);
            unbranded.beginGroup(u"Accounts"_s);
            unbranded.setValue(u"version"_s, 13);
            unbranded.setValue(u"0/url"_s, u"https://cloud.example/"_s);
            unbranded.setValue(u"0/authType"_s, u"webflow"_s);
            unbranded.setValue(u"0/webflow_user"_s, u"admin"_s);
            unbranded.setValue(u"0/dav_user"_s, u"admin"_s);
            unbranded.setValue(u"0/version"_s, 13);
            unbranded.setValue(u"0/Folders/1/localPath"_s, QString(localPath + u'/'));
            unbranded.setValue(u"0/Folders/1/targetPath"_s, u"/"_s);
            unbranded.setValue(u"0/Folders/1/journalPath"_s, journalName);
            unbranded.setValue(u"0/Folders/1/paused"_s, false);
            unbranded.setValue(u"0/Folders/1/virtualFilesMode"_s, u"off"_s);
            unbranded.setValue(u"0/Folders/1/version"_s, 13);
            unbranded.endGroup();
        }
        QFile unbrandedConfig(unbrandedConfigPath);
        QVERIFY(unbrandedConfig.open(QIODevice::ReadOnly));
        const auto unbrandedConfigBefore = unbrandedConfig.readAll();
        unbrandedConfig.close();

        const auto folderMan = FolderMan::instance();
        AccountManager::instance()->setForceLegacyImport(true);
        Migration::setPhase(Migration::Phase::SetupUsers);
        QCOMPARE(AccountManager::instance()->restore(true), AccountManager::AccountsRestoreSuccessFromLegacyVersion);
        QCOMPARE(AccountManager::instance()->accounts().size(), 1);
        QCOMPARE(AccountManager::instance()->accounts().first()->account()->url(), QUrl(u"https://cloud.example/"_s));

        Migration::setPhase(Migration::Phase::SetupFolders);
        QVERIFY(Migration::isImportFromUnbrandedClient());
        QCOMPARE(folderMan->setupFolders(), 1);

        const auto folder = folderMan->map().first();
        QCOMPARE(QFileInfo(folder->path()).canonicalFilePath(), QFileInfo(localPath).canonicalFilePath());
        QCOMPARE(QFileInfo(folder->journalDb()->databaseFilePath()).canonicalFilePath(), QFileInfo(localPath + u'/' + journalName).canonicalFilePath());
        SyncJournalFileRecord kept;
        QVERIFY(folder->journalDb()->getFileRecord(QByteArrayLiteral("kept"), &kept));
        QCOMPARE(kept._fileId, QByteArray("00000001ocabc"));

        // The Nextcloud client's configuration is read, not moved or changed.
        QVERIFY(unbrandedConfig.open(QIODevice::ReadOnly));
        QCOMPARE(unbrandedConfig.readAll(), unbrandedConfigBefore);
        AccountManager::instance()->setForceLegacyImport(false);
    }

    void cleanupTestCase()
    {
        FolderMan::instance()->unloadAndDeleteAllFolders();
        AccountManager::instance()->shutdown();
    }
};

QTEST_GUILESS_MAIN(TestTakeover)
#include "testtakeover.moc"
