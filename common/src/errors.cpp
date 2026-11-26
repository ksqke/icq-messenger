#include "icq/errors.h"

#include <QString>

namespace icq {

namespace {

struct ErrorEntry {
    ErrorCode code;
    const char* text;
};

constexpr ErrorEntry kErrors[] = {
    {ErrorCode::BadRequest, "BAD_REQUEST"},
    {ErrorCode::UnsupportedVersion, "UNSUPPORTED_VERSION"},
    {ErrorCode::MethodNotFound, "METHOD_NOT_FOUND"},
    {ErrorCode::AuthRequired, "AUTH_REQUIRED"},
    {ErrorCode::AuthFailed, "AUTH_FAILED"},
    {ErrorCode::AlreadyAuthenticated, "ALREADY_AUTHENTICATED"},
    {ErrorCode::RateLimited, "RATE_LIMITED"},
    {ErrorCode::ValidationFailed, "VALIDATION_FAILED"},
    {ErrorCode::UserNotFound, "USER_NOT_FOUND"},
    {ErrorCode::ContactNotFound, "CONTACT_NOT_FOUND"},
    {ErrorCode::ContactExists, "CONTACT_EXISTS"},
    {ErrorCode::CannotAddSelf, "CANNOT_ADD_SELF"},
    {ErrorCode::Blocked, "BLOCKED"},
    {ErrorCode::Forbidden, "FORBIDDEN"},
    {ErrorCode::MessageTooLarge, "MESSAGE_TOO_LARGE"},
    {ErrorCode::FileTooLarge, "FILE_TOO_LARGE"},
    {ErrorCode::QuotaExceeded, "QUOTA_EXCEEDED"},
    {ErrorCode::StorageError, "STORAGE_ERROR"},
    {ErrorCode::TransferNotFound, "TRANSFER_NOT_FOUND"},
    {ErrorCode::TransferState, "TRANSFER_STATE"},
    {ErrorCode::TransferLimit, "TRANSFER_LIMIT"},
    {ErrorCode::ChecksumMismatch, "CHECKSUM_MISMATCH"},
    {ErrorCode::Internal, "INTERNAL"},
};

} // namespace

QString errorCodeToString(ErrorCode code)
{
    for (const auto& entry : kErrors) {
        if (entry.code == code) {
            return QString::fromLatin1(entry.text);
        }
    }
    return QStringLiteral("INTERNAL");
}

std::optional<ErrorCode> errorCodeFromString(const QString& value)
{
    for (const auto& entry : kErrors) {
        if (value == QLatin1String(entry.text)) {
            return entry.code;
        }
    }
    return std::nullopt;
}

} // namespace icq
