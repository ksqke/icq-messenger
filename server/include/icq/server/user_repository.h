#pragma once

#include <QString>

#include <optional>

namespace icq::server {

class Database;

struct UserRecord {
    qint64 id = 0;
    qint64 uin = 0;
    QString nickname;
    qint64 createdAt = 0;
    std::optional<qint64> lastSeen;
    QString lastStatus;
};

class UserRepository
{
public:
    explicit UserRepository(Database& db);

    std::optional<UserRecord> byId(qint64 id) const;
    std::optional<UserRecord> byUin(qint64 uin) const;

private:
    Database& m_db;
};

} // namespace icq::server
