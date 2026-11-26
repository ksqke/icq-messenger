#include "icq/server/auth_service.h"

#include "icq/limits.h"
#include "icq/server/database.h"
#include "icq/server/session_manager.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <QRandomGenerator>
#include <QSqlError>
#include <QSqlQuery>

namespace icq::server {

namespace {

constexpr qint64 kMinUin = 100'000;
constexpr qint64 kMaxUin = 999'999'999;
constexpr int kUinAttempts = 20;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

quint32 randomUin()
{
    return QRandomGenerator::system()->bounded(
        static_cast<quint32>(kMinUin),
        static_cast<quint32>(kMaxUin) + 1u);
}

AuthResult makeError(ErrorCode code, const QString& message)
{
    AuthResult result;
    result.ok = false;
    result.code = code;
    result.message = message;
    return result;
}

QJsonObject limitsObject()
{
    QJsonObject limits;
    limits.insert(QStringLiteral("max_frame"),
                  static_cast<double>(icq::limits::kMaxFrameSize));
    limits.insert(QStringLiteral("max_body"),
                  icq::limits::kMaxBodyBytes);
    limits.insert(QStringLiteral("max_file_size"),
                  static_cast<double>(icq::limits::kMaxFileSize));
    limits.insert(QStringLiteral("chunk_size"),
                  icq::limits::kFileChunkSize);
    limits.insert(QStringLiteral("offline_page"),
                  icq::limits::kOfflinePageSize);
    limits.insert(QStringLiteral("history_page"),
                  icq::limits::kHistoryPageSize);
    return limits;
}

} // namespace

AuthService::AuthService(Database& db, SessionManager& sessions,
                         int passwordIterations)
    : m_db(db)
    , m_sessions(sessions)
    , m_passwordIterations(passwordIterations)
{
}

AuthResult AuthService::registerUser(const QString& nickname,
                                     const QString& password)
{
    const QString trimmedNickname = nickname.trimmed();

    if (trimmedNickname.isEmpty()
        || trimmedNickname.size() > icq::limits::kMaxNicknameLength) {
        return makeError(ErrorCode::ValidationFailed,
                         QStringLiteral("nickname must be 1..%1 characters")
                             .arg(icq::limits::kMaxNicknameLength));
    }
    if (password.size() < 8 || password.size() > 128) {
        return makeError(ErrorCode::ValidationFailed,
                         QStringLiteral("password must be 8..128 characters"));
    }

    QString hashError;
    const auto passwordHash =
        hashPassword(password, m_passwordIterations, &hashError);
    if (!passwordHash) {
        return makeError(ErrorCode::Internal, hashError);
    }

    const qint64 createdAt = nowMs();
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "INSERT OR IGNORE INTO users "
        "(uin, password_hash, salt, kdf, kdf_iterations, nickname, "
        " created_at, last_status) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, 'offline')"));

    for (int attempt = 0; attempt < kUinAttempts; ++attempt) {
        const quint32 uin = randomUin();

        query.bindValue(0, static_cast<qint64>(uin));
        query.bindValue(1, passwordHash->hashBase64);
        query.bindValue(2, passwordHash->saltBase64);
        query.bindValue(3, passwordHash->kdf);
        query.bindValue(4, passwordHash->iterations);
        query.bindValue(5, trimmedNickname);
        query.bindValue(6, createdAt);

        if (!query.exec()) {
            return makeError(ErrorCode::Internal,
                             QStringLiteral("cannot create user: %1")
                                 .arg(query.lastError().text()));
        }

        if (query.numRowsAffected() == 1) {
            AuthResult result;
            result.ok = true;
            result.payload.insert(QStringLiteral("uin"),
                                  static_cast<double>(uin));
            result.payload.insert(QStringLiteral("nickname"), trimmedNickname);
            result.payload.insert(QStringLiteral("created_at"),
                                  static_cast<double>(createdAt));
            return result;
        }

        // UIN уже занят: пробуем следующий.
    }

    return makeError(ErrorCode::Internal,
                     QStringLiteral("cannot allocate a unique UIN"));
}

AuthResult AuthService::login(qint64 uin, const QString& password,
                              ClientConnection* connection)
{
    if (uin < kMinUin || uin > kMaxUin || password.isEmpty()) {
        return makeError(ErrorCode::AuthFailed,
                         QStringLiteral("invalid UIN or password"));
    }

    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT id, uin, password_hash, salt, kdf_iterations, nickname, "
        "       created_at, last_seen "
        "FROM users WHERE uin = ?"));
    query.addBindValue(uin);

    if (!query.exec()) {
        return makeError(ErrorCode::Internal,
                         QStringLiteral("cannot read user: %1")
                             .arg(query.lastError().text()));
    }
    if (!query.next()) {
        return makeError(ErrorCode::AuthFailed,
                         QStringLiteral("invalid UIN or password"));
    }

    const qint64 userId = query.value(0).toLongLong();
    const QString storedHash = query.value(2).toString();
    const QString storedSalt = query.value(3).toString();
    const int iterations = query.value(4).toInt();
    const QString nickname = query.value(5).toString();
    const qint64 createdAt = query.value(6).toLongLong();

    if (!verifyPassword(password, storedHash, storedSalt, iterations)) {
        return makeError(ErrorCode::AuthFailed,
                         QStringLiteral("invalid UIN or password"));
    }

    const qint64 now = nowMs();

    Session session;
    session.userId = userId;
    session.uin = uin;
    session.connection = connection;
    session.status = QStringLiteral("online");
    session.connectedAt = now;
    session.lastActivity = now;

    ClientConnection* replaced = m_sessions.add(session);

    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE users SET last_status = 'online', last_seen = ? WHERE id = ?"));
    update.addBindValue(now);
    update.addBindValue(userId);
    if (!update.exec()) {
        m_sessions.remove(userId, connection);
        return makeError(ErrorCode::Internal,
                         QStringLiteral("cannot update user session: %1")
                             .arg(update.lastError().text()));
    }

    QJsonObject profileObject;
    profileObject.insert(QStringLiteral("uin"),
                         static_cast<double>(uin));
    profileObject.insert(QStringLiteral("nickname"), nickname);
    profileObject.insert(QStringLiteral("status"), QStringLiteral("online"));
    profileObject.insert(QStringLiteral("created_at"),
                         static_cast<double>(createdAt));
    profileObject.insert(QStringLiteral("last_seen"),
                         static_cast<double>(now));

    AuthResult result;
    result.ok = true;
    result.userId = userId;
    result.uin = uin;
    result.replaced = replaced;
    result.payload.insert(QStringLiteral("profile"), profileObject);
    result.payload.insert(QStringLiteral("contacts"), contacts(userId));
    result.payload.insert(QStringLiteral("offline_count"),
                          static_cast<double>(offlineCount(userId)));
    result.payload.insert(QStringLiteral("server_time"),
                          static_cast<double>(now));
    result.payload.insert(QStringLiteral("limits"), limitsObject());
    return result;
}

