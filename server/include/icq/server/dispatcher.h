#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

namespace icq::server {

class AuthService;
class ClientConnection;
class Database;
class SessionManager;

class Dispatcher : public QObject
{
    Q_OBJECT

public:
    Dispatcher(Database& db, AuthService& auth, SessionManager& sessions,
               QObject* parent = nullptr);

    void dispatch(ClientConnection* connection, const QJsonObject& frame);

private:
    void handleRequest(ClientConnection* connection, quint64 id,
                       const QString& method, const QJsonObject& payload);

    Database& m_db;
    AuthService& m_auth;
    SessionManager& m_sessions;
};

} // namespace icq::server
