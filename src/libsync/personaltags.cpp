/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "personaltags.h"

#include "account.h"
#include "capabilities.h"
#include "networkjobs.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>

using namespace Qt::StringLiterals;

namespace OCC::PersonalTags
{

bool isAvailable(const AccountPtr &account)
{
    return account && account->capabilities().personalTagsApiVersion() == supportedApiVersion;
}

QString apiPath(const QString &endpoint)
{
    return u"ocs/v2.php/apps/personal_tags/api/v1/"_s + endpoint;
}

QString pushMessage(const AccountPtr &account)
{
    const auto message = account ? account->capabilities().personalTagsPushMessage() : QString{};
    return message.isEmpty() ? u"personal_tags_changed"_s : message;
}

JsonApiJob *probeChanges(const AccountPtr &account, qint64 since, QObject *parent, const std::function<void(bool changed)> &callback)
{
    constexpr auto httpGone = 410;
    auto job = new JsonApiJob(account, apiPath(u"changes"_s), parent);
    auto query = QUrlQuery{};
    query.addQueryItem(u"since"_s, QString::number(since));
    query.addQueryItem(u"limit"_s, u"1"_s);
    job->addQueryParams(query);
    QObject::connect(job, &JsonApiJob::jsonReceived, parent, [callback](const QJsonDocument &json, int statusCode) {
        if (statusCode == httpGone) {
            callback(true);
            return;
        }
        const auto changes = json.object().value("ocs"_L1).toObject().value("data"_L1).toObject().value("changes"_L1).toArray();
        callback(!changes.isEmpty());
    });
    job->start();
    return job;
}

}