void AuthService::logout(qint64 userId, ClientConnection* connection)
{
    const Session* session = m_sessions.find(userId);
    if (!session || session->connection != connection) {
        return;
    }

    m_sessions.remove(userId, connection);

    QSqlQuery update(m_db.connection());
    update.prepare(QStringLiteral(
        "UPDATE users SET last_status = 'offline', last_seen = ? WHERE id = ?"));
    update.addBindValue(nowMs());
    update.addBindValue(userId);
    update.exec();
}

QJsonObject AuthService::profile(qint64 userId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT uin, nickname, created_at, last_seen FROM users WHERE id = ?"));
    query.addBindValue(userId);

    QJsonObject result;
    if (!query.exec() || !query.next()) {
        return result;
    }

    const Session* session = m_sessions.find(userId);
    const QString status = session ? session->status
                                   : QStringLiteral("offline");

    result.insert(QStringLiteral("uin"),
                  static_cast<double>(query.value(0).toLongLong()));
    result.insert(QStringLiteral("nickname"), query.value(1).toString());
    result.insert(QStringLiteral("status"), status);
    result.insert(QStringLiteral("created_at"),
                  static_cast<double>(query.value(2).toLongLong()));
    if (query.value(3).isNull()) {
        result.insert(QStringLiteral("last_seen"), QJsonValue::Null);
    } else {
        result.insert(QStringLiteral("last_seen"),
                      static_cast<double>(query.value(3).toLongLong()));
    }
    return result;
}

QJsonArray AuthService::contacts(qint64 userId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT u.id, u.uin, u.nickname, c.alias, u.last_seen, "
        "       CASE WHEN b1.owner_id IS NULL THEN 0 ELSE 1 END, "
        "       CASE WHEN b2.owner_id IS NULL THEN 0 ELSE 1 END "
        "FROM contacts c "
        "JOIN users u ON u.id = c.contact_id "
        "LEFT JOIN blocks b1 "
        "  ON b1.owner_id = c.owner_id AND b1.blocked_id = c.contact_id "
        "LEFT JOIN blocks b2 "
        "  ON b2.owner_id = c.contact_id AND b2.blocked_id = c.owner_id "
        "WHERE c.owner_id = ? "
        "ORDER BY u.nickname COLLATE NOCASE"));
    query.addBindValue(userId);

    QJsonArray array;
    if (!query.exec()) {
        return array;
    }

    while (query.next()) {
        const qint64 contactId = query.value(0).toLongLong();
        const bool blockedByMe = query.value(5).toInt() != 0;
        const bool blockedMe = query.value(6).toInt() != 0;
        const bool blocked = blockedByMe || blockedMe;

        QString status = QStringLiteral("offline");
        if (!blocked) {
            const Session* session = m_sessions.find(contactId);
            if (session && session->status != QLatin1String("invisible")) {
                status = session->status;
            }
        }

        QJsonObject contact;
        contact.insert(QStringLiteral("uin"),
                       static_cast<double>(query.value(1).toLongLong()));
        contact.insert(QStringLiteral("nickname"), query.value(2).toString());

        const QString alias = query.value(3).toString();
        if (alias.isEmpty()) {
            contact.insert(QStringLiteral("alias"), QJsonValue::Null);
        } else {
            contact.insert(QStringLiteral("alias"), alias);
        }

        contact.insert(QStringLiteral("status"), status);
        if (blocked || query.value(4).isNull()) {
            contact.insert(QStringLiteral("last_seen"), QJsonValue::Null);
        } else {
            contact.insert(QStringLiteral("last_seen"),
                           static_cast<double>(query.value(4).toLongLong()));
        }
        contact.insert(QStringLiteral("is_blocked"), blockedByMe);
        array.append(contact);
    }

    return array;
}

qint64 AuthService::offlineCount(qint64 userId) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM messages "
        "WHERE receiver_id = ? AND delivered_at IS NULL"));
    query.addBindValue(userId);

    if (!query.exec() || !query.next()) {
        return 0;
    }
    return query.value(0).toLongLong();
}

} // namespace icq::server
