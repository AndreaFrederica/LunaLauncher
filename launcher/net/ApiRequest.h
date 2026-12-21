// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QByteArray>
#include <QUrl>
#include <utility>
#include <memory>

#include "net/ApiHeaderProxy.h"
#include "net/Request.h"
#include "modplatform/ModApiMirror.h"

namespace Net {

namespace ApiRequest {
#if defined(LAUNCHER_APPLICATION)
inline Request::Ptr makeCached(const QUrl& url, MetaEntryPtr entry, Request::Options options = Request::Option::NoOptions)
{
    auto request = Request::makeCached(url, std::move(entry), options | Request::Option::AddAPIHeaders);
    ModApiMirror::configureFallback(request.get());
    return request;
}
#endif

inline std::pair<Request::Ptr, QByteArray*> makeByteArray(const QUrl& url, Request::Options options = Request::Option::NoOptions)
{
    auto result = Request::makeByteArray(url, options | Request::Option::AddAPIHeaders);
    ModApiMirror::configureFallback(result.first.get());
    return result;
}

inline std::pair<Request::Ptr, QByteArray*> makeByteArray(const QUrl& url,
                                                           QByteArray postData,
                                                           Request::Options options = Request::Option::NoOptions)
{
    auto result = Request::makeByteArray(url, std::move(postData), options | Request::Option::AddAPIHeaders);
    ModApiMirror::configureFallback(result.first.get());
    return result;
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
