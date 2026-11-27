#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include "icq/server/config.h"

class QTcpServer;
class QTimer;

namespace icq::server {

class AuthService;
class ClientConnection;
class Database;
class Dispatcher;
class FileService;
class PresenceService;
class SessionManager;

class Server : public QObject
{
    Q_OBJECT

public:
    Server(ServerConfig config, Database& db, SessionManager& sessions,
           AuthService& auth, PresenceService& presence, FileService& files,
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
    void onFileCleanup();

private:
    ServerConfig m_config;
    Database& m_db;
    SessionManager& m_sessions;
    AuthService& m_auth;
    PresenceService& m_presence;
    FileService& m_files;
    Dispatcher& m_dispatcher;

    QTcpServer* m_server = nullptr;
    QList<ClientConnection*> m_connections;
    QTimer* m_heartbeatTimer = nullptr;
    QTimer* m_cleanupTimer = nullptr;
    QString m_error;
};

} // namespace icq::server
