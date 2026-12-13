#include "Parsers.h"
#include "Json.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QUrl>
#include <utility>

namespace Parsers {

bool getDateTime(QJsonValue value, QDateTime& out)
{
    if (!value.isString()) {
        return false;
    }
    out = QDateTime::fromString(value.toString(), Qt::ISODate);
    return out.isValid();
}

bool getString(QJsonValue value, QString& out)
{
    if (!value.isString()) {
        return false;
    }
    out = value.toString();
    return true;
}

bool getNumber(QJsonValue value, double& out)
{
    if (!value.isDouble()) {
        return false;
    }
    out = value.toDouble();
    return true;
}

bool getNumber(QJsonValue value, int64_t& out)
{
    if (!value.isDouble()) {
        return false;
    }
    // Qt preserves JSON integers outside double's exact range. Conversion
    // returns the default (zero) for fractions and out-of-range numbers.
    const auto number = value.toInteger();
    if (number == 0 && value.toDouble() != 0.0)
        return false;
    out = number;
    return true;
}

/*
{
   "IssueInstant":"2020-12-07T19:52:08.4463796Z",
   "NotAfter":"2020-12-21T19:52:08.4463796Z",
   "Token":"token",
   "DisplayClaims":{
      "xui":[
         {
            "uhs":"userhash"
         }
      ]
   }
 }
*/
// TODO: handle error responses ...
/*
{
    "Identity":"0",
    "XErr":2148916238,
    "Message":"",
    "Redirect":"https://start.ui.xboxlive.com/AddChildToFamily"
}
// 2148916233 = missing Xbox account
// 2148916238 = child account not linked to a family
*/

bool parseXTokenResponse(const QByteArray& data, Token& destination, QString name)
{
    qDebug() << "Parsing" << name << ":";
    const auto root = Json::requireObject(data, "Xbox authentication");
    if (!root) {
        qWarning() << root.error();
        return false;
    }
    const auto& obj = *root;
    Token output = destination;
    if (!getDateTime(obj.value("IssueInstant"), output.issueInstant)) {
        qWarning() << "User IssueInstant is not a timestamp";
        return false;
    }
    if (!getDateTime(obj.value("NotAfter"), output.notAfter)) {
        qWarning() << "User NotAfter is not a timestamp";
        return false;
    }
    if (!getString(obj.value("Token"), output.token)) {
        qWarning() << "User Token is not a string";
        return false;
    }
    auto arrayVal = obj.value("DisplayClaims").toObject().value("xui");
    if (!arrayVal.isArray()) {
        qWarning() << "Missing xui claims array";
        return false;
    }
    bool foundUHS = false;
    for (auto item : arrayVal.toArray()) {
        if (!item.isObject()) {
            continue;
        }
        auto obj_ = item.toObject();
        if (obj_.contains("uhs")) {
            foundUHS = true;
        } else {
            continue;
        }
        // consume all 'display claims' ... whatever that means
        for (auto iter = obj_.begin(); iter != obj_.end(); iter++) {
            QString claim;
            if (!getString(obj_.value(iter.key()), claim)) {
                qWarning() << "display claim" << iter.key() << "is not a string...";
                return false;
            }
            output.extra[iter.key()] = claim;
        }

        break;
    }
    if (!foundUHS) {
        qWarning() << "Missing uhs";
        return false;
    }
    output.validity = Validity::Certain;
    qDebug() << name << "is valid.";
    destination = std::move(output);
    return true;
}

namespace {
Result<QString> textureUrl(const QJsonObject& texture, const QString& field)
{
    TRY_INTO(const auto& value, Json::requireIsType<QString>(texture, "url", field))
    QUrl url(value, QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || (url.scheme() != "http" && url.scheme() != "https"))
        return std::unexpected(QObject::tr("Invalid texture URL in %1.").arg(field));
    if (url.host() == "textures.minecraft.net")
        url.setScheme("https");
    return url.toString();
}
}  // namespace

bool parseMinecraftProfile(const QByteArray& data, MinecraftProfile& destination)
{
    qDebug() << "Parsing Minecraft profile...";

    const auto root = Json::requireObject(data, "Minecraft profile");
    if (!root) {
        qWarning() << root.error();
        return false;
    }
    const auto& obj = *root;
    MinecraftProfile output;
    if (!getString(obj.value("id"), output.id) || output.id.trimmed().isEmpty()) {
        qWarning() << "Invalid Minecraft profile ID";
        return false;
    }

    if (!getString(obj.value("name"), output.name) || output.name.trimmed().isEmpty()) {
        qWarning() << "Invalid Minecraft profile name";
        return false;
    }

    if ((obj.contains("skins") && !obj.value("skins").isArray()) || (obj.contains("capes") && !obj.value("capes").isArray()))
        return false;
    auto skinsArray = obj.value("skins").toArray();
    for (const auto& skin : skinsArray) {
        const auto skinObj = skin.toObject();
        QString state;
        if (!getString(skinObj.value("state"), state))
            return false;
        if (state != "ACTIVE")
            continue;
        auto& active = output.skin;
        const auto url = textureUrl(skinObj, "skins.url");
        if (!url || !getString(skinObj.value("id"), active.id) || !getString(skinObj.value("variant"), active.variant)) {
            qWarning() << "Malformed active Minecraft skin";
            return false;
        }
        active.url = *url;
        break;
    }
    auto capesArray = obj.value("capes").toArray();

    QString currentCape;
    for (auto cape : capesArray) {
        auto capeObj = cape.toObject();
        Cape capeOut;
        if (!getString(capeObj.value("id"), capeOut.id)) {
            continue;
        }
        QString state;
        if (!getString(capeObj.value("state"), state)) {
            continue;
        }
        const auto url = textureUrl(capeObj, "capes.url");
        if (!url)
            continue;
        capeOut.url = *url;
        if (!getString(capeObj.value("alias"), capeOut.alias)) {
            continue;
        }

        if (state == "ACTIVE")
            currentCape = capeOut.id;
        output.capes[capeOut.id] = capeOut;
    }
    output.currentCape = currentCape;
    output.validity = Validity::Certain;
    destination = std::move(output);
    return true;
}

namespace {
// these skin URLs are for the MHF_Steve and MHF_Alex accounts (made by a Mojang employee)
// they are needed because the session server doesn't return skin urls for default skins
static const QString SKIN_URL_STEVE =
    "https://textures.minecraft.net/texture/1a4af718455d4aab528e7a61f86fa25e6a369d1768dcb13f7df319a713eb810b";
static const QString SKIN_URL_ALEX =
    "https://textures.minecraft.net/texture/83cee5ca6afcdb171285aa00e8049c297b2dbeba0efb8ff970a5677a1b644032";

bool isDefaultModelSteve(QString uuid)
{
    // need to calculate *Java* hashCode of UUID
    // if number is even, skin/model is steve, otherwise it is alex

    // just in case dashes are in the id
    uuid.remove('-');

    if (uuid.size() != 32) {
        return true;
    }

    // qulonglong is guaranteed to be 64 bits
    // we need to use unsigned numbers to guarantee truncation below
    qulonglong most = uuid.left(16).toULongLong(nullptr, 16);
    qulonglong least = uuid.right(16).toULongLong(nullptr, 16);
    qulonglong xored = most ^ least;
    return ((static_cast<quint32>(xored >> 32)) ^ static_cast<quint32>(xored)) % 2 == 0;
}
}  // namespace

/**
Uses session server for skin/cape lookup instead of profile,
because locked Mojang accounts cannot access profile endpoint
(https://api.minecraftservices.com/minecraft/profile/)

ref: https://wiki.vg/Mojang_API#UUID_to_Profile_and_Skin.2FCape

{
    "id": "<profile identifier>",
    "name": "<player name>",
    "properties": [
        {
            "name": "textures",
            "value": "<base64 string>"
        }
    ]
}

decoded base64 "value":
{
    "timestamp": <java time in ms>,
    "profileId": "<profile uuid>",
    "profileName": "<player name>",
    "textures": {
        "SKIN": {
            "url": "<player skin URL>"
        },
        "CAPE": {
            "url": "<player cape URL>"
        }
    }
}
*/

Result<> parseMinecraftProfileMojang(const QByteArray& data, MinecraftProfile& output)
{
    TRY_INTO(const auto& root, Json::requireObject(data, "Mojang profile"))
    MinecraftProfile profile;
    TRY_INTO(profile.id, Json::requireIsType<QString>(root, "id"))
    TRY_INTO(profile.name, Json::requireIsType<QString>(root, "name"))
    if (profile.id.trimmed().isEmpty() || profile.name.trimmed().isEmpty())
        return std::unexpected(QObject::tr("Missing Minecraft profile ID or name."));

    TRY_INTO(const auto& properties, Json::requireIsType<QJsonArray>(root, "properties"))
    for (const auto& property : properties) {
        const auto item = property.toObject();
        TRY_INTO(const auto& name, Json::requireIsType<QString>(item, "name"))
        if (name != "textures")
            continue;
        TRY_INTO(const auto& encoded, Json::requireIsType<QString>(item, "value", "textures.value"))
        const auto payload = QByteArray::fromBase64(encoded.toUtf8(), QByteArray::AbortOnBase64DecodingErrors);
        if (payload.isEmpty())
            return std::unexpected(QObject::tr("Empty or invalid Base64 texture payload."));
        TRY_INTO(const auto& session, Json::requireObject(payload, "Mojang texture payload"))
        TRY_INTO(const auto& textures, Json::requireIsType<QJsonObject>(session, "textures"))

        // A valid textures map without SKIN means the default model, not corrupt data.
        profile.skin.id = "00000000-0000-0000-0000-000000000000";
        if (textures.contains("SKIN")) {
            TRY_INTO(const auto& skin, Json::requireIsType<QJsonObject>(textures, "SKIN"))
            TRY_INTO(profile.skin.url, textureUrl(skin, "SKIN.url"))
            profile.skin.variant = "CLASSIC";
            if (skin.contains("metadata")) {
                TRY_INTO(const auto& metadata, Json::requireIsType<QJsonObject>(skin, "metadata"))
                if (metadata.contains("model")) {
                    TRY_INTO(profile.skin.variant, Json::requireIsType<QString>(metadata, "model"))
                }
            }
        } else {
            const bool steve = isDefaultModelSteve(profile.id);
            profile.skin.variant = steve ? "CLASSIC" : "SLIM";
            profile.skin.url = steve ? SKIN_URL_STEVE : SKIN_URL_ALEX;
        }
        if (textures.contains("CAPE")) {
            TRY_INTO(const auto& cape, Json::requireIsType<QJsonObject>(textures, "CAPE"))
            Cape selected;
            TRY_INTO(selected.url, textureUrl(cape, "CAPE.url"))
            selected.alias = "cape";
            profile.currentCape = selected.alias;
            profile.capes.insert(profile.currentCape, selected);
        }
        break;
    }
    // No textures property is a valid profile with nothing to download.
    profile.validity = Validity::Certain;
    output = std::move(profile);
    return {};
}

bool parseMinecraftEntitlements(const QByteArray& data, MinecraftEntitlement& output)
{
    qDebug() << "Parsing Minecraft entitlements...";

    const auto root = Json::requireObject(data, "Minecraft entitlements");
    if (!root) {
        qWarning() << root.error();
        return false;
    }
    const auto& obj = *root;
    if (!obj.value("items").isArray())
        return false;
    output.canPlayMinecraft = false;
    output.ownsMinecraft = false;

    auto itemsArray = obj.value("items").toArray();
    for (auto item : itemsArray) {
        auto itemObj = item.toObject();
        QString name;
        if (!getString(itemObj.value("name"), name)) {
            continue;
        }
        if (name == "game_minecraft") {
            output.canPlayMinecraft = true;
        }
        if (name == "product_minecraft") {
            output.ownsMinecraft = true;
        }
    }
    output.validity = Validity::Certain;
    return true;
}

bool parseMojangResponse(const QByteArray& data, Token& destination)
{
    qDebug() << "Parsing Mojang response...";
    const auto root = Json::requireObject(data, "Minecraft login");
    if (!root) {
        qWarning() << root.error();
        return false;
    }
    const auto& obj = *root;
    Token output = destination;
    int64_t expires_in = 0;
    if (!getNumber(obj.value("expires_in"), expires_in)) {
        qWarning() << "expires_in is not a valid number";
        return false;
    }
    auto currentTime = QDateTime::currentDateTimeUtc();
    output.issueInstant = currentTime;
    output.notAfter = currentTime.addSecs(expires_in);

    QString username;
    if (!getString(obj.value("username"), username)) {
        qWarning() << "username is not valid";
        return false;
    }

    // TODO: it's a JWT... validate it?
    if (!getString(obj.value("access_token"), output.token)) {
        qWarning() << "access_token is not valid";
        return false;
    }
    output.validity = Validity::Certain;
    qDebug() << "Mojang response is valid.";
    destination = std::move(output);
    return true;
}

}  // namespace Parsers
