/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetagsyncjob.h"

#include "account.h"
#include "common/syncjournaldb.h"
#include "common/syncjournalfilerecord.h"
#include "filetags.h"
#include "networkjobs.h"

#include <QLoggingCategory>
#include <QNetworkReply>

using namespace Qt::StringLiterals;

namespace OCC
{

Q_LOGGING_CATEGORY(lcFileTagSync, "nextcloud.sync.filetagsync", QtInfoMsg)

namespace
{
constexpr auto privateTagsProperty = "http://owncloud.org/ns:tags";
constexpr auto systemTagsProperty = "http://nextcloud.org/ns:system-tags";
}

FileTagSyncJob::FileTagSyncJob(AccountPtr account,
                               SyncJournalDb *journal,
                               const QString &localPath,
                               const QString &remoteFolder,
                               const QVector<Candidate> &candidates,
                               const QSet<QString> &transferredPaths,
                               QObject *parent)
    : QObject(parent)
    , _account(std::move(account))
    , _journal(journal)
    , _localPath(localPath)
    , _remoteFolder(remoteFolder)
    , _candidates(candidates)
    , _transferredPaths(transferredPaths)
{
}

void FileTagSyncJob::start()
{
    qCInfo(lcFileTagSync) << "Reconciling tags of" << _candidates.size() << "items";
    scheduleNext();
}

void FileTagSyncJob::abort()
{
    _aborted = true;
    if (_networkJob && _networkJob->reply()) {
        _networkJob->reply()->abort();
    }
}

bool FileTagSyncJob::isAborted() const
{
    return _aborted;
}

void FileTagSyncJob::scheduleNext()
{
    // Return to the event loop between files so a long list does not block it.
    QMetaObject::invokeMethod(this, &FileTagSyncJob::processNext, Qt::QueuedConnection);
}

void FileTagSyncJob::processNext()
{
    if (_aborted || _nextIndex >= _candidates.size()) {
        Q_EMIT finished();
        return;
    }

    _current = CurrentFile{_candidates.at(_nextIndex++), {}, {}, false};
    const auto &path = _current.candidate.path;

    SyncJournalFileRecord record;
    if (!_journal->getFileRecord(path, &record) || !record.isValid()) {
        qCDebug(lcFileTagSync) << "Skipping item without a record:" << path;
        scheduleNext();
        return;
    }
    if (record.isVirtualFile() || record.isE2eEncrypted() || record._type == ItemTypeSoftLink) {
        qCDebug(lcFileTagSync) << "Skipping item whose tags are not synchronized:" << path;
        scheduleNext();
        return;
    }

    const auto localTags = FileTags::readLocalTags(localFilePath());
    if (!localTags) {
        qCInfo(lcFileTagSync) << "Skipping item whose local tags cannot be read:" << path;
        scheduleNext();
        return;
    }

    _current.base = record._tagBase;
    _current.localTags = *localTags;
    _current.contentTransferred = _transferredPaths.contains(path);

    // Changes that only touch the local side need no request; the listing has the remote tags.
    if (const auto &listedTags = _current.candidate.remoteTags) {
        const auto plan =
            FileTagReconciler::plan({_current.base, _current.localTags, {*listedTags, {}}, _current.contentTransferred}, FileTags::isStorableLocally);
        if (!plan.newPrivateTags) {
            writeLocalTagsAndBase(plan, *listedTags);
            return;
        }
    }

    fetchRemoteTags();
}

void FileTagSyncJob::fetchRemoteTags()
{
    auto job = new PropfindJob(_account, remoteFilePath(), this);
    job->setProperties({QByteArray{privateTagsProperty}, QByteArray{systemTagsProperty}});

    connect(job, &PropfindJob::result, this, [this](const QVariantMap &values) {
        if (_aborted) {
            scheduleNext();
            return;
        }
        if (!values.contains(u"tags"_s)) {
            qCWarning(lcFileTagSync) << "Server did not return oc:tags for" << _current.candidate.path;
            scheduleNext();
            return;
        }

        auto remoteTags = FileTagReconciler::RemoteTags{};
        remoteTags.privateTags = FileTags::normalized(values.value(u"tags"_s).toStringList());
        const auto systemTags = values.value(u"system-tags"_s).toList();
        for (const auto &systemTag : systemTags) {
            remoteTags.systemTags.append(systemTag.toMap().value(u"tag"_s).toString());
        }
        remoteTags.systemTags = FileTags::normalized(remoteTags.systemTags);
        handleRemoteTags(remoteTags);
    });
    connect(job, &PropfindJob::finishedWithError, this, [this](QNetworkReply *) {
        qCWarning(lcFileTagSync) << "Cannot fetch the remote tags of" << _current.candidate.path;
        scheduleNext();
    });

    _networkJob = job;
    job->start();
}

void FileTagSyncJob::handleRemoteTags(const FileTagReconciler::RemoteTags &remoteTags)
{
    const auto plan = FileTagReconciler::plan({_current.base, _current.localTags, remoteTags, _current.contentTransferred}, FileTags::isStorableLocally);
    if (plan.newPrivateTags) {
        writeRemoteTags(plan, remoteTags);
    } else {
        writeLocalTagsAndBase(plan, remoteTags.all());
    }
}

void FileTagSyncJob::writeRemoteTags(const FileTagReconciler::Plan &plan, const FileTagReconciler::RemoteTags &remoteTags)
{
    auto value = QByteArray{};
    for (const auto &tag : std::as_const(*plan.newPrivateTags)) {
        value += "<tag xmlns=\"http://owncloud.org/ns\">"_ba + tag.toHtmlEscaped().toUtf8() + "</tag>"_ba;
    }

    qCInfo(lcFileTagSync) << "Replacing the private tags of" << _current.candidate.path << "with" << *plan.newPrivateTags;

    auto job = new ProppatchJob(_account, remoteFilePath(), this);
    job->setProperties({{QByteArray{privateTagsProperty}, value}});

    connect(job, &ProppatchJob::success, this, [this, plan, remoteTags] {
        writeLocalTagsAndBase(plan, FileTags::normalized(*plan.newPrivateTags + remoteTags.systemTags));
    });
    connect(job, &ProppatchJob::finishedWithError, this, [this] {
        qCWarning(lcFileTagSync) << "Cannot write the remote tags of" << _current.candidate.path;
        scheduleNext();
    });

    _networkJob = job;
    job->start();
}

void FileTagSyncJob::writeLocalTagsAndBase(const FileTagReconciler::Plan &plan, const QStringList &remoteTagsAfter)
{
    const auto &path = _current.candidate.path;
    auto localTagsAfter = _current.localTags;

    if (plan.newLocalTags) {
        // Do not overwrite a change the user made since the tags were read.
        const auto currentLocalTags = FileTags::readLocalTags(localFilePath());
        if (!currentLocalTags) {
            qCWarning(lcFileTagSync) << "Local tags became unreadable, not saving a tag base for" << path;
            scheduleNext();
            return;
        }
        if (*currentLocalTags != _current.localTags) {
            qCInfo(lcFileTagSync) << "Local tags changed meanwhile, writing them in the next sync run:" << path;
            localTagsAfter = *currentLocalTags;
        } else if (FileTags::writeLocalTags(localFilePath(), *plan.newLocalTags)) {
            qCInfo(lcFileTagSync) << "Wrote local tags of" << path << ":" << *plan.newLocalTags;
            localTagsAfter = *plan.newLocalTags;
        } else {
            qCWarning(lcFileTagSync) << "Cannot write the local tags of" << path;
        }
    }

    const auto newBase = FileTagReconciler::updatedBase(_current.base, localTagsAfter, remoteTagsAfter, FileTags::isStorableLocally);
    if (!_current.base || *_current.base != newBase) {
        if (!_journal->setFileTagBase(path, newBase)) {
            qCWarning(lcFileTagSync) << "Cannot save the tag base of" << path;
        }
    }

    scheduleNext();
}

QString FileTagSyncJob::localFilePath() const
{
    return _localPath + _current.candidate.path;
}

QString FileTagSyncJob::remoteFilePath() const
{
    return _remoteFolder + _current.candidate.path;
}

}
