#pragma once

#include <QString>

#include <optional>

namespace icq {

enum class ErrorCode {
    BadRequest,
    UnsupportedVersion,
    MethodNotFound,
    AuthRequired,
    AuthFailed,
    AlreadyAuthenticated,
    RateLimited,
    ValidationFailed,
    UserNotFound,
    ContactNotFound,
    ContactExists,
    CannotAddSelf,
    Blocked,
    Forbidden,
    MessageTooLarge,
    FileTooLarge,
    QuotaExceeded,
    StorageError,
    TransferNotFound,
    TransferState,
    TransferLimit,
    ChecksumMismatch,
    Internal,
};

QString errorCodeToString(ErrorCode code);
std::optional<ErrorCode> errorCodeFromString(const QString& value);

} // namespace icq
