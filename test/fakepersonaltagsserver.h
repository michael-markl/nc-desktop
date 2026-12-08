/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QNetworkAccessManager>
#include <QStringList>

#include <optional>

class QIODevice;
class QNetworkReply;
class QNetworkRequest;

/**
 * @brief In-memory stand-in for the personal tags server app's OCS API.
 *
 * Serves the change feed, the batch lookup and tag changes like the app does. Pass handle() to
 * FakeFolder::setServerOverride(); it answers nullptr for every other request.
 */
class FakePersonalTagsServer
{
public:
    /// Sets the tags of a file and records a change, like a change in the web interface.
    void setTags(qint64 fileId, const QStringList &tags);
    [[nodiscard]] QStringList tags(qint64 fileId) const;

    /// Answers requests for files outside @p fileIds with 404, like files the user cannot access.
    void setAccessibleFiles(const QList<qint64> &fileIds);

    /// Drops the change records of untagged files up to @p revision; a feed request from before it then gets 410.
    void purgeUpTo(qint64 revision);

    [[nodiscard]] qint64 revision() const
    {
        return _revision;
    }

    QNetworkReply *handle(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QIODevice *outgoingData, QObject *parent);

    int changesRequests = 0;
    int lookupRequests = 0;
    QList<QJsonObject> patchBodies;

    /// HTTP status to answer the respective requests with instead of serving them; 0 serves them.
    int failChangesWith = 0;
    int failLookupWith = 0;
    int failPatchWith = 0;

private:
    QNetworkReply *changes(QNetworkAccessManager::Operation op, const QNetworkRequest &request, QObject *parent);
    QNetworkReply *lookup(QNetworkAccessManager::Operation op, const QNetworkRequest &request, const QJsonObject &body, QObject *parent);
    QNetworkReply *patch(QNetworkAccessManager::Operation op, const QNetworkRequest &request, qint64 fileId, const QJsonObject &body, QObject *parent);
    [[nodiscard]] bool isAccessible(qint64 fileId) const;
    void recordChange(qint64 fileId);

    QHash<qint64, QStringList> _tags;
    QHash<qint64, qint64> _changeRevisions;
    std::optional<QList<qint64>> _accessibleFiles;
    qint64 _revision = 0;
    qint64 _purgedRevision = 0;
};
