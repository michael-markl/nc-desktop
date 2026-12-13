/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "common/remotesystemtag.h"
#include "owncloudlib.h"
#include "tagsyncplanner.h"
#include "tagsyncresult.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>
#include <utility>

class QJsonDocument;
class QNetworkReply;

namespace OCC
{

class AbstractNetworkJob;
class SyncJournalDb;

/**
 * @brief Reconciles the tags of a sync folder's files with their local tags after propagation.
 *
 * Personal tags: follows the personal tags app's change feed from the revision stored in the
 * folder's journal and looks up the server's tags of files with local changes.
 *
 * System tags: discovery passes the files whose listed system tags or local tags changed; files
 * that were not listed get their system tags with one request each. Changes are written with
 * core's system tag WebDAV API. After a run without errors, the system tag ETags of the listed
 * folders are stored, so unchanged folders are not listed again.
 *
 * Files are handled one at a time: change the server's tags, write the local tags, save the new
 * tag base. See doc/tag-synchronization.md.
 */
class OWNCLOUDSYNC_EXPORT TagSyncJob : public QObject
{
    Q_OBJECT

public:
    /// The system tag ETags of a listed folder: visible tags, hidden tags.
    using SystemTagsEtags = std::pair<std::optional<QByteArray>, std::optional<QByteArray>>;

    /**
     * @param localPath Absolute path of the sync folder, ending with '/'.
     * @param remotePath Server path of the sync folder, starting and ending with '/'.
     * @param instanceId The server's instance ID, which completes a file ID to an `oc:id`.
     * @param candidates Paths discovery found worth reconciling, with their listed system tags if the folder was listed.
     * @param listedFolders Folders listed in this run, with their system tag ETags; "" is the sync folder.
     * @param transferredPaths Files uploaded or downloaded in this sync run.
     */
    TagSyncJob(AccountPtr account,
               SyncJournalDb *journal,
               const QString &localPath,
               const QString &remotePath,
               const QByteArray &instanceId,
               const TagSyncPlanner::Options &options,
               const QHash<QString, std::optional<RemoteSystemTags>> &candidates,
               const QHash<QString, SystemTagsEtags> &listedFolders,
               const QSet<QString> &transferredPaths,
               QObject *parent = nullptr);

    void start();

    /** @brief Stop after the current request; finished() follows. */
    void abort();
    [[nodiscard]] bool isAborted() const;

    /** @brief What the job did; complete once finished() was emitted. */
    [[nodiscard]] TagSyncResult result() const;

Q_SIGNALS:
    void finished();

private:
    struct Candidate {
        QString path;
        qint64 fileId = 0;
        /// The server's personal tags; std::nullopt until known.
        std::optional<QStringList> personalTags;
        /// The server's system tags; std::nullopt until known.
        std::optional<RemoteSystemTags> systemTags;
        /// The feed revision that reported this file, 0 if the feed did not.
        qint64 feedRevision = 0;
    };

    /// A system tag as the server's tag list has it, independent of a file.
    struct CatalogTag {
        QString id;
        QString name;
        bool userVisible = true;
        bool canAssign = true;
    };

    void fetchChanges(qint64 since);
    void handleChanges(const QJsonDocument &json, int statusCode, qint64 since);
    void collectCandidates();
    Candidate &candidateFor(const QString &path, qint64 fileId);
    void lookUpPersonalTags();
    void handleLookup(const QJsonDocument &json, int statusCode, const QList<qint64> &requested);
    void lookUpSystemTags();
    void scheduleNext();
    void processNext();
    void queueSystemTagRequests(TagSyncPlanner::Namespace ns, const TagSyncPlanner::NamespacePlan &plan);
    void runNextRequest();
    void changePersonalTags(const QStringList &add, const QStringList &remove);
    void assignSystemTag(TagSyncPlanner::Namespace ns, const QString &name, bool retryAfterConflict);
    void sendRelationRequest(const QByteArray &verb, const QString &tagId, const std::function<void(int status)> &done);
    void createSystemTag(const QString &name);
    void withCatalog(const std::function<void(bool ok)> &next, bool reload);
    void writeLocalTagsAndBase();
    void markFailed();
    void storeSystemTagsEtags();
    void finish();

    [[nodiscard]] QString localFilePath() const;
    [[nodiscard]] QStringList &remoteAfter(TagSyncPlanner::Namespace ns);
    [[nodiscard]] std::optional<CatalogTag> catalogTag(const QString &name) const;

    AccountPtr _account;
    SyncJournalDb *_journal;
    QString _localPath;
    QString _remotePath;
    QByteArray _instanceId;
    TagSyncPlanner::Options _options;
    QHash<QString, std::optional<RemoteSystemTags>> _discoveryCandidates;
    QHash<QString, SystemTagsEtags> _listedFolders;
    QSet<QString> _transferredPaths;

    QHash<qint64, QStringList> _feedTags;
    QHash<qint64, qint64> _feedRevisions;
    bool _fullResync = false;
    bool _feedFailed = false;
    qint64 _feedRevision = 0;
    qint64 _lowestFailedRevision = 0;

    QVector<Candidate> _candidates;
    QHash<QString, qsizetype> _candidateIndex;
    qsizetype _nextIndex = 0;
    qsizetype _lookupIndex = 0;
    qsizetype _systemLookupIndex = 0;

    Candidate _current;
    TagSyncPlanner::Input _currentInput;
    TagSyncPlanner::Plan _currentPlan;
    TagSyncPlanner::RemoteAfter _currentRemoteAfter;
    bool _currentChangedRemote = false;
    QVector<std::function<void()>> _pendingRequests;

    std::optional<QVector<CatalogTag>> _catalog;

    TagSyncResult _result;
    QSet<QString> _failedPaths;

    QPointer<AbstractNetworkJob> _networkJob;
    bool _aborted = false;
};

}
