#include "icq/server/server.h"

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/client_connection.h"
#include "icq/server/database.h"
#include "icq/server/dispatcher.h"
#include "icq/server/file_service.h"
#include "icq/server/presence_service.h"
#include "icq/server/session_manager.h"

#include <QDateTime>
#include <QDebug>
#include <QHostAddress>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

Server::Server(ServerConfig config, Database& db, SessionManager& sessions,
               AuthService& auth, PresenceService& presence, FileService& files,
               Dispatcher& dispatcher, QObject* parent)
    : QObject(parent)
    , m_config(std::move(config))
    , m_db(db)
    , m_sessions(sessions)
    , m_auth(auth)
    , m_presence(presence)
    , m_files(files)
    , m_dispatcher(dispatcher)
{
}

Server::~Server()
{
    stop();
}

bool Server::start(QString* error)
{
    if (m_server) {
        return true;
    }

    m_server = new QTcpServer(this);
    connect(m_server, &QTcpServer::pendingConnectionAvailable,
            this, &Server::onNewConnection);

    QHostAddress address;
    if (m_config.host.isEmpty()
        || m_config.host == QLatin1String("0.0.0.0")) {
        address = QHostAddress::Any;
    } else if (!address.setAddress(m_config.host)) {
        m_error = QStringLiteral("invalid listen address: %1")
                      .arg(m_config.host);
        if (error) {
            *error = m_error;
        }
        delete m_server;
        m_server = nullptr;
        return false;
    }

    if (!m_server->listen(address, m_config.port)) {
        m_error = QStringLiteral("cannot listen on %1:%2: %3")
                      .arg(address.toString())
                      .arg(m_config.port)
                      .arg(m_server->errorString());
        if (error) {
            *error = m_error;
        }
        delete m_server;
        m_server = nullptr;
        return false;
    }

    m_heartbeatTimer = new QTimer(this);
    m_heartbeatTimer->setInterval(icq::limits::kHeartbeatIntervalMs);
    connect(m_heartbeatTimer, &QTimer::timeout,
            this, &Server::onHeartbeat);
    m_heartbeatTimer->start();

    m_cleanupTimer = new QTimer(this);
    m_cleanupTimer->setInterval(icq::limits::kFileCleanupIntervalMs);
    connect(m_cleanupTimer, &QTimer::timeout,
            this, &Server::onFileCleanup);
    m_cleanupTimer->start();

    emit started();
    return true;
}

void Server::stop()
{
    if (m_heartbeatTimer) {
        m_heartbeatTimer->stop();
        m_heartbeatTimer->deleteLater();
        m_heartbeatTimer = nullptr;
    }

    if (m_cleanupTimer) {
        m_cleanupTimer->stop();
        m_cleanupTimer->deleteLater();
        m_cleanupTimer = nullptr;
    }

    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }

    const QList<ClientConnection*> connections = m_connections;
    for (ClientConnection* connection : connections) {
        connection->abort();
    }
    m_connections.clear();
}

quint16 Server::port() const
{
    return m_server ? m_server->serverPort() : 0;
}

QString Server::errorString() const
{
    return m_error;
}

void Server::onNewConnection()
{
    while (m_server && m_server->hasPendingConnections()) {
        QTcpSocket* socket = m_server->nextPendingConnection();
        if (!socket) {
            continue;
        }

        if (m_connections.size() >= m_config.maxConnections) {
            qWarning().noquote()
                << "connection limit reached, rejecting"
                << socket->peerAddress().toString();
            socket->disconnectFromHost();
            socket->deleteLater();
            continue;
        }

        auto* connection =
            new ClientConnection(socket, &m_dispatcher, this);
        connect(connection, &ClientConnection::disconnected,
                this, &Server::onConnectionDisconnected);
        m_connections.append(connection);

        qInfo().noquote()
            << "client connected:" << connection->peerAddress()
            << "total:" << m_connections.size();
    }
}

void Server::onConnectionDisconnected(ClientConnection* connection)
{
    m_connections.removeAll(connection);

    if (connection->isAuthenticated()) {
        const qint64 userId = connection->userId();
        const Session* session = m_sessions.find(userId);

        // Вытесненная сессия не должна помечать новую сессию офлайн.
        if (session && session->connection == connection) {
            m_sessions.remove(userId, connection);

            QSqlQuery update(m_db.connection());
            update.prepare(QStringLiteral(
                "UPDATE users SET last_status = 'offline', last_seen = ? "
                "WHERE id = ?"));
            update.addBindValue(nowMs());
            update.addBindValue(userId);
            update.exec();

            m_presence.notifyStatus(userId);
        }

        qInfo().noquote()
            << "client disconnected: uin" << connection->uin()
            << connection->peerAddress();
    }

    connection->deleteLater();
}

void Server::onFileCleanup()
{
    const int changed = m_files.cleanup();
    if (changed > 0) {
        qInfo() << "file cleanup expired" << changed << "transfer(s)";
    }
}

void Server::onHeartbeat()
{
    const qint64 now = nowMs();
    const QList<ClientConnection*> connections = m_connections;

    for (ClientConnection* connection : connections) {
        if (now - connection->lastActivity()
            > icq::limits::kHeartbeatTimeoutMs) {
            qInfo().noquote()
                << "heartbeat timeout:" << connection->peerAddress();
            connection->abort();
        }
    }
}

} // namespace icq::server
