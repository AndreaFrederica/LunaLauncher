// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *  Copyright (C) 2022 Sefa Eyeoglu <contact@scrumplex.net>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * This file incorporates work covered by the following copyright and
 * permission notice:
 *
 *      Copyright 2013-2021 MultiMC Contributors
 *
 *      Licensed under the Apache License, Version 2.0 (the "License");
 *      you may not use this file except in compliance with the License.
 *      You may obtain a copy of the License at
 *
 *          http://www.apache.org/licenses/LICENSE-2.0
 *
 *      Unless required by applicable law or agreed to in writing, software
 *      distributed under the License is distributed on an "AS IS" BASIS,
 *      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *      See the License for the specific language governing permissions and
 *      limitations under the License.
 */

#pragma once

#include "Result.h"
#include <utility>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <memory>

#include "Exception.h"

namespace Json {
class JsonException : public ::Exception {
   public:
    JsonException(const QString& message) : Exception(message) {}
};

/// @throw FileSystemException
void write(const QJsonDocument& doc, const QString& filename);
/// @throw FileSystemException
void write(const QJsonObject& object, const QString& filename);
/// @throw FileSystemException
void write(const QJsonArray& array, const QString& filename);

QByteArray toText(const QJsonObject& obj);
QByteArray toText(const QJsonArray& array);

/// @throw JsonException
QJsonDocument requireDocument(const QByteArray& data, const QString& what = "Document");
/// @throw JsonException
QJsonDocument requireDocument(const QString& filename, const QString& what = "Document");
/// @throw JsonException
QJsonObject requireObject(const QJsonDocument& doc, const QString& what = "Document");
Result<QJsonObject> requireObject(const QByteArray& data, const QString& what = "Document");
Result<QJsonArray> requireArray(const QByteArray& data, const QString& what = "Document");
/// @throw JsonException
QJsonArray requireArray(const QJsonDocument& doc, const QString& what = "Document");

/////////////////// WRITING ////////////////////

void writeString(QJsonObject& to, const QString& key, const QString& value);
void writeStringList(QJsonObject& to, const QString& key, const QStringList& values);

template <typename T>
QJsonValue toJson(const T& t)
{
    return QJsonValue(t);
}
template <>
QJsonValue toJson<QUrl>(const QUrl& url);
template <>
QJsonValue toJson<QByteArray>(const QByteArray& data);
template <>
QJsonValue toJson<QDateTime>(const QDateTime& datetime);
template <>
QJsonValue toJson<QDir>(const QDir& dir);
template <>
QJsonValue toJson<QUuid>(const QUuid& uuid);
template <>
QJsonValue toJson<QVariant>(const QVariant& variant);

template <typename T>
QJsonArray toJsonArray(const QList<T>& container)
{
    QJsonArray array;
    for (const T& item : container) {
        array.append(toJson<T>(item));
    }
    return array;
}

////////////////// READING ////////////////////

// Attempt to parse JSON up until garbage is encountered
QJsonDocument parseUntilGarbage(const QByteArray& json, QJsonParseError* error = nullptr, QString* garbage = nullptr);

template <typename T>
Result<T> requireIsType(const QJsonValue& value, const QString& what = "Value");

template <>
Result<double> requireIsType<double>(const QJsonValue& value, const QString& what);
template <>
Result<bool> requireIsType<bool>(const QJsonValue& value, const QString& what);
template <>
Result<int> requireIsType<int>(const QJsonValue& value, const QString& what);
template <>
Result<QJsonObject> requireIsType<QJsonObject>(const QJsonValue& value, const QString& what);
template <>
Result<QJsonArray> requireIsType<QJsonArray>(const QJsonValue& value, const QString& what);
template <>
Result<QJsonValue> requireIsType<QJsonValue>(const QJsonValue& value, const QString& what);
template <>
Result<QByteArray> requireIsType<QByteArray>(const QJsonValue& value, const QString& what);
template <>
Result<QDateTime> requireIsType<QDateTime>(const QJsonValue& value, const QString& what);
template <>
Result<QVariant> requireIsType<QVariant>(const QJsonValue& value, const QString& what);
template <>
Result<QString> requireIsType<QString>(const QJsonValue& value, const QString& what);
template <>
Result<QUuid> requireIsType<QUuid>(const QJsonValue& value, const QString& what);
template <>
Result<QDir> requireIsType<QDir>(const QJsonValue& value, const QString& what);
template <>
Result<QUrl> requireIsType<QUrl>(const QJsonValue& value, const QString& what);

// the following functions are higher level functions, that make use of the above functions for
// type conversion

template <typename T>
Result<T> requireIsType(const QJsonObject& parent, const QString& key, const QString& what = "__placeholder__")
{
    const QString localWhat = QString(what).replace("__placeholder__", '\'' + key + '\'');
    if (!parent.contains(key)) {
        return std::unexpected(localWhat + " is missing from its parent object");
    }
    return requireIsType<T>(parent.value(key), localWhat);
}

template <typename T>
Result<QList<T>> requireIsArrayOf(const QJsonArray& array, const QString& what)
{
    QList<T> out;
    out.reserve(array.size());
    for (qsizetype i = 0; i < array.size(); ++i) {
        const auto element = what + '[' + QString::number(i) + ']';
        auto item = requireIsType<T>(array.at(i), element);
        if (!item)
            return std::unexpected{ item.error() };
        out.append(std::move(*item));
    }
    return out;
}

template <typename T>
Result<QList<T>> requireIsArrayOf(const QJsonDocument& doc)
{
    if (!doc.isArray())
        return std::unexpected{ QStringLiteral("Document is not an array") };
    return requireIsArrayOf<T>(doc.array(), QStringLiteral("Document"));
}

template <typename T>
Result<QList<T>> requireIsArrayOf(const QJsonObject& parent, const QString& key, const QString& what = "__placeholder__")
{
    const auto field = what == "__placeholder__" ? key : what + '.' + key;
    const auto array = requireIsType<QJsonArray>(parent, key, field);
    if (!array)
        return std::unexpected{ array.error() };
    return requireIsArrayOf<T>(*array, field);
}

// this macro part could be replaced by variadic functions that just pass on their arguments, but that wouldn't work well with IDE helpers
#define JSON_HELPERFUNCTIONS(NAME, TYPE)                                                                              \
    inline TYPE require##NAME(const QJsonValue& value, const QString& what = "Value")                                 \
    {                                                                                                                 \
        auto result = requireIsType<TYPE>(value, what); \
        if (!result) throw JsonException(result.error()); \
        return std::move(*result); \
    }                                                                                                                 \
    inline TYPE require##NAME(const QJsonObject& parent, const QString& key, const QString& what = "__placeholder__") \
    {                                                                                                                 \
        auto result = requireIsType<TYPE>(parent, key, what); \
        if (!result) throw JsonException(result.error()); \
        return std::move(*result); \
    }

JSON_HELPERFUNCTIONS(Array, QJsonArray)
JSON_HELPERFUNCTIONS(Object, QJsonObject)
JSON_HELPERFUNCTIONS(String, QString)
JSON_HELPERFUNCTIONS(Integer, int)

#undef JSON_HELPERFUNCTIONS

#define JSON_HELPERFUNCTIONS(NAME, TYPE)                                                                                      \
    inline Result<TYPE> require##NAME(const QJsonValue& value, const QString& what = "Value")                                 \
    {                                                                                                                         \
        return requireIsType<TYPE>(value, what);                                                                              \
    }                                                                                                                         \
    inline Result<TYPE> require##NAME(const QJsonObject& parent, const QString& key, const QString& what = "__placeholder__") \
    {                                                                                                                         \
        return requireIsType<TYPE>(parent, key, what);                                                                        \
    }

JSON_HELPERFUNCTIONS(Boolean, bool)
JSON_HELPERFUNCTIONS(Url, QUrl)
JSON_HELPERFUNCTIONS(JsonValue, QJsonValue)
JSON_HELPERFUNCTIONS(Double, double)
JSON_HELPERFUNCTIONS(DateTime, QDateTime)
JSON_HELPERFUNCTIONS(ByteArray, QByteArray)
JSON_HELPERFUNCTIONS(Dir, QDir)
JSON_HELPERFUNCTIONS(Uuid, QUuid)
JSON_HELPERFUNCTIONS(Variant, QVariant)

#undef JSON_HELPERFUNCTIONS

// helper functions for settings
QStringList toStringList(const QString& jsonString);
QString fromStringList(const QStringList& list);

QVariantMap toMap(const QString& jsonString);
QString fromMap(const QVariantMap& map);

}  // namespace Json
using JSONValidationError = Json::JsonException;
