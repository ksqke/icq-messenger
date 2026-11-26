#include "icq/server/password.h"

#include <QCryptographicHash>
#include <QPasswordDigestor>
#include <QRandomGenerator>

namespace icq::server {

namespace {

QByteArray randomBytes(int count)
{
    QByteArray bytes(count, '\0');
    auto* generator = QRandomGenerator::system();
    for (int i = 0; i < count; ++i) {
        bytes[i] = static_cast<char>(generator->bounded(256));
    }
    return bytes;
}

bool constantTimeEquals(const QByteArray& left, const QByteArray& right)
{
    if (left.size() != right.size()) {
        return false;
    }

    unsigned char difference = 0;
    for (qsizetype i = 0; i < left.size(); ++i) {
        difference |= static_cast<unsigned char>(left.at(i))
                      ^ static_cast<unsigned char>(right.at(i));
    }
    return difference == 0;
}

} // namespace

std::optional<PasswordHash> hashPassword(const QString& password,
                                         int iterations,
                                         QString* error)
{
    if (password.isEmpty()) {
        if (error) {
            *error = QStringLiteral("password must not be empty");
        }
        return std::nullopt;
    }
    if (iterations <= 0) {
        if (error) {
            *error = QStringLiteral("iterations must be positive");
        }
        return std::nullopt;
    }

    const QByteArray salt = randomBytes(kPasswordSaltBytes);
    const QByteArray derived = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256,
        password.toUtf8(),
        salt,
        iterations,
        kPasswordKeyBytes);

    if (derived.size() != kPasswordKeyBytes) {
        if (error) {
            *error = QStringLiteral("PBKDF2 failed");
        }
        return std::nullopt;
    }

    PasswordHash result;
    result.hashBase64 = QString::fromLatin1(derived.toBase64());
    result.saltBase64 = QString::fromLatin1(salt.toBase64());
    result.iterations = iterations;
    return result;
}

bool verifyPassword(const QString& password,
                    const QString& hashBase64,
                    const QString& saltBase64,
                    int iterations)
{
    if (password.isEmpty() || iterations <= 0) {
        return false;
    }

    const QByteArray expected =
        QByteArray::fromBase64(hashBase64.toLatin1());
    const QByteArray salt = QByteArray::fromBase64(saltBase64.toLatin1());

    if (expected.size() != kPasswordKeyBytes
        || salt.size() != kPasswordSaltBytes) {
        return false;
    }

    const QByteArray actual = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256,
        password.toUtf8(),
        salt,
        iterations,
        kPasswordKeyBytes);

    return constantTimeEquals(expected, actual);
}

} // namespace icq::server
