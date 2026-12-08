/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "owncloudlib.h"
#include "personaltagreconciler.h"
#include "personaltagsyncresult.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <optional>

class QJsonDocument;

namespace OCC
{

class AbstractNetworkJob;
class SyncJournalDb;

/**
 * @brief Reconciles personal tags of a sync folder's files with their local tags after propagation.
 *
 * Follows the personal tags app's change feed from the revision stored in the folder's journal,
 * adds the files discovery found with changed local tags, looks up the server's tags of those,
 * then handles one file at a time: change the server's tags with additions and removals, write
 * the local tags, save the new tag base. See doc/personal-tags.md.
 */
class OWNCLOUDSYNC_EXPORT PersonalTagSyncJob : public QObject
{
    Q_OBJECT

public:
    /**
     * @param localPath Absolute path of the sync folder, ending with '/'.
     * @param instanceId The server's instance ID, which completes a file ID to an `oc:id`.
     * @param localCandidates Paths whose local tags differ from their tag base.
     * @param transferredPaths Files uploaded or downloaded in this sync run.
     */
    PersonalTagSyncJob(AccountPtr account,
                       SyncJournalDb *journal,
                       const QString &localPath,
                       const QByteArray &instanceId,
                       const QStringList &localCandidates,
                       const QSet<QString> &transferredPaths,
                       QObject *parent = nullptr);

    void start();

    /** @brief Stop after the current request; finished() follows. */
    void abort();
    [[nodiscard]] bool isAborted() const;

    /** @brief What the job did; complete once finished() was emitted. */
    [[nodiscard]] PersonalTagSyncResult result() const;

Q_SIGNALS:
    void finished();

private:
    struct Candidate {
        QString path;
        qint64 fileId = 0;
        /// The server's tags; std::nullopt until looked up.
        std::optional<QStringList> remoteTags;
        /// The feed revision that reported this file, 0 if the feed did not.
        qint64 feedRevision = 0;
    };

    void fetchChanges(qint64 since);
    void handleChanges(const QJsonDocument &json, int statusCode, qint64 since);
    void collectCandidates();
    void lookUpRemoteTags();
    void handleLookup(const QJsonDocument &json, int statusCode, const QList<qint64> &requested);
    void scheduleNext();
    void processNext();
    void changeRemoteTags(const PersonalTagReconciler::Plan &plan);
    void writeLocalTagsAndBase(const PersonalTagReconciler::Plan &plan, const QStringList &remoteTagsAfter);
    void markFailed();
    void finish();

    [[nodiscard]] QString localFilePath() const;

    AccountPtr _account;
    SyncJournalDb *_journal;
    QString _localPath;
    QByteArray _instanceId;
    QStringList _localCandidates;
    QSet<QString> _transferredPaths;

    QHash<qint64, QStringList> _feedTags;
    QHash<qint64, qint64> _feedRevisions;
    bool _fullResync = false;
    bool _feedFailed = false;
    qint64 _feedRevision = 0;
    qint64 _lowestFailedRevision = 0;

    QVector<Candidate> _candidates;
    qsizetype _nextIndex = 0;
    qsizetype _lookupIndex = 0;
    Candidate _current;
    std::optional<QStringList> _currentBase;
    QStringList _currentLocalTags;
    bool _currentTransferred = false;

    PersonalTagSyncResult _result;
    QSet<QString> _failedPaths;

    QPointer<AbstractNetworkJob> _networkJob;
    bool _aborted = false;
};

}
