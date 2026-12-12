/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fakepersonaltagsserver.h"

#include "syncenginetestutils.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrlQuery>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{

constexpr auto apiPrefix = "/ocs/v2.php/apps/personal_tags/api/v1/"_L1;
constexpr auto httpBadRequest = 400;
constexpr auto httpNotFound = 404;
constexpr auto httpGone = 410;

QByteArray ocsResponse(const QJsonObject &data)
{
    const auto meta = QJsonObject{{u"status"_s, u"ok"_s}, {u"statuscode"_s, 200}, {u"message"_s, u"OK"_s}};
    return QJsonDocument(QJsonObject{{u"ocs"_s, QJsonObject{{u"meta"_s, meta}, {u"data"_s, data}}}}).toJson(QJsonDocument::Compact);
}

QStringList sorted(QStringList tags)
{
    tags.removeDuplicates();
    std::sort(tags.begin(), tags.end());
    return tags;
}

QStringList toStringList(const QJsonValue &value)
{
    auto result = QStringList{};
    const auto array = value.toArray();
    for (const auto &item : array) {
        result.append(item.toString());
    }
    return result;
}

}

void FakePersonalTagsServer::setTags(qint64 fileId, const QStringList &tags)
{
    _tags.insert(fileId, sorted(tags));
    recordChange(fileId);
}

QStringList FakePersonalTagsServer::tags(qint64 fileId) const
{
    return _tags.value(fileId);
}

void FakePersonalTagsServer::setAccessibleFiles(const QList<qint64> &fileIds)
{
    _accessibleFiles = fileIds;
}

void FakePersonalTagsServer::purgeUpTo(qint64 revision)
{
    _purgedRevision = revision;
    for (auto it = _changeRevisions.begin(); it != _changeRevisions.end();) {
        const auto isTombstone = _tags.value(it.key()).isEmpty();
        it = isTombstone && it.value() <= revision ? _changeRevisions.erase(it) : std::next(it);
    }
}

QNetworkReply *FakePersonalTagsServer::handle(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData, QObject *parent)
{
    const auto path = request.url().path();
    const auto prefixIndex = path.indexOf(apiPrefix);
    if (prefixIndex < 0) {
        return nullptr;
    }
    const auto endpoint = path.mid(prefixIndex + apiPrefix.size());
    const auto verb = op == QNetworkAccessManager::CustomOperation ? request.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray()
                                                                   : QByteArray{op == QNetworkAccessManager::PostOperation ? "POST" : "GET"};
    const auto body = outgoingData ? QJsonDocument::fromJson(outgoingData->peek(outgoingData->bytesAvailable())).object() : QJsonObject{};

    if (endpoint == "changes"_L1 && verb == "GET") {
        return changes(op, request, parent);
    }
    if (endpoint == "files/tags"_L1 && verb == "POST") {
        return lookup(op, request, body, parent);
    }
    static const auto patchPath = QRegularExpression(u"^files/(\\d+)/tags$"_s);
    if (const auto match = patchPath.match(endpoint); match.hasMatch() && verb == "PATCH") {
        return patch(op, request, match.captured(1).toLongLong(), body, parent);
    }
    return new FakeErrorReply(op, request, parent, httpNotFound);
}

QNetworkReply *FakePersonalTagsServer::changes(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QObject *parent)
{
    ++changesRequests;
    if (failChangesWith) {
        return new FakeErrorReply(op, request, parent, failChangesWith);
    }
    const auto query = QUrlQuery(request.url());
    const auto since = query.queryItemValue(u"since"_s).toLongLong();
    const auto limit = query.queryItemValue(u"limit"_s).toInt();
    if (limit < 1 || limit > 500) {
        return new FakeErrorReply(op, request, parent, httpBadRequest);
    }
    if (since > 0 && since < _purgedRevision) {
        return new FakeErrorReply(op, request, parent, httpGone);
    }

    auto entries = QList<std::pair<qint64, qint64>>{};
    for (auto it = _changeRevisions.cbegin(); it != _changeRevisions.cend(); ++it) {
        if (it.value() > since) {
            entries.append({it.value(), it.key()});
        }
    }
    std::sort(entries.begin(), entries.end());
    const auto hasMore = entries.size() > limit;
    entries = entries.mid(0, limit);

    auto changes = QJsonArray{};
    for (const auto &[revision, fileId] : std::as_const(entries)) {
        changes.append(QJsonObject{{u"fileId"_s, fileId}, {u"revision"_s, revision}, {u"tags"_s, QJsonArray::fromStringList(_tags.value(fileId))}});
    }
    const auto next = entries.isEmpty() ? since : entries.last().first;
    return new FakePayloadReply(op, request, ocsResponse({{u"revision"_s, next}, {u"hasMore"_s, hasMore}, {u"changes"_s, changes}}), parent);
}

QNetworkReply *FakePersonalTagsServer::lookup(QNetworkAccessManager::Operation op, const QNetworkRequest &request, const QJsonObject &body, QObject *parent)
{
    ++lookupRequests;
    if (failLookupWith) {
        return new FakeErrorReply(op, request, parent, failLookupWith);
    }
    const auto fileIds = body.value("fileIds"_L1).toArray();
    if (fileIds.size() > 1000) {
        return new FakeErrorReply(op, request, parent, httpBadRequest);
    }
    auto files = QJsonArray{};
    for (const auto &value : fileIds) {
        const auto fileId = value.toInteger();
        if (isAccessible(fileId)) {
            files.append(QJsonObject{{u"fileId"_s, fileId}, {u"tags"_s, QJsonArray::fromStringList(_tags.value(fileId))}});
        }
    }
    return new FakePayloadReply(op, request, ocsResponse({{u"files"_s, files}}), parent);
}

QNetworkReply *
FakePersonalTagsServer::patch(QNetworkAccessManager::Operation op, const QNetworkRequest &request, qint64 fileId, const QJsonObject &body, QObject *parent)
{
    patchBodies.append(body);
    if (failPatchWith) {
        return new FakeErrorReply(op, request, parent, failPatchWith);
    }
    if (!isAccessible(fileId)) {
        return new FakeErrorReply(op, request, parent, httpNotFound);
    }
    const auto add = toStringList(body.value("add"_L1));
    const auto remove = toStringList(body.value("remove"_L1));
    for (const auto &tag : add) {
        if (remove.contains(tag) || tag.contains(u',') || tag != tag.trimmed()) {
            return new FakeErrorReply(op, request, parent, httpBadRequest);
        }
    }

    auto tags = _tags.value(fileId);
    const auto before = tags;
    tags.append(add);
    tags = sorted(tags);
    for (const auto &tag : remove) {
        tags.removeAll(tag);
    }
    if (tags != before) {
        _tags.insert(fileId, tags);
        recordChange(fileId);
    }
    return new FakePayloadReply(op, request, ocsResponse({{u"tags"_s, QJsonArray::fromStringList(tags)}, {u"revision"_s, _revision}}), parent);
}

bool FakePersonalTagsServer::isAccessible(qint64 fileId) const
{
    return !_accessibleFiles || _accessibleFiles->contains(fileId);
}

void FakePersonalTagsServer::recordChange(qint64 fileId)
{
    _changeRevisions.insert(fileId, ++_revision);
}
