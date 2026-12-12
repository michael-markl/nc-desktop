/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QSet>
#include <QStringList>

class FileInfo;
class QIODevice;
class QNetworkReply;
class QNetworkRequest;

/**
 * @brief In-memory stand-in for core's system tags and the system tags sync app.
 *
 * Keeps the tags in the remote tree's PROPFIND answers (`nc:system-tags` and the app's ETags,
 * propagated to the parent folders like the app does) and serves the tag list and the
 * `systemtags-relations` requests. Pass handle() to FakeFolder::setServerOverride(); it answers
 * nullptr for every other request.
 */
class FakeSystemTagsServer
{
public:
    explicit FakeSystemTagsServer(FileInfo &remoteRoot);

    /// Creates a tag and returns its ID.
    QString createTag(const QString &name, bool userVisible = true, bool canAssign = true);
    void renameTag(const QString &tagId, const QString &name);
    /// Assigns a tag to the remote file at @p path, like the Files app does; creates the tag if needed.
    void assign(const QString &path, const QString &name, bool userVisible = true);
    void unassign(const QString &path, const QString &name);
    /// The names of the tags of the remote file at @p path that the client may see, sorted.
    [[nodiscard]] QStringList tags(const QString &path, bool userVisible = true) const;
    [[nodiscard]] QString tagId(const QString &name) const;

    /// Writes the current tags and ETags into the remote tree; call after changing the tree.
    void refresh();

    QNetworkReply *handle(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData, QObject *parent);

    /// The client acts as an admin, who sees hidden tags.
    bool admin = false;
    /// Tag creation by the client is refused with 403.
    bool creationForbidden = false;
    /// HTTP status to answer relation changes with instead of serving them; 0 serves them.
    int failRelationsWith = 0;
    /// Paths of folders listed with PROPFIND, for checking which folders the client lists.
    QStringList listedPaths;
    int relationRequests = 0;

private:
    struct Tag {
        QString id;
        QString name;
        bool userVisible = true;
        bool canAssign = true;
    };

    [[nodiscard]] qint64 fileIdOf(const QString &path) const;
    [[nodiscard]] const Tag *tagByName(const QString &name, bool userVisible) const;
    [[nodiscard]] bool canSee(const Tag &tag) const;
    void changed(qint64 fileId, bool hidden);
    void writeProperties(FileInfo &node);
    QNetworkReply *
    relations(QNetworkAccessManager::Operation op, const QNetworkRequest &request, const QStringList &parts, QIODevice *outgoingData, QObject *parent);
    QNetworkReply *catalog(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QObject *parent);

    FileInfo &_remoteRoot;
    QList<Tag> _tags;
    QHash<qint64, QSet<QString>> _assignments;
    QHash<qint64, QByteArray> _etags;
    QHash<qint64, QByteArray> _hiddenEtags;
    int _nextTagId = 1;
    int _nextEtag = 1;
};
