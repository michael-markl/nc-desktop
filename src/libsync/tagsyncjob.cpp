/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "tagsyncjob.h"

#include "account.h"
#include "common/syncjournaldb.h"
#include "common/syncjournalfilerecord.h"
#include "common/utility.h"
#include "filetags.h"
#include "networkjobs.h"
#include "personaltags.h"

#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkReply>
#include <QUrlQuery>

#include <memory>

using namespace Qt::StringLiterals;

namespace OCC
{

Q_LOGGING_CATEGORY(lcTagSync, "nextcloud.sync.tags", QtInfoMsg)

namespace
{

using Namespace = TagSyncPlanner::Namespace;

constexpr auto httpGone = 410;
constexpr auto httpNotFound = 404;
constexpr auto httpForbidden = 403;
constexpr auto httpConflict = 409;
constexpr auto ownCloudNamespace = "http://owncloud.org/ns:";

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

bool isSuccess(int status)
{
    return status >= 200 && status < 300;
}

QStringList systemTagNames(const std::optional<RemoteSystemTags> &tags, bool userVisible)
{
    auto names = QStringList{};
    for (const auto &tag : tags.value_or(RemoteSystemTags{})) {
        if (tag.userVisible == userVisible) {
            names.append(tag.name);
        }
    }
    return names;
}

bool hasPersonalTags(const std::optional<QStringList> &base)
{
    for (const auto &tag : base.value_or(QStringList{})) {
        if (TagSyncPlanner::namespaceOf(tag) == Namespace::Personal) {
            return true;
        }
    }
    return false;
}
}

TagSyncJob::TagSyncJob(AccountPtr account,
                       SyncJournalDb *journal,
                       const QString &localPath,
                       const QString &remotePath,
                       const QByteArray &instanceId,
                       const TagSyncPlanner::Options &options,
                       const QHash<QString, std::optional<RemoteSystemTags>> &candidates,
                       const QHash<QString, SystemTagsEtags> &listedFolders,
                       const QSet<QString> &transferredPaths,
                       QObject *parent)
    : QObject(parent)
    , _account(std::move(account))
    , _journal(journal)
    , _localPath(localPath)
    , _remotePath(remotePath)
    , _instanceId(instanceId)
    , _options(options)
    , _discoveryCandidates(candidates)
    , _listedFolders(listedFolders)
    , _transferredPaths(transferredPaths)
{
}

void TagSyncJob::start()
{
    if (!_options.personal) {
        collectCandidates();
        return;
    }
    const auto revision = _journal->keyValueStoreGetInt(QString::fromLatin1(PersonalTags::revisionKey), 0);
    _fullResync = revision == 0;
    fetchChanges(revision);
}

void TagSyncJob::abort()
{
    _aborted = true;
    if (_networkJob && _networkJob->reply()) {
        _networkJob->reply()->abort();
    }
}

bool TagSyncJob::isAborted() const
{
    return _aborted;
}

TagSyncResult TagSyncJob::result() const
{
    return _result;
}

void TagSyncJob::fetchChanges(qint64 since)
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

void TagSyncJob::handleChanges(const QJsonDocument &json, int statusCode, qint64 since)
{
    if (_aborted) {
        finish();
        return;
    }
    if (statusCode == httpGone) {
        qCInfo(lcTagSync) << "Change records were purged on the server, synchronizing all personal tags again";
        _feedTags.clear();
        _feedRevisions.clear();
        _fullResync = true;
        fetchChanges(0);
        return;
    }
    if (json.isNull()) {
        qCWarning(lcTagSync) << "Cannot fetch personal tag changes, status" << statusCode;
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

TagSyncJob::Candidate &TagSyncJob::candidateFor(const QString &path, qint64 fileId)
{
    const auto it = _candidateIndex.constFind(path);
    if (it != _candidateIndex.constEnd()) {
        return _candidates[*it];
    }
    _candidateIndex.insert(path, _candidates.size());
    _candidates.append({path, fileId, std::nullopt, std::nullopt, 0});
    return _candidates.last();
}

void TagSyncJob::collectCandidates()
{
    if (_options.personal) {
        if (_instanceId.isEmpty() && !_feedTags.isEmpty()) {
            // Without it, feed entries cannot be matched to records; keep the revision so they are fetched again.
            qCWarning(lcTagSync) << "The server's instance ID is unknown, ignoring the change feed";
            _feedFailed = true;
        } else {
            for (auto it = _feedTags.cbegin(); it != _feedTags.cend(); ++it) {
                const auto fileId = it.key();
                const auto davFileId = SyncJournalDb::formatDavFileIdPrefix(fileId) + _instanceId;
                if (!_journal->getFileRecordsByFileId(davFileId, [&](const SyncJournalFileRecord &record) {
                        if (record.isValid()) {
                            auto &candidate = candidateFor(record.path(), record.numericFileId().toLongLong());
                            candidate.personalTags = it.value();
                            candidate.feedRevision = _feedRevisions.value(fileId);
                        }
                    })) {
                    qCWarning(lcTagSync) << "Cannot look up file" << fileId << "in the journal";
                }
            }
        }
    }

    for (auto it = _discoveryCandidates.cbegin(); it != _discoveryCandidates.cend(); ++it) {
        SyncJournalFileRecord record;
        if (_journal->getFileRecord(it.key(), &record) && record.isValid()) {
            auto &candidate = candidateFor(record.path(), record.numericFileId().toLongLong());
            if (it.value()) {
                candidate.systemTags = it.value();
            }
        }
    }

    // After a full feed, files it does not list have no personal tags on the server.
    if (_options.personal && _fullResync && !_feedFailed) {
        if (!_journal->getFilesBelowPath(QByteArray{}, [&](const SyncJournalFileRecord &record) {
                if (hasPersonalTags(record._tagBase)) {
                    auto &candidate = candidateFor(record.path(), record.numericFileId().toLongLong());
                    if (!candidate.personalTags) {
                        candidate.personalTags = QStringList{};
                    }
                }
            })) {
            qCWarning(lcTagSync) << "Cannot list the journal for a full resync";
        }
    }

    qCInfo(lcTagSync) << "Reconciling the tags of" << _candidates.size() << "items";
    lookUpPersonalTags();
}

void TagSyncJob::lookUpPersonalTags()
{
    if (_aborted) {
        finish();
        return;
    }
    auto requested = QList<qint64>{};
    while (_options.personal && _lookupIndex < _candidates.size() && requested.size() < PersonalTags::lookupBatchSize) {
        const auto &candidate = _candidates.at(_lookupIndex++);
        if (!candidate.personalTags && candidate.fileId > 0) {
            requested.append(candidate.fileId);
        }
    }
    if (requested.isEmpty()) {
        lookUpSystemTags();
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

void TagSyncJob::handleLookup(const QJsonDocument &json, int statusCode, const QList<qint64> &requested)
{
    if (json.isNull()) {
        // The affected files keep std::nullopt and their personal tags are skipped; local changes are retried next run.
        qCWarning(lcTagSync) << "Cannot look up personal tags of" << requested.size() << "files, status" << statusCode;
        _result.requestFailed = true;
    } else {
        const auto files = ocsData(json).value("files"_L1).toArray();
        auto found = QHash<qint64, QStringList>{};
        for (const auto &value : files) {
            const auto file = value.toObject();
            found.insert(file.value("fileId"_L1).toInteger(), tagsFromJson(file.value("tags"_L1)));
        }
        for (auto &candidate : _candidates) {
            if (!candidate.personalTags && found.contains(candidate.fileId)) {
                candidate.personalTags = found.value(candidate.fileId);
            }
        }
    }
    lookUpPersonalTags();
}

void TagSyncJob::lookUpSystemTags()
{
    if (_aborted) {
        finish();
        return;
    }
    while (_options.shared && _systemLookupIndex < _candidates.size() && _candidates.at(_systemLookupIndex).systemTags) {
        ++_systemLookupIndex;
    }
    if (!_options.shared || _systemLookupIndex >= _candidates.size()) {
        scheduleNext();
        return;
    }

    // A file whose folder was not listed: read its system tags directly.
    const auto index = _systemLookupIndex++;
    auto job = new LsColJob(_account, _remotePath + _candidates.at(index).path);
    job->setProperties({"http://nextcloud.org/ns:system-tags"});
    auto first = std::make_shared<bool>(true);
    connect(job, &LsColJob::directoryListingIterated, this, [this, index, first](const QString &, const QMap<QString, QString> &properties) {
        if (!*first) {
            return;
        }
        *first = false;
        auto info = RemoteInfo{};
        LsColJob::propertyMapToRemoteInfo(properties, RemotePermissions::MountedPermissionAlgorithm::UseMountRootProperty, info);
        _candidates[index].systemTags = info.systemTags;
    });
    connect(job, &LsColJob::finishedWithoutError, this, &TagSyncJob::lookUpSystemTags);
    connect(job, &LsColJob::finishedWithError, this, [this, index](QNetworkReply *reply) {
        qCWarning(lcTagSync) << "Cannot read the system tags of" << _candidates.at(index).path << (reply ? reply->errorString() : QString{});
        _result.requestFailed = true;
        lookUpSystemTags();
    });
    _networkJob = job;
    job->start();
}

void TagSyncJob::scheduleNext()
{
    // Return to the event loop between files so a long list does not block it.
    QMetaObject::invokeMethod(this, &TagSyncJob::processNext, Qt::QueuedConnection);
}

void TagSyncJob::processNext()
{
    if (_aborted || _nextIndex >= _candidates.size()) {
        finish();
        return;
    }

    _current = _candidates.at(_nextIndex++);
    const auto &path = _current.path;

    SyncJournalFileRecord record;
    if (!_journal->getFileRecord(path, &record) || !record.isValid()) {
        qCDebug(lcTagSync) << "Skipping item without a record:" << path;
        scheduleNext();
        return;
    }
    if (record.isVirtualFile() || record.isE2eEncrypted() || record._type == ItemTypeSoftLink) {
        qCDebug(lcTagSync) << "Skipping item whose tags are not synchronized:" << path;
        scheduleNext();
        return;
    }

    const auto localTags = FileTags::readLocalTags(localFilePath());
    if (!localTags) {
        qCInfo(lcTagSync) << "Skipping item whose local tags cannot be read:" << path;
        markFailed();
        scheduleNext();
        return;
    }

    const auto localOnly = TagSyncPlanner::localOnlyTags(*localTags, _options);
    if (localOnly != record._localOnlyTags && !_journal->setFileLocalOnlyTags(path, localOnly)) {
        qCWarning(lcTagSync) << "Cannot save the local-only tags of" << path;
    }

    _currentInput = {record._tagBase,
                     *localTags,
                     _options.personal ? _current.personalTags : std::nullopt,
                     _options.shared ? _current.systemTags : std::nullopt,
                     _transferredPaths.contains(path)};
    _currentPlan = TagSyncPlanner::plan(_currentInput, _options);
    if (!_currentPlan.isPlanned()) {
        qCDebug(lcTagSync) << "Skipping item whose server tags are unknown:" << path;
        scheduleNext();
        return;
    }

    _currentRemoteAfter = {_current.personalTags.value_or(QStringList{}),
                           systemTagNames(_current.systemTags, true),
                           systemTagNames(_current.systemTags, false)};
    _currentChangedRemote = false;
    _pendingRequests.clear();
    const auto &personal = _currentPlan.personal;
    if (personal.planned && (!personal.add.isEmpty() || !personal.remove.isEmpty())) {
        _pendingRequests.append([this] {
            changePersonalTags(_currentPlan.personal.add, _currentPlan.personal.remove);
        });
    }
    queueSystemTagRequests(Namespace::Shared, _currentPlan.shared);
    queueSystemTagRequests(Namespace::Hidden, _currentPlan.hidden);
    runNextRequest();
}

void TagSyncJob::queueSystemTagRequests(Namespace ns, const TagSyncPlanner::NamespacePlan &plan)
{
    if (!plan.planned) {
        return;
    }
    if (_current.fileId <= 0 && (!plan.add.isEmpty() || !plan.remove.isEmpty())) {
        qCWarning(lcTagSync) << "Cannot change the system tags of" << _current.path << "without its file ID";
        markFailed();
        return;
    }
    const auto userVisible = ns == Namespace::Shared;
    for (const auto &name : plan.remove) {
        for (const auto &tag : _current.systemTags.value_or(RemoteSystemTags{})) {
            if (tag.userVisible != userVisible || tag.name != name) {
                continue;
            }
            _pendingRequests.append([this, ns, tag] {
                qCInfo(lcTagSync) << "Removing system tag" << tag.name << "from" << _current.path;
                sendRelationRequest("DELETE", tag.id, [this, ns, tag](int status) {
                    if (isSuccess(status) || status == httpNotFound) {
                        remoteAfter(ns).removeAll(tag.name);
                        _currentChangedRemote = true;
                    } else if (status == httpForbidden) {
                        ++_result.unsharedTags;
                    } else {
                        qCWarning(lcTagSync) << "Cannot remove system tag" << tag.name << "from" << _current.path << "status" << status;
                        markFailed();
                    }
                    runNextRequest();
                });
            });
        }
    }
    for (const auto &name : plan.add) {
        _pendingRequests.append([this, ns, name] {
            assignSystemTag(ns, name, true);
        });
    }
}

void TagSyncJob::runNextRequest()
{
    if (_aborted) {
        finish();
        return;
    }
    if (_pendingRequests.isEmpty()) {
        if (_currentChangedRemote) {
            ++_result.remoteChanges;
        }
        writeLocalTagsAndBase();
        return;
    }
    const auto request = _pendingRequests.takeFirst();
    request();
}

void TagSyncJob::changePersonalTags(const QStringList &add, const QStringList &remove)
{
    qCInfo(lcTagSync) << "Changing the personal tags of" << _current.path << "- adding" << add << "removing" << remove;

    auto job = new JsonApiJob(_account, PersonalTags::apiPath(u"files/%1/tags"_s.arg(_current.fileId)), this);
    job->setVerb(SimpleApiJob::Verb::Patch);
    job->setBody(QJsonDocument(QJsonObject{
        {u"add"_s, QJsonArray::fromStringList(add)},
        {u"remove"_s, QJsonArray::fromStringList(remove)},
    }));
    connect(job, &JsonApiJob::jsonReceived, this, [this](const QJsonDocument &json, int statusCode) {
        if (json.isNull()) {
            if (statusCode == httpNotFound) {
                qCInfo(lcTagSync) << "The server does not know" << _current.path << "- skipping its personal tags";
            } else {
                qCWarning(lcTagSync) << "Cannot change the personal tags of" << _current.path << "status" << statusCode;
                markFailed();
            }
            // Leave the personal part of the base as it was, so the change is retried.
            _currentPlan.personal.planned = false;
        } else {
            _currentRemoteAfter.personal = tagsFromJson(ocsData(json).value("tags"_L1));
            _currentChangedRemote = true;
        }
        runNextRequest();
    });
    _networkJob = job;
    job->start();
}

void TagSyncJob::assignSystemTag(Namespace ns, const QString &name, bool retryAfterConflict)
{
    withCatalog(
        [this, ns, name, retryAfterConflict](bool ok) {
            if (!ok) {
                markFailed();
                runNextRequest();
                return;
            }
            const auto userVisible = ns == Namespace::Shared;
            const auto tag = catalogTag(name);
            if (!tag) {
                if (userVisible) {
                    createSystemTag(name);
                    return;
                }
                qCInfo(lcTagSync) << "Hidden system tag" << name << "does not exist, not creating it";
                ++_result.unsharedTags;
                runNextRequest();
                return;
            }
            if (tag->userVisible != userVisible || !tag->canAssign) {
                qCInfo(lcTagSync) << "System tag" << name << "cannot be assigned from this client";
                ++_result.unsharedTags;
                runNextRequest();
                return;
            }
            qCInfo(lcTagSync) << "Assigning system tag" << tag->name << "to" << _current.path;
            const auto tagName = tag->name;
            sendRelationRequest("PUT", tag->id, [this, ns, tagName, retryAfterConflict](int status) {
                if (isSuccess(status) || status == httpConflict) {
                    remoteAfter(ns).append(tagName);
                    _currentChangedRemote = true;
                } else if (status == httpForbidden) {
                    ++_result.unsharedTags;
                } else if (status == httpNotFound && retryAfterConflict) {
                    // The tag was deleted meanwhile; look again.
                    _catalog.reset();
                    assignSystemTag(ns, tagName, false);
                    return;
                } else {
                    qCWarning(lcTagSync) << "Cannot assign system tag" << tagName << "to" << _current.path << "status" << status;
                    markFailed();
                }
                runNextRequest();
            });
        },
        false);
}

void TagSyncJob::sendRelationRequest(const QByteArray &verb, const QString &tagId, const std::function<void(int status)> &done)
{
    const auto url = Utility::concatUrlPath(_account->url(), u"remote.php/dav/systemtags-relations/files/%1/%2"_s.arg(_current.fileId).arg(tagId));
    auto job = new SimpleNetworkJob(_account, this);
    connect(job, &SimpleNetworkJob::finishedSignal, this, [done](QNetworkReply *reply) {
        done(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    });
    _networkJob = job;
    auto *body = new QBuffer(job);
    body->open(QIODevice::ReadOnly);
    job->startRequest(verb, url, QNetworkRequest{}, body);
}

void TagSyncJob::createSystemTag(const QString &name)
{
    qCInfo(lcTagSync) << "Creating system tag" << name << "for" << _current.path;
    const auto url = Utility::concatUrlPath(_account->url(), u"remote.php/dav/systemtags-relations/files/%1"_s.arg(_current.fileId));
    auto request = QNetworkRequest{};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json"_ba);
    auto job = new SimpleNetworkJob(_account, this);
    auto *body = new QBuffer(job);
    body->setData(QJsonDocument(QJsonObject{{u"name"_s, name}, {u"userVisible"_s, true}, {u"userAssignable"_s, true}}).toJson(QJsonDocument::Compact));
    body->open(QIODevice::ReadOnly);
    connect(job, &SimpleNetworkJob::finishedSignal, this, [this, name](QNetworkReply *reply) {
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (isSuccess(status)) {
            const auto location = QString::fromUtf8(reply->rawHeader("Content-Location"));
            const auto id = location.section(u'/', -1, -1, QString::SectionSkipEmpty);
            if (_catalog && !id.isEmpty()) {
                _catalog->append({id, name, true, true});
            }
            remoteAfter(Namespace::Shared).append(name);
            _currentChangedRemote = true;
        } else if (status == httpConflict) {
            // A tag with this name exists in another case or as a hidden tag.
            withCatalog(
                [this, name](bool) {
                    assignSystemTag(Namespace::Shared, name, false);
                },
                true);
            return;
        } else if (status == httpForbidden) {
            qCInfo(lcTagSync) << "Not allowed to create system tag" << name;
            ++_result.unsharedTags;
        } else {
            qCWarning(lcTagSync) << "Cannot create system tag" << name << "status" << status;
            markFailed();
        }
        runNextRequest();
    });
    _networkJob = job;
    job->startRequest("POST", url, request, body);
}

void TagSyncJob::withCatalog(const std::function<void(bool ok)> &next, bool reload)
{
    if (_catalog && !reload) {
        next(true);
        return;
    }
    auto job = new LsColJob(_account, Utility::concatUrlPath(_account->url(), u"remote.php/dav/systemtags/"_s));
    job->setProperties({QByteArray(ownCloudNamespace) + "id",
                        QByteArray(ownCloudNamespace) + "display-name",
                        QByteArray(ownCloudNamespace) + "user-visible",
                        QByteArray(ownCloudNamespace) + "can-assign"});
    auto catalog = std::make_shared<QVector<CatalogTag>>();
    connect(job, &LsColJob::directoryListingIterated, this, [catalog](const QString &, const QMap<QString, QString> &properties) {
        // The first entry is the collection itself, which has no ID.
        if (!properties.value(u"id"_s).isEmpty()) {
            catalog->append({properties.value(u"id"_s),
                             properties.value(u"display-name"_s),
                             properties.value(u"user-visible"_s) != "false"_L1,
                             properties.value(u"can-assign"_s) != "false"_L1});
        }
    });
    connect(job, &LsColJob::finishedWithoutError, this, [this, catalog, next] {
        _catalog = *catalog;
        next(true);
    });
    connect(job, &LsColJob::finishedWithError, this, [this, next](QNetworkReply *reply) {
        qCWarning(lcTagSync) << "Cannot read the list of system tags" << (reply ? reply->errorString() : QString{});
        _result.requestFailed = true;
        next(false);
    });
    _networkJob = job;
    job->start();
}

std::optional<TagSyncJob::CatalogTag> TagSyncJob::catalogTag(const QString &name) const
{
    if (!_catalog) {
        return std::nullopt;
    }
    // The server keeps tag names unique ignoring case; an exact match wins on older servers with duplicates.
    auto match = std::optional<CatalogTag>{};
    for (const auto &tag : *_catalog) {
        if (tag.name == name) {
            return tag;
        }
        if (!match && tag.name.compare(name, Qt::CaseInsensitive) == 0) {
            match = tag;
        }
    }
    return match;
}

void TagSyncJob::writeLocalTagsAndBase()
{
    const auto &path = _current.path;
    auto localTagsAfter = _currentInput.localTags;

    if (_currentPlan.newLocalTags) {
        // Do not overwrite a change the user made since the tags were read.
        const auto currentLocalTags = FileTags::readLocalTags(localFilePath());
        if (!currentLocalTags) {
            qCWarning(lcTagSync) << "Local tags became unreadable, not saving a tag base for" << path;
            markFailed();
            scheduleNext();
            return;
        }
        if (*currentLocalTags != _currentInput.localTags) {
            qCInfo(lcTagSync) << "Local tags changed meanwhile, writing them in the next sync run:" << path;
            localTagsAfter = *currentLocalTags;
        } else if (FileTags::writeLocalTags(localFilePath(), *_currentPlan.newLocalTags)) {
            qCInfo(lcTagSync) << "Wrote local tags of" << path << ":" << *_currentPlan.newLocalTags;
            localTagsAfter = *_currentPlan.newLocalTags;
            ++_result.localChanges;
        } else {
            qCWarning(lcTagSync) << "Cannot write the local tags of" << path;
            markFailed();
        }
    }

    const auto newBase = TagSyncPlanner::updatedBase(_currentInput, _currentPlan, localTagsAfter, _currentRemoteAfter);
    if (newBase && newBase != _currentInput.base) {
        if (!_journal->setFileTagBase(path, newBase)) {
            qCWarning(lcTagSync) << "Cannot save the tag base of" << path;
            markFailed();
        }
    }

    scheduleNext();
}

void TagSyncJob::markFailed()
{
    _failedPaths.insert(_current.path);
    // A failed change reported by the feed must be fetched again next run, so the stored revision stays before it.
    if (_current.feedRevision > 0 && (_lowestFailedRevision == 0 || _current.feedRevision < _lowestFailedRevision)) {
        _lowestFailedRevision = _current.feedRevision;
    }
}

void TagSyncJob::storeSystemTagsEtags()
{
    const auto containsFailure = [this](const QString &folder) {
        for (const auto &failed : std::as_const(_failedPaths)) {
            if (folder.isEmpty() || failed == folder || failed.startsWith(folder + u'/')) {
                return true;
            }
        }
        return false;
    };
    for (auto it = _listedFolders.cbegin(); it != _listedFolders.cend(); ++it) {
        // A folder with a failure keeps its old values, so it is listed again and the failure retried.
        if (containsFailure(it.key())) {
            continue;
        }
        if (it.key().isEmpty()) {
            _result.rootSystemTagsEtag = it.value().first;
            _result.rootHiddenSystemTagsEtag = it.value().second;
        } else if (!_journal->setSystemTagsEtags(it.key(), it.value().first, it.value().second)) {
            qCWarning(lcTagSync) << "Cannot save the system tag ETags of" << it.key();
        }
    }
}

void TagSyncJob::finish()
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
        qCWarning(lcTagSync) << "Cannot list the local-only tags";
    }
    if (!_aborted && _options.shared) {
        storeSystemTagsEtags();
    }
    _result.finishedAt = QDateTime::currentDateTimeUtc();
    _result.failedItems = static_cast<int>(_failedPaths.size());
    _result.requestFailed = _result.requestFailed || _feedFailed;
    Q_EMIT finished();
}

QString TagSyncJob::localFilePath() const
{
    return _localPath + _current.path;
}

QStringList &TagSyncJob::remoteAfter(Namespace ns)
{
    switch (ns) {
    case Namespace::Personal:
        return _currentRemoteAfter.personal;
    case Namespace::Shared:
        return _currentRemoteAfter.shared;
    case Namespace::Hidden:
        break;
    }
    return _currentRemoteAfter.hidden;
}
}
