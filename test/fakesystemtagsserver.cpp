/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "fakesystemtagsserver.h"

#include "syncenginetestutils.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{

constexpr auto relationsPath = "/remote.php/dav/systemtags-relations/files/"_L1;
constexpr auto catalogPath = "/remote.php/dav/systemtags/"_L1;
constexpr auto filesPath = "/remote.php/dav/files/"_L1;
constexpr auto appNamespace = "https://github.com/michael-markl/personal-tags-for-nextcloud/ns/systemtags-sync"_L1;
constexpr auto httpNotFound = 404;
constexpr auto httpForbidden = 403;
constexpr auto httpConflict = 409;
constexpr auto httpBadRequest = 400;
constexpr auto httpPreconditionFailed = 412;

QString boolText(bool value)
{
    return value ? u"true"_s : u"false"_s;
}

// The paths of all ancestors of @p path, from the root.
QStringList ancestorsOf(const QString &path)
{
    auto ancestors = QStringList{QString{}};
    const auto parts = path.split(u'/', Qt::SkipEmptyParts);
    auto current = QString{};
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        current = current.isEmpty() ? parts.at(i) : current + u'/' + parts.at(i);
        ancestors.append(current);
    }
    return ancestors;
}

}

FakeSystemTagsServer::FakeSystemTagsServer(FileInfo &remoteRoot)
    : _remoteRoot(remoteRoot)
{
    refresh();
}

QString FakeSystemTagsServer::createTag(const QString &name, bool userVisible, bool canAssign)
{
    const auto id = QString::number(_nextTagId++);
    _tags.append({id, name, userVisible, canAssign});
    return id;
}

void FakeSystemTagsServer::renameTag(const QString &tagId, const QString &name)
{
    for (auto &tag : _tags) {
        if (tag.id == tagId) {
            tag.name = name;
            for (auto it = _assignments.cbegin(); it != _assignments.cend(); ++it) {
                if (it.value().contains(tagId)) {
                    changed(it.key(), !tag.userVisible);
                }
            }
        }
    }
    refresh();
}

void FakeSystemTagsServer::assign(const QString &path, const QString &name, bool userVisible)
{
    const auto *tag = tagByName(name, userVisible);
    const auto id = tag ? tag->id : createTag(name, userVisible);
    _assignments[fileIdOf(path)].insert(id);
    changed(fileIdOf(path), !userVisible);
    refresh();
}

void FakeSystemTagsServer::unassign(const QString &path, const QString &name)
{
    for (const auto &tag : std::as_const(_tags)) {
        if (tag.name == name && _assignments[fileIdOf(path)].remove(tag.id)) {
            changed(fileIdOf(path), !tag.userVisible);
        }
    }
    refresh();
}

