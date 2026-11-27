#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "icq/server/service_result.h"
#include "icq/server/user_repository.h"

namespace icq::server {

class Database;
class SessionManager;

class ContactService
{
public:
    ContactService(Database& db, SessionManager& sessions, UserRepository& users);

    ServiceResult add(qint64 ownerId, qint64 contactUin, const QString& alias);
    ServiceResult remove(qint64 ownerId, qint64 contactUin);
    ServiceResult rename(qint64 ownerId, qint64 contactUin, const QString& alias);
    ServiceResult block(qint64 ownerId, qint64 targetUin);
    ServiceResult unblock(qint64 ownerId, qint64 targetUin);

    QJsonArray list(qint64 ownerId) const;
    QJsonObject buildContact(qint64 ownerId, const UserRecord& contact) const;

    bool isContact(qint64 ownerId, qint64 contactId) const;
    bool isBlocked(qint64 a, qint64 b) const;

    // Все пользователи, у которых contactId есть в списке контактов.
    QList<qint64> ownersOf(qint64 contactId) const;

    // Статус, который ownerId вправе видеть у contactId.
    QString visibleStatus(qint64 ownerId, qint64 contactId) const;

private:
    QString aliasOf(qint64 ownerId, qint64 contactId) const;
    QString statusOfContact(qint64 ownerId, qint64 contactId,
                            bool blocked) const;

    Database& m_db;
    SessionManager& m_sessions;
    UserRepository& m_users;
};

} // namespace icq::server
