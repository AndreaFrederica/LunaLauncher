#include "XboxUserStep.h"

#include <QJsonDocument>
#include <QNetworkRequest>

#include "Application.h"
#include "minecraft/auth/Parsers.h"
#include "net/RawHeaderProxy.h"

XboxUserStep::XboxUserStep(AccountData* data) : AuthStep(data) {}

QString XboxUserStep::describe()
{
    return tr("Logging in as an Xbox user.");
}

void XboxUserStep::perform()
{
    QString xbox_auth_template = R"XXX(
{
    "Properties": {
        "AuthMethod": "RPS",
        "SiteName": "user.auth.xboxlive.com",
        "RpsTicket": "d=%1"
    },
    "RelyingParty": "http://auth.xboxlive.com",
    "TokenType": "JWT"
}
)XXX";
    auto xbox_auth_data = xbox_auth_template.arg(m_data->msaToken.token);

    QUrl url("https://user.auth.xboxlive.com/user/authenticate");
    auto headers = QList<Net::HeaderPair>{
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        // set contract-version header (prevent err 400 bad-request?)
        // https://learn.microsoft.com/en-us/gaming/gdk/_content/gc/reference/live/rest/additional/httpstandardheaders
        { "x-xbl-contract-version", "1" }
    };
    auto [request, response] = Net::Request::makeByteArray(url, xbox_auth_data.toUtf8());
    m_request = request;
    m_request->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(headers));
    m_request->enableAutoRetry(true);

    m_task.reset(new NetJob("XboxUserStep", APPLICATION->network()));
    m_task->setAskRetry(false);
    m_task->addNetAction(m_request);

    connect(m_task.get(), &Task::finished, this, [this, response] { onRequestDone(response); });

    m_task->start();
    qDebug() << "First layer of Xbox auth ... commencing.";
}

void XboxUserStep::onRequestDone(QByteArray* response)
{
    m_networkError = AuthNetworkError::classify(m_request->error(), m_request->replyStatusCode(), AuthNetworkError::Endpoint::Xbox);
    if (m_networkError.kind != AuthNetworkError::Kind::None) {
        qWarning() << "Reply error:" << m_request->error();
        const bool denied = m_networkError.httpStatus == 403 ||
                            (m_networkError.httpStatus <= 0 && m_networkError.error == QNetworkReply::ContentAccessDenied);
        if (denied && QJsonDocument::fromJson(*response).object().contains("XErr"))
            m_networkError.kind = AuthNetworkError::Kind::Application;
        emit finished(m_networkError.offline() ? AccountTaskState::STATE_OFFLINE : AccountTaskState::STATE_FAILED_SOFT,
                      tr("Xbox user authentication failed: %1").arg(m_request->errorString()));
        return;
    }

    Token temp;
    if (!Parsers::parseXTokenResponse(*response, temp, "UToken")) {
        qWarning() << "Could not parse user authentication response...";
        emit finished(AccountTaskState::STATE_FAILED_SOFT, tr("Xbox user authentication response could not be understood."));
        return;
    }
    m_data->userToken = temp;
    emit finished(AccountTaskState::STATE_WORKING, tr("Got Xbox user token"));
}
