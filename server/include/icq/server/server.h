#pragma once

#include <QList>
#include <QObject>
#include <QSslConfiguration>
#include <QString>

#include "icq/server/config.h"

class QTcpServer;
class QTimer;

namespace icq::server {

class AuthService;
class ClientConnection;
class Database;
class Dispatcher;
class PresenceService;
class SessionManager;

class Server : public QObject
{
    Q_OBJECT

public:
    Server(ServerConfig config, Database& db, SessionManager& sessions,
           AuthService& auth, PresenceService& presence,
           Dispatcher& dispatcher, QObject* parent = nullptr);
    ~Server() override;

    bool start(QString* error = nullptr);
    void stop();

    quint16 port() const;
    QString errorString() const;

signals:
    void started();

private slots:
    void onNewConnection();
    void onConnectionDisconnected(ClientConnection* connection);
    void onHeartbeat();

private:
    bool configureTls(QString* error);

    ServerConfig m_config;
    Database& m_db;
    SessionManager& m_sessions;
    AuthService& m_auth;
    PresenceService& m_presence;
    Dispatcher& m_dispatcher;

    QTcpServer* m_server = nullptr;
    QSslConfiguration m_sslConfig;
    QList<ClientConnection*> m_connections;
    QTimer* m_heartbeatTimer = nullptr;
    QString m_error;
};

} // namespace icq::server
