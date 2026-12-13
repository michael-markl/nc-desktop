/*
 * SPDX-FileCopyrightText: 2026 Nextcloud GmbH and Nextcloud contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "systemtagssync.h"

#include "account.h"
#include "capabilities.h"
#include "networkjobs.h"

using namespace Qt::StringLiterals;

namespace OCC::SystemTagsSync
{

bool isAvailable(const AccountPtr &account)
{
    return account && account->capabilities().systemTagsSyncApiVersion() == supportedApiVersion && account->capabilities().systemTagsSyncReady();
}

bool hiddenTagsAvailable(const AccountPtr &account)
{
    return isAvailable(account) && account->capabilities().systemTagsSyncHiddenTags();
}

void probeEtags(const AccountPtr &account,
                const QString &remotePath,
                QObject *parent,
                const std::function<void(const std::optional<QByteArray> &etag, const std::optional<QByteArray> &hiddenEtag)> &callback)
{
    auto job = new PropfindJob(account, remotePath, parent);
    auto properties = QList<QByteArray>{QByteArray(namespaceUri) + ":systemtags-etag"};
    if (hiddenTagsAvailable(account)) {
        properties.append(QByteArray(namespaceUri) + ":hidden-systemtags-etag");
    }
    job->setProperties(properties);
    QObject::connect(job, &PropfindJob::result, parent, [callback](const QVariantMap &values) {
        const auto valueOf = [&values](const QString &name) {
            return values.contains(name) ? std::optional<QByteArray>(values.value(name).toString().toUtf8()) : std::nullopt;
        };
        callback(valueOf(u"systemtags-etag"_s), valueOf(u"hidden-systemtags-etag"_s));
    });
    QObject::connect(job, &PropfindJob::finishedWithError, parent, [callback](QNetworkReply *) {
        callback(std::nullopt, std::nullopt);
    });
    job->start();
}

}
