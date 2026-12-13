// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QCoreApplication>

#include "net/NetUtils.h"

// Runtime-only diagnostic. Never persist reply bodies, URLs or credentials.
struct AuthNetworkError {
    enum class Kind { None, Network, Service, Application };
    enum class Endpoint { Standard, Xbox };

    Kind kind = Kind::None;
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
    int httpStatus = 0;

    bool offline() const { return kind == Kind::Network || kind == Kind::Service; }

    QString description() const
    {
        if (kind == Kind::Service) {
            if (httpStatus >= 400)
                return QCoreApplication::translate("AuthNetworkError", "The authentication service is currently unavailable (HTTP %1).")
                    .arg(httpStatus);
            return QCoreApplication::translate("AuthNetworkError", "The authentication service is currently unavailable.");
        }
        if (kind == Kind::Network) {
            if (error != QNetworkReply::NoError)
                return QCoreApplication::translate("AuthNetworkError", "A network error prevented authentication (Qt error %1).")
                    .arg(static_cast<int>(error));
            return QCoreApplication::translate("AuthNetworkError", "A network error prevented authentication.");
        }
        return QCoreApplication::translate("AuthNetworkError", "The authentication service could not be reached.");
    }

    static AuthNetworkError classify(QNetworkReply::NetworkError error, int status, Endpoint endpoint = Endpoint::Standard)
    {
        // An explicit HTTP response takes precedence over Qt's coarser mapping.
        // Xbox sometimes refuses the client's IP. Never extend that exception
        // to ownership/profile checks or third-party credential rejection.
        if (status >= 500 && status < 600)
            return { Kind::Service, error, status };
        if (status >= 400 && status < 500)
            return { status == 403 && endpoint == Endpoint::Xbox ? Kind::Service : Kind::Application, error, status };
        switch (error) {
            case QNetworkReply::NoError:
                return {};
            case QNetworkReply::InternalServerError:
            case QNetworkReply::OperationNotImplementedError:
            case QNetworkReply::ServiceUnavailableError:
            case QNetworkReply::UnknownServerError:
                return { Kind::Service, error, status };
            case QNetworkReply::ContentAccessDenied:
                if (endpoint == Endpoint::Xbox && status <= 0)
                    return { Kind::Service, error, status };
                break;
            case QNetworkReply::OperationCanceledError:
                return { Kind::Application, error, status };
            default:
                break;
        }
        return { Net::isApplicationError(error) ? Kind::Application : Kind::Network, error, status };
    }
};
