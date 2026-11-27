#pragma once

#include <QJsonObject>
#include <QString>

#include "icq/errors.h"
#include "icq/server/password.h"

namespace icq::server {

class ClientConnection;
class ContactService;
class Database;
class PresenceService;
class SessionManager;

struct AuthResult {
    bool ok = false;
    ErrorCode code = ErrorCode::Internal;
    QString message;
    QJsonObject payload;
    qint64 userId = 0;
    qint64 uin = 0;
    ClientConnection* replaced = nullptr;
};

class AuthService
{
public:
    AuthService(Database& db, SessionManager& sessions,
                ContactService& contacts, PresenceService& presence,
                int passwordIterations = kDefaultPasswordIterations);

    AuthResult registerUser(const QString& nickname, const QString& password);
    AuthResult login(qint64 uin, const QString& password,
                     ClientConnection* connection);
    void logout(qint64 userId, ClientConnection* connection);

    QJsonObject profile(qint64 userId) const;
    qint64 offlineCount(qint64 userId) const;

private:
    Database& m_db;
    SessionManager& m_sessions;
    ContactService& m_contacts;
    PresenceService& m_presence;
    int m_passwordIterations;
};

} // namespace icq::server
