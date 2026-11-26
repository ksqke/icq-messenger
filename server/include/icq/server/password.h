#pragma once

#include <QString>

#include <optional>

namespace icq::server {

struct PasswordHash {
    QString hashBase64;
    QString saltBase64;
    QString kdf = QStringLiteral("pbkdf2-sha256");
    int iterations = 0;
};

inline constexpr int kDefaultPasswordIterations = 210'000;
inline constexpr int kPasswordSaltBytes = 16;
inline constexpr int kPasswordKeyBytes = 32;

std::optional<PasswordHash> hashPassword(
    const QString& password,
    int iterations = kDefaultPasswordIterations,
    QString* error = nullptr);

bool verifyPassword(const QString& password,
                    const QString& hashBase64,
                    const QString& saltBase64,
                    int iterations);

} // namespace icq::server
