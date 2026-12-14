#include "LittleSkinMinecraftTokenStep.h"
#include "minecraft/auth/MinecraftUuid.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include "Application.h"
#include "net/RawHeaderProxy.h"
LittleSkinMinecraftTokenStep::LittleSkinMinecraftTokenStep(AccountData* data) : AuthStep(data) {}
QString LittleSkinMinecraftTokenStep::describe()
{
    return tr("Creating LittleSkin Minecraft token");
}
void LittleSkinMinecraftTokenStep::perform()
{
    const auto oauth = m_data->littleSkinOAuth.token;
    const auto profile = m_data->minecraftProfile.id;
    if (oauth.isEmpty() || profile.isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin OAuth session or selected profile is missing"));
        return;
    }
    auto pair = Net::Request::makeByteArray(QUrl("https://littleskin.cn/api/yggdrasil/authserver/oauth"),
                                            QJsonDocument(QJsonObject{ { "uuid", profile } }).toJson(QJsonDocument::Compact));
    m_request = pair.first;
    m_response = pair.second;
    m_request->addHeaderProxy(
        std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{ { "Content-Type", "application/json" },
                                                                      { "Accept", "application/json" },
                                                                      { "Authorization", QString("Bearer %1").arg(oauth).toUtf8() } }));
    m_task.reset(new NetJob("LittleSkinMinecraftToken", APPLICATION->network()));
    m_task->setAskRetry(false);
    m_task->addNetAction(m_request);
    connect(m_task.get(), &Task::finished, this, &LittleSkinMinecraftTokenStep::onDone);
    m_task->start();
}
void LittleSkinMinecraftTokenStep::abort()
{
    if (m_task) {
        disconnect(m_task.get(), nullptr, this, nullptr);
        m_task->abort();
    }
}
void LittleSkinMinecraftTokenStep::onDone()
{
    if (m_request->error() != QNetworkReply::NoError) {
        emit finished(
            AccountTaskState::STATE_FAILED_HARD,
            tr("LittleSkin Minecraft token request failed (HTTP %1): %2").arg(m_request->replyStatusCode()).arg(m_request->errorString()));
        return;
    }
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(*m_response, &error);
    auto obj = doc.object();
    const auto access = obj.value("accessToken").toString(), client = obj.value("clientToken").toString();
    const auto selected = obj.value("selectedProfile").toObject();
    if (error.error != QJsonParseError::NoError || !doc.isObject() || selected.value("name").toString().trimmed().isEmpty() ||
        access.isEmpty() || client.isEmpty() || selected.value("id").toString().isEmpty()) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin returned an invalid Minecraft token response"));
        return;
    }
    if (parseMinecraftUuid(selected.value("id").toString()) != parseMinecraftUuid(m_data->minecraftProfile.id)) {
        emit finished(AccountTaskState::STATE_FAILED_HARD, tr("LittleSkin returned a token for a different profile"));
        return;
    }
    m_data->yggdrasilToken.issueInstant = QDateTime::currentDateTimeUtc();
    m_data->yggdrasilToken.validity = Validity::Certain;
    m_data->yggdrasilToken.token = access;
    m_data->yggdrasilToken.extra["clientToken"] = client;
    m_data->yggdrasilToken.extra.remove("availableProfiles");
    m_data->yggdrasilConfig.tokenType = YggdrasilTokenType::Standard;
    emit finished(AccountTaskState::STATE_WORKING, tr("LittleSkin Minecraft token created"));
}
