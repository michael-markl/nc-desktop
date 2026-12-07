/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "accountfwd.h"
#include "filetagreconciler.h"
#include "owncloudlib.h"

#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <optional>

namespace OCC
{

class AbstractNetworkJob;
class SyncJournalDb;

/**
 * @brief Reconcile the tags of the files discovery found with differing tags.
 *
 * Runs after propagation and handles one file at a time: it reads the local
 * tags, fetches the remote tags when it may have to change them, sends a
 * PROPPATCH of `oc:tags`, writes the local tags and saves the new base.
 * See doc/file-tag-synchronization.md.
 */
class OWNCLOUDSYNC_EXPORT FileTagSyncJob : public QObject
{
    Q_OBJECT

public:
    /** @brief A file whose tags may need to be reconciled. */
    struct Candidate {
        QString path; //!< Relative to the sync folder; the same locally and on the server after propagation.
        std::optional<QStringList> remoteTags; //!< From the folder listing; std::nullopt if the folder was not listed.
    };

    /**
     * @param localPath Absolute path of the sync folder, ending with '/'.
     * @param remoteFolder Server path of the sync folder, ending with '/'.
     * @param transferredPaths Files uploaded or downloaded in this sync run.
     */
    FileTagSyncJob(AccountPtr account,
                   SyncJournalDb *journal,
                   const QString &localPath,
                   const QString &remoteFolder,
                   const QVector<Candidate> &candidates,
                   const QSet<QString> &transferredPaths,
                   QObject *parent = nullptr);

    void start();

    /** @brief Stop after the current request; finished() follows. */
    void abort();
    [[nodiscard]] bool isAborted() const;

Q_SIGNALS:
    void finished();

private:
    struct CurrentFile {
        Candidate candidate;
        std::optional<QStringList> base;
        QStringList localTags;
        bool contentTransferred = false;
    };

    void scheduleNext();
    void processNext();
    void fetchRemoteTags();
    void handleRemoteTags(const FileTagReconciler::RemoteTags &remoteTags);
    void writeRemoteTags(const FileTagReconciler::Plan &plan, const FileTagReconciler::RemoteTags &remoteTags);
    void writeLocalTagsAndBase(const FileTagReconciler::Plan &plan, const QStringList &remoteTagsAfter);

    [[nodiscard]] QString localFilePath() const;
    [[nodiscard]] QString remoteFilePath() const;

    AccountPtr _account;
    SyncJournalDb *_journal;
    QString _localPath;
    QString _remoteFolder;
    QVector<Candidate> _candidates;
    QSet<QString> _transferredPaths;
    qsizetype _nextIndex = 0;
    CurrentFile _current;
    QPointer<AbstractNetworkJob> _networkJob;
    bool _aborted = false;
};

}