QStringList FakeSystemTagsServer::tags(const QString &path, bool userVisible) const
{
    auto names = QStringList{};
    const auto assigned = _assignments.value(fileIdOf(path));
    for (const auto &tag : _tags) {
        if (tag.userVisible == userVisible && assigned.contains(tag.id)) {
            names.append(tag.name);
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

QString FakeSystemTagsServer::tagId(const QString &name) const
{
    for (const auto &tag : _tags) {
        if (tag.name == name) {
            return tag.id;
        }
    }
    return {};
}

qint64 FakeSystemTagsServer::fileIdOf(const QString &path) const
{
    // find() only reads with EtagsAction::Keep.
    const auto *node = const_cast<FileInfo &>(_remoteRoot).find(path);
    return node ? node->numericFileId().toLongLong() : 0;
}

const FakeSystemTagsServer::Tag *FakeSystemTagsServer::tagByName(const QString &name, bool userVisible) const
{
    for (const auto &tag : _tags) {
        if (tag.name == name && tag.userVisible == userVisible) {
            return &tag;
        }
    }
    return nullptr;
}

bool FakeSystemTagsServer::canSee(const Tag &tag) const
{
    return tag.userVisible || admin;
}

void FakeSystemTagsServer::changed(qint64 fileId, bool hidden)
{
    // Find the node's path, then give it and its ancestors a new value, like the app's propagation.
    auto path = QString{};
    const std::function<bool(const FileInfo &)> search = [&](const FileInfo &node) {
        if (node.numericFileId().toLongLong() == fileId) {
            path = node.path();
            return true;
        }
        return std::any_of(node.children.cbegin(), node.children.cend(), search);
    };
    if (!search(_remoteRoot)) {
        return;
    }
    const auto value = "e"_ba + QByteArray::number(_nextEtag++);
    auto paths = ancestorsOf(path);
    paths.append(path);
    for (const auto &affected : std::as_const(paths)) {
        (hidden ? _hiddenEtags : _etags).insert(fileIdOf(affected), value);
    }
}

void FakeSystemTagsServer::refresh()
{
    writeProperties(_remoteRoot);
}

void FakeSystemTagsServer::writeProperties(FileInfo &node)
{
    const auto fileId = node.numericFileId().toLongLong();
    auto xml = u"<nc:system-tags>"_s;
    const auto assigned = _assignments.value(fileId);
    for (const auto &tag : std::as_const(_tags)) {
        if (assigned.contains(tag.id) && canSee(tag)) {
            xml += u"<nc:system-tag oc:id=\"%1\" oc:can-assign=\"%2\" oc:user-visible=\"%3\">%4</nc:system-tag>"_s.arg(tag.id,
                                                                                                                       boolText(tag.canAssign || admin),
                                                                                                                       boolText(tag.userVisible),
                                                                                                                       tag.name.toHtmlEscaped());
        }
    }
    xml += u"</nc:system-tags>"_s;
    xml += u"<st:systemtags-etag xmlns:st=\"%1\">%2</st:systemtags-etag>"_s.arg(appNamespace, QString::fromLatin1(_etags.value(fileId)));
    if (admin) {
        xml +=
            u"<st:hidden-systemtags-etag xmlns:st=\"%1\">%2</st:hidden-systemtags-etag>"_s.arg(appNamespace, QString::fromLatin1(_hiddenEtags.value(fileId)));
    }
    node.extraDavProperties = xml.toUtf8();
    for (auto &child : node.children) {
        writeProperties(child);
    }
}

QNetworkReply *FakeSystemTagsServer::handle(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData, QObject *parent)
{
    const auto path = request.url().path();
    const auto verb = request.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray();

    if (const auto index = path.indexOf(relationsPath); index >= 0) {
        return relations(op, request, path.mid(index + relationsPath.size()).split(u'/', Qt::SkipEmptyParts), outgoingData, parent);
    }
    if (path.contains(catalogPath) && verb == "PROPFIND") {
        return catalog(op, request, parent);
    }
    if (const auto index = path.indexOf(filesPath); index >= 0 && verb == "PROPFIND") {
        // Record the listed folder, relative to the user's root, and let the default handler answer.
        auto listed = path.mid(index + filesPath.size()).section(u'/', 1);
        while (listed.endsWith(u'/')) {
            listed.chop(1);
        }
        listedPaths.append(listed);
    }
    return nullptr;
}

QNetworkReply *FakeSystemTagsServer::relations(QNetworkAccessManager::Operation op,
                                               const QNetworkRequest &request,
                                               const QStringList &parts,
                                               QIODevice *outgoingData,
                                               QObject *parent)
{
    ++relationRequests;
    if (failRelationsWith) {
        return new FakeErrorReply(op, request, parent, failRelationsWith);
    }
    const auto verb = op == QNetworkAccessManager::PutOperation ? "PUT"_ba
        : op == QNetworkAccessManager::PostOperation            ? "POST"_ba
        : op == QNetworkAccessManager::DeleteOperation          ? "DELETE"_ba
                                                                : request.attribute(QNetworkRequest::CustomVerbAttribute).toByteArray();
    const auto fileId = parts.value(0).toLongLong();

    if (verb == "POST" && parts.size() == 1) {
        // Peek: the client's HTTP logger reads the body after this.
        const auto body = QJsonDocument::fromJson(outgoingData ? outgoingData->peek(outgoingData->bytesAvailable()) : QByteArray{}).object();
        const auto name = body.value("name"_L1).toString();
        if (name.isEmpty()) {
            return new FakeErrorReply(op, request, parent, httpBadRequest);
        }
        if (creationForbidden) {
            return new FakeErrorReply(op, request, parent, httpForbidden);
        }
        for (const auto &tag : std::as_const(_tags)) {
            if (tag.name.compare(name, Qt::CaseInsensitive) == 0) {
                return new FakeErrorReply(op, request, parent, httpConflict);
            }
        }
        const auto id = createTag(name, body.value("userVisible"_L1).toBool(true));
        _assignments[fileId].insert(id);
        changed(fileId, false);
        refresh();
        auto *reply = new FakeJsonReply(op, request, parent, 201);
        reply->setRawHeader("Content-Location", "/owncloud/remote.php/dav/systemtags/" + id.toUtf8());
        return reply;
    }

    const auto tagId = parts.value(1);
    const Tag *tag = nullptr;
    for (const auto &candidate : std::as_const(_tags)) {
        if (candidate.id == tagId && canSee(candidate)) {
            tag = &candidate;
        }
    }
    if (!tag) {
        return new FakeErrorReply(op, request, parent, httpPreconditionFailed);
    }
    if (!tag->canAssign && !admin) {
        return new FakeErrorReply(op, request, parent, httpForbidden);
    }
    const auto hidden = !tag->userVisible;
    if (verb == "PUT") {
        _assignments[fileId].insert(tagId);
        changed(fileId, hidden);
        refresh();
        return new FakeJsonReply(op, request, parent, 201);
    }
    if (verb == "DELETE") {
        if (!_assignments[fileId].remove(tagId)) {
            return new FakeErrorReply(op, request, parent, httpNotFound);
        }
        changed(fileId, hidden);
        refresh();
        return new FakeJsonReply(op, request, parent, 204);
    }
    return new FakeErrorReply(op, request, parent, httpNotFound);
}

QNetworkReply *FakeSystemTagsServer::catalog(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QObject *parent)
{
    auto xml =
        u"<?xml version=\"1.0\"?><d:multistatus xmlns:d=\"DAV:\" xmlns:oc=\"http://owncloud.org/ns\">"
        "<d:response><d:href>/owncloud/remote.php/dav/systemtags/</d:href><d:propstat><d:prop><d:resourcetype><d:collection/></d:resourcetype>"
        "</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>"_s;
    for (const auto &tag : std::as_const(_tags)) {
        if (!canSee(tag)) {
            continue;
        }
        xml +=
            u"<d:response><d:href>/owncloud/remote.php/dav/systemtags/%1</d:href><d:propstat><d:prop>"
            "<oc:id>%1</oc:id><oc:display-name>%2</oc:display-name><oc:user-visible>%3</oc:user-visible><oc:can-assign>%4</oc:can-assign>"
            "</d:prop><d:status>HTTP/1.1 200 OK</d:status></d:propstat></d:response>"_s.arg(tag.id,
                                                                                            tag.name.toHtmlEscaped(),
                                                                                            boolText(tag.userVisible),
                                                                                            boolText(tag.canAssign || admin));
    }
    xml += u"</d:multistatus>"_s;
    auto reply = new FakePropfindReply(xml.toUtf8(), op, request, parent);
    reply->open(QIODevice::ReadOnly);
    return reply;
}
