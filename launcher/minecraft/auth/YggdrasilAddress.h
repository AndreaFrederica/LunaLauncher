// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include "Application.h"
#include "minecraft/auth/AuthStep.h"

namespace YggdrasilAddress {
inline QUrl parse(QString value)
{
    value = value.trimmed();
    if (value.isEmpty() || value.startsWith('/') || value.contains('\\'))
        return {};
    if (!value.contains("://"))
        value.prepend("https://");
    QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment() ||
        (url.scheme() != "https" && url.scheme() != "http"))
        return {};
    return url;
}
inline bool normalize(QString& auth, QString& session)
{
    const auto root = parse(auth);
    const auto second = session.trimmed().isEmpty() ? root : parse(session);
    if (root.isEmpty() || second.isEmpty())
        return false;
    auth = root.toString();
    session = second.toString();
    return true;
}
inline QUrl endpoint(QString base, QString path)
{
    while (base.endsWith('/'))
        base.chop(1);
    if (!path.startsWith('/'))
        path.prepend('/');
    for (const QString prefix : { QStringLiteral("/authserver"), QStringLiteral("/sessionserver") }) {
        if (base.endsWith(prefix) && path.startsWith(prefix + '/'))
            path.remove(0, prefix.size());
    }
    return QUrl(base + path);
}

class Discover final : public AuthStep {
   public:
    explicit Discover(AccountData* data) : AuthStep(data) {}
    QString describe() override { return tr("Discovering Yggdrasil API address"); }
    void perform() override
    {
        const auto config = m_data->yggdrasilConfig;
        auth = parse(config.authServerUrl);
        if (auth.isEmpty())
            return fail(tr("Invalid Yggdrasil address"));
        session = config.sessionServerUrl.trimmed().isEmpty() ? auth : parse(config.sessionServerUrl);
        if (session.isEmpty())
            return fail(tr("Invalid Yggdrasil session address"));
        shared = auth.adjusted(QUrl::StripTrailingSlash) == session.adjusted(QUrl::StripTrailingSlash);
        QTimer::singleShot(30000, this, [this] {
            if (!done)
                fail(tr("Yggdrasil address discovery timed out"));
        });
        request(auth);
    }
    void abort() override
    {
        if (done)
            return;
        done = true;
        if (reply) {
            disconnect(reply.data(), nullptr, this, nullptr);
            reply->abort();
            reply.clear();
        }
    }

   private:
    void fail(const QString& message)
    {
        if (done)
            return;
        done = true;
        if (reply) {
            disconnect(reply.data(), nullptr, this, nullptr);
            reply->abort();
            reply.clear();
        }
        emit finished(AccountTaskState::STATE_FAILED_SOFT, message);
    }
    void request(const QUrl& url)
    {
        if (++requests > 10)
            return fail(tr("Too many redirects while discovering Yggdrasil API"));
        QNetworkRequest req(url);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        req.setTransferTimeout(15000);
        reply = APPLICATION->network()->get(req);
        connect(reply.data(), &QNetworkReply::finished, reply.data(), &QObject::deleteLater);
        connect(reply.data(), &QNetworkReply::readyRead, this, [this] {
            if (reply) reply->readAll(); // ALI needs only response headers.
        });
        connect(reply.data(), &QNetworkReply::finished, this, [this, url] {
            if (done || !reply)
                return;
            auto* response = reply.data();
            const int status = response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
            if (status == 0) return fail(tr("Could not reach the Yggdrasil address."));
            const auto hint = response->rawHeader("X-Authlib-Injector-API-Location").trimmed();
            auto root = parse(url.toString());
            if (redirect || !hint.isEmpty()) {
                const auto reference = redirect ? response->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl()
                                                : QUrl::fromEncoded(hint, QUrl::StrictMode);
                if (!reference.isValid() || reference.isEmpty())
                    return fail(tr("Missing or invalid Yggdrasil discovery destination"));
                const auto destination = url.resolved(reference);
                root = parse(destination.toString());
                if (root.isEmpty() || (url.scheme() == "https" && root.scheme() != "https"))
                    return fail(tr("Yggdrasil discovery returned an unsafe API address"));
                if (redirect) {
                    reply.clear();
                    request(destination);
                    return;
                }
                // ALI identifies the API root directly, even when the entire site advertises it.
            } else if (status >= 400 && status != 404 && status != 405) {
                return fail(tr("Yggdrasil discovery returned HTTP %1").arg(status));
            }
            if (index == 0)
                auth = root;
            else
                session = root;
            reply.clear();
            if (index == 0 && !shared) {
                index = 1;
                requests = 0;
                request(session);
                return;
            }
            done = true;
            auto& config = m_data->yggdrasilConfig;
            config.authServerUrl = auth.adjusted(QUrl::StripTrailingSlash).toString();
            config.sessionServerUrl = shared ? config.authServerUrl : session.adjusted(QUrl::StripTrailingSlash).toString();
            emit finished(AccountTaskState::STATE_WORKING, tr("Yggdrasil API addresses resolved"));
        });
    }
    QUrl auth, session;
    QPointer<QNetworkReply> reply;
    int index = 0, requests = 0;
    bool done = false, shared = false;
};
}  // namespace YggdrasilAddress
