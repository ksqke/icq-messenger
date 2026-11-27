#pragma once

#include <QJsonObject>
#include <QString>

#include "icq/errors.h"

namespace icq::server {

struct ServiceResult {
    bool ok = false;
    ErrorCode code = ErrorCode::Internal;
    QString message;
    QJsonObject payload;

    static ServiceResult success(QJsonObject payload = {})
    {
        ServiceResult result;
        result.ok = true;
        result.payload = std::move(payload);
        return result;
    }

    static ServiceResult failure(ErrorCode code, const QString& message)
    {
        ServiceResult result;
        result.ok = false;
        result.code = code;
        result.message = message;
        return result;
    }
};

} // namespace icq::server
