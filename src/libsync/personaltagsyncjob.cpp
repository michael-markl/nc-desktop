/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "personaltagsyncjob.h"

#include "account.h"
#include "common/syncjournaldb.h"
#include "common/syncjournalfilerecord.h"
#include "filetags.h"
#include "networkjobs.h"
#include "personaltags.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QUrlQuery>

using namespace Qt::StringLiterals;

namespace OCC
{

Q_LOGGING_CATEGORY(lcPersonalTagSync, "nextcloud.sync.personaltags", QtInfoMsg)

namespace
{

constexpr auto httpGone = 410;
constexpr auto httpNotFound = 404;

QStringList tagsFromJson(const QJsonValue &value)
{
    auto tags = QStringList{};
    const auto array = value.toArray();
    for (const auto &tag : array) {
        tags.append(tag.toString());
    }
    return FileTags::normalized(tags);
}

QJsonObject ocsData(const QJsonDocument &json)
{
    return json.object().value("ocs"_L1).toObject().value("data"_L1).toObject();
}

}

PersonalTagSyncJob::PersonalTagSyncJob(AccountPtr account,
                                       SyncJournalDb *journal,
                                       const QString &localPath,
                                       const QByteArray &instanceId,
                                       const QStringList &localCandidates,
                                       const QSet<QString> &transferredPaths,
                                       QObject *parent)
    : QObject(parent)
    , _account(std::move(account))
    , _journal(journal)
    , _localPath(localPath)
    , _instanceId(instanceId)
    , _localCandidates(localCandidates)
    , _transferredPaths(transferredPaths)
{
}

void PersonalTagSyncJob::start()
{
    const auto revision = _journal->keyValueStoreGetInt(QString::fromLatin1(PersonalTags::revisionKey), 0);
    _fullResync = revision == 0;
    fetchChanges(revision);
}

void PersonalTagSyncJob::abort()
{
    _aborted = true;
    if (_networkJob && _networkJob->reply()) {
        _networkJob->reply()->abort();
    }
}

bool PersonalTagSyncJob::isAborted() const
{
    return _aborted;
}

PersonalTagSyncResult PersonalTagSyncJob::result() const
{
    return _result;
}

void PersonalTagSyncJob::fetchChanges(qint64 since)
{
    if (_aborted) {
        finish();
        return;
    }
    auto job = new JsonApiJob(_account, PersonalTags::apiPath(u"changes"_s), this);
    auto query = QUrlQuery{};
    query.addQueryItem(u"since"_s, QString::number(since));
    query.addQueryItem(u"limit"_s, QString::number(PersonalTags::changesPageSize));
    job->addQueryParams(query);
    connect(job, &JsonApiJob::jsonReceived, this, [this, since](const QJsonDocument &json, int statusCode) {
        handleChanges(json, statusCode, since);
    });
    _networkJob = job;
    job->start();
}

void PersonalTagSyncJob::handleChanges(const QJsonDocument &json, int statusCode, qint64 since)
{
    if (_aborted) {
        finish();
        return;
    }
    if (statusCode == httpGone) {
        qCInfo(lcPersonalTagSync) << "Change records were purged on the server, synchronizing all personal tags again";
        _feedTags.clear();
        _feedRevisions.clear();
        _fullResync = true;
        fetchChanges(0);
        return;
    }
    if (json.isNull()) {
        qCWarning(lcPersonalTagSync) << "Cannot fetch personal tag changes, status" << statusCode;
        _feedFailed = true;
        collectCandidates();
        return;
    }

    const auto data = ocsData(json);
    const auto changes = data.value("changes"_L1).toArray();
    for (const auto &value : changes) {
        const auto change = value.toObject();
        const auto fileId = change.value("fileId"_L1).toInteger();
        _feedTags.insert(fileId, tagsFromJson(change.value("tags"_L1)));
        _feedRevisions.insert(fileId, change.value("revision"_L1).toInteger());
    }
    const auto next = data.value("revision"_L1).toInteger(since);
    _feedRevision = std::max(_feedRevision, next);
    if (data.value("hasMore"_L1).toBool() && next > since) {
        fetchChanges(next);
        return;
    }
    collectCandidates();
}

void PersonalTagSyncJob::collectCandidates()
{
    auto seen = QSet<QString>{};
    const auto add = [this, &seen](const SyncJournalFileRecord &record, std::optional<QStringList> remoteTags, qint64 feedRevision) {
        if (!record.isValid() || seen.contains(record.path())) {
            return;
        }
        seen.insert(record.path());
        _candidates.append({record.path(), record.numericFileId().toLongLong(), std::move(remoteTags), feedRevision});
    };

    if (_instanceId.isEmpty() && !_feedTags.isEmpty()) {
        // Without it, feed entries cannot be matched to records; keep the revision so they are fetched again.
        qCWarning(lcPersonalTagSync) << "The server's instance ID is unknown, ignoring the change feed";
        _feedFailed = true;
    } else {
        for (auto it = _feedTags.cbegin(); it != _feedTags.cend(); ++it) {
            const auto fileId = it.key();
            const auto tags = it.value();
            const auto davFileId = SyncJournalDb::formatDavFileIdPrefix(fileId) + _instanceId;
            if (!_journal->getFileRecordsByFileId(davFileId, [&](const SyncJournalFileRecord &record) {
                    add(record, tags, _feedRevisions.value(fileId));
                })) {
                qCWarning(lcPersonalTagSync) << "Cannot look up file" << fileId << "in the journal";
            }
        }
    }
    for (const auto &path : std::as_const(_localCandidates)) {
        SyncJournalFileRecord record;
        if (_journal->getFileRecord(path, &record)) {
            add(record, std::nullopt, 0);
        }
    }
    // After a full feed, files it does not list have no tags on the server.
    if (_fullResync && !_feedFailed) {
        if (!_journal->getFilesBelowPath(QByteArray{}, [&](const SyncJournalFileRecord &record) {
                if (record._tagBase && !record._tagBase->isEmpty()) {
                    add(record, QStringList{}, 0);
                }
            })) {
            qCWarning(lcPersonalTagSync) << "Cannot list the journal for a full resync";
        }
    }

    qCInfo(lcPersonalTagSync) << "Reconciling personal tags of" << _candidates.size() << "items";
    lookUpRemoteTags();
}

void PersonalTagSyncJob::lookUpRemoteTags()
{
    if (_aborted) {
        finish();
        return;
    }
    auto requested = QList<qint64>{};
    while (_lookupIndex < _candidates.size() && requested.size() < PersonalTags::lookupBatchSize) {
        const auto &candidate = _candidates.at(_lookupIndex++);
        if (!candidate.remoteTags && candidate.fileId > 0) {
            requested.append(candidate.fileId);
        }
    }
    if (requested.isEmpty()) {
        if (_lookupIndex < _candidates.size()) {
            lookUpRemoteTags();
            return;
        }
        scheduleNext();
        return;
    }

    auto ids = QJsonArray{};
    for (const auto fileId : std::as_const(requested)) {
        ids.append(fileId);
    }
    auto job = new JsonApiJob(_account, PersonalTags::apiPath(u"files/tags"_s), this);
    job->setVerb(SimpleApiJob::Verb::Post);
    job->setBody(QJsonDocument(QJsonObject{{u"fileIds"_s, ids}}));
    connect(job, &JsonApiJob::jsonReceived, this, [this, requested](const QJsonDocument &json, int statusCode) {
        handleLookup(json, statusCode, requested);
    });
    _networkJob = job;
    job->start();
}

void PersonalTagSyncJob::handleLookup(const QJsonDocument &json, int statusCode, const QList<qint64> &requested)
{
    if (json.isNull()) {
        // The affected files keep std::nullopt and are skipped; their local changes are retried next run.
        qCWarning(lcPersonalTagSync) << "Cannot look up personal tags of" << requested.size() << "files, status" << statusCode;
        _result.requestFailed = true;
    } else {
        const auto files = ocsData(json).value("files"_L1).toArray();
        auto found = QHash<qint64, QStringList>{};
        for (const auto &value : files) {
            const auto file = value.toObject();
            found.insert(file.value("fileId"_L1).toInteger(), tagsFromJson(file.value("tags"_L1)));
        }
        for (auto &candidate : _candidates) {
            if (!candidate.remoteTags && found.contains(candidate.fileId)) {
                candidate.remoteTags = found.value(candidate.fileId);
            }
        }
    }
    lookUpRemoteTags();
}

void PersonalTagSyncJob::scheduleNext()
{
    // Return to the event loop between files so a long list does not block it.
    QMetaObject::invokeMethod(this, &PersonalTagSyncJob::processNext, Qt::QueuedConnection);
}

void PersonalTagSyncJob::processNext()
{
    if (_aborted || _nextIndex >= _candidates.size()) {
        finish();
        return;
    }

    _current = _candidates.at(_nextIndex++);
    const auto &path = _current.path;
    if (!_current.remoteTags) {
        qCDebug(lcPersonalTagSync) << "Skipping item the server reports no tags for:" << path;
        scheduleNext();
        return;
    }

    SyncJournalFileRecord record;
    if (!_journal->getFileRecord(path, &record) || !record.isValid()) {
        qCDebug(lcPersonalTagSync) << "Skipping item without a record:" << path;
        scheduleNext();
        return;
    }
    if (record.isVirtualFile() || record.isE2eEncrypted() || record._type == ItemTypeSoftLink) {
        qCDebug(lcPersonalTagSync) << "Skipping item whose tags are not synchronized:" << path;
        scheduleNext();
        return;
    }

    const auto localTags = FileTags::readLocalTags(localFilePath());
    if (!localTags) {
        qCInfo(lcPersonalTagSync) << "Skipping item whose local tags cannot be read:" << path;
        markFailed();
        scheduleNext();
        return;
    }

    const auto localOnly = PersonalTagReconciler::localOnlyTags(*localTags);
    if (localOnly != record._localOnlyTags && !_journal->setFileLocalOnlyTags(path, localOnly)) {
        qCWarning(lcPersonalTagSync) << "Cannot save the local-only tags of" << path;
    }

    _currentBase = record._tagBase;
    _currentLocalTags = *localTags;
    _currentTransferred = _transferredPaths.contains(path);

    const auto plan = PersonalTagReconciler::plan({_currentBase, _currentLocalTags, *_current.remoteTags, _currentTransferred}, FileTags::isStorableLocally);
    if (plan.changesRemote()) {
        changeRemoteTags(plan);
    } else {
        writeLocalTagsAndBase(plan, *_current.remoteTags);
    }
}

void PersonalTagSyncJob::changeRemoteTags(const PersonalTagReconciler::Plan &plan)
{
    qCInfo(lcPersonalTagSync) << "Changing the personal tags of" << _current.path << "- adding" << plan.remoteAdd << "removing" << plan.remoteRemove;

    auto job = new JsonApiJob(_account, PersonalTags::apiPath(u"files/%1/tags"_s.arg(_current.fileId)), this);
    job->setVerb(SimpleApiJob::Verb::Patch);
    job->setBody(QJsonDocument(QJsonObject{
        {u"add"_s, QJsonArray::fromStringList(plan.remoteAdd)},
        {u"remove"_s, QJsonArray::fromStringList(plan.remoteRemove)},
    }));
    connect(job, &JsonApiJob::jsonReceived, this, [this, plan](const QJsonDocument &json, int statusCode) {
        if (json.isNull()) {
            if (statusCode == httpNotFound) {
                qCInfo(lcPersonalTagSync) << "The server does not know" << _current.path << "- skipping it";
            } else {
                qCWarning(lcPersonalTagSync) << "Cannot change the personal tags of" << _current.path << "status" << statusCode;
                markFailed();
            }
            scheduleNext();
            return;
        }
        ++_result.remoteChanges;
        writeLocalTagsAndBase(plan, tagsFromJson(ocsData(json).value("tags"_L1)));
    });
    _networkJob = job;
    job->start();
}

void PersonalTagSyncJob::writeLocalTagsAndBase(const PersonalTagReconciler::Plan &plan, const QStringList &remoteTagsAfter)
{
    const auto &path = _current.path;
    auto localTagsAfter = _currentLocalTags;

    if (plan.newLocalTags) {
        // Do not overwrite a change the user made since the tags were read.
        const auto currentLocalTags = FileTags::readLocalTags(localFilePath());
        if (!currentLocalTags) {
            qCWarning(lcPersonalTagSync) << "Local tags became unreadable, not saving a tag base for" << path;
            markFailed();
            scheduleNext();
            return;
        }
        if (*currentLocalTags != _currentLocalTags) {
            qCInfo(lcPersonalTagSync) << "Local tags changed meanwhile, writing them in the next sync run:" << path;
            localTagsAfter = *currentLocalTags;
        } else if (FileTags::writeLocalTags(localFilePath(), *plan.newLocalTags)) {
            qCInfo(lcPersonalTagSync) << "Wrote local tags of" << path << ":" << *plan.newLocalTags;
            localTagsAfter = *plan.newLocalTags;
            ++_result.localChanges;
        } else {
            qCWarning(lcPersonalTagSync) << "Cannot write the local tags of" << path;
            markFailed();
        }
    }

    const auto newBase =
        PersonalTagReconciler::updatedBase(plan.baseUsed ? _currentBase : std::nullopt, localTagsAfter, remoteTagsAfter, FileTags::isStorableLocally);
    if (!_currentBase || *_currentBase != newBase) {
        if (!_journal->setFileTagBase(path, newBase)) {
            qCWarning(lcPersonalTagSync) << "Cannot save the tag base of" << path;
            markFailed();
        }
    }

    scheduleNext();
}

void PersonalTagSyncJob::markFailed()
{
    _failedPaths.insert(_current.path);
    // A failed change reported by the feed must be fetched again next run, so the stored revision stays before it.
    if (_current.feedRevision > 0 && (_lowestFailedRevision == 0 || _current.feedRevision < _lowestFailedRevision)) {
        _lowestFailedRevision = _current.feedRevision;
    }
}

void PersonalTagSyncJob::finish()
{
    if (!_aborted && !_feedFailed && _feedRevision > 0) {
        const auto revision = _lowestFailedRevision > 0 ? _lowestFailedRevision - 1 : _feedRevision;
        // A full resync that failed for some file must not be stored as revision 0, which would mean "never synced".
        if (revision > 0) {
            _journal->keyValueStoreSet(QString::fromLatin1(PersonalTags::revisionKey), revision);
        }
    }
    if (!_journal->getLocalOnlyTags([this](const QString &path, const QStringList &tags) {
            for (const auto &tag : tags) {
                _result.localOnlyTags[tag].append(_localPath + path);
            }
        })) {
        qCWarning(lcPersonalTagSync) << "Cannot list the local-only tags";
    }
    _result.finishedAt = QDateTime::currentDateTimeUtc();
    _result.failedItems = static_cast<int>(_failedPaths.size());
    _result.requestFailed = _result.requestFailed || _feedFailed;
    Q_EMIT finished();
}

QString PersonalTagSyncJob::localFilePath() const
{
    return _localPath + _current.path;
}

}
