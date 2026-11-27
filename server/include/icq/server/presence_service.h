#pragma once

#include <QJsonObject>
#include <QString>

#include "icq/server/service_result.h"

namespace icq::server {

class ContactService;
class Database;
class SessionManager;
class UserRepository;

class PresenceService
{
public:
    PresenceService(SessionManager& sessions, Database& db,
                    ContactService& contacts, UserRepository& users);

    ServiceResult setStatus(qint64 userId, const QString& status);

    // Рассылает presence.update всем, у кого userId в контактах.
    void notifyStatus(qint64 userId);

private:
    QJsonObject payloadFor(qint64 userId, const QString& status) const;

    SessionManager& m_sessions;
    Database& m_db;
    ContactService& m_contacts;
    UserRepository& m_users;
};

} // namespace icq::server
