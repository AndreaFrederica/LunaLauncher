// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QByteArray>
#include <QUrl>
#include <utility>
#include <memory>

#include "net/ApiHeaderProxy.h"
#include "net/Request.h"

namespace Net {

namespace ApiRequest {
inline Request::Ptr makeCached(const QUrl& url, MetaEntryPtr entry, Request::Options options = Request::Option::NoOptions)
{
    return Request::makeCached(url, std::move(entry), options | Request::Option::AddAPIHeaders);
}

inline std::pair<Request::Ptr, QByteArray*> makeByteArray(const QUrl& url, Request::Options options = Request::Option::NoOptions)
{
    return Request::makeByteArray(url, options | Request::Option::AddAPIHeaders);
}

inline std::pair<Request::Ptr, QByteArray*> makeByteArray(const QUrl& url,
                                                           QByteArray postData,
                                                           Request::Options options = Request::Option::NoOptions)
{
    return Request::makeByteArray(url, std::move(postData), options | Request::Option::AddAPIHeaders);
}

inline Request::Ptr makeFile(const QUrl& url,
                             const QString& path,
                             Request::Options options = Request::Option::NoOptions,
                             ModrinthDownloadMeta meta = {})
{
    options.setFlag(Request::Option::AddAPIHeaders, false);
    auto request = Request::makeFile(url, path, options);
    request->addHeaderProxy(std::make_unique<ApiHeaderProxy>(std::move(meta)));
    return request;
}
}  // namespace ApiRequest

}  // namespace Net
