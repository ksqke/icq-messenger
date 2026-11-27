#include "icq/server/user_repository.h"

#include "icq/server/database.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace icq::server {

namespace {

std::optional<UserRecord> readUser(QSqlQuery& query)
{
    if (!query.next()) {
        return std::nullopt;
    }

    UserRecord user;
    user.id = query.value(0).toLongLong();
    user.uin = query.value(1).toLongLong();
    user.nickname = query.value(2).toString();
    user.createdAt = query.value(3).toLongLong();
    if (!query.value(4).isNull()) {
        user.lastSeen = query.value(4).toLongLong();
    }
    user.lastStatus = query.value(5).toString();
    return user;
}

} // namespace

UserRepository::UserRepository(Database& db)
    : m_db(db)
{
}

std::optional<UserRecord> UserRepository::byId(qint64 id) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT id, uin, nickname, created_at, last_seen, last_status "
        "FROM users WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        return std::nullopt;
    }
    return readUser(query);
}

std::optional<UserRecord> UserRepository::byUin(qint64 uin) const
{
    QSqlQuery query(m_db.connection());
    query.prepare(QStringLiteral(
        "SELECT id, uin, nickname, created_at, last_seen, last_status "
        "FROM users WHERE uin = ?"));
    query.addBindValue(uin);
    if (!query.exec()) {
        return std::nullopt;
    }
    return readUser(query);
}

} // namespace icq::server
