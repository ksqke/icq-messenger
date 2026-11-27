#include "icq/server/server.h"

#include "icq/limits.h"
#include "icq/server/auth_service.h"
#include "icq/server/client_connection.h"
#include "icq/server/database.h"
#include "icq/server/dispatcher.h"
#include "icq/server/presence_service.h"
#include "icq/server/session_manager.h"

#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QHostAddress>
#include <QSqlQuery>
#include <QSslCertificate>
#include <QSslError>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTcpServer>
#include <QTimer>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

Server::Server(ServerConfig config, Database& db, SessionManager& sessions,
               AuthService& auth, PresenceService& presence,
               Dispatcher& dispatcher, QObject* parent)
    : QObject(parent)
    , m_config(std::move(config))
    , m_db(db)
    , m_sessions(sessions)
    , m_auth(auth)
    , m_presence(presence)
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

    if (m_config.tls.enabled && !configureTls(error)) {
        return false;
    }

    if (m_config.tls.enabled) {
        auto* sslServer = new QSslServer(this);
        sslServer->setSslConfiguration(m_sslConfig);
        sslServer->setHandshakeTimeout(m_config.tls.handshakeTimeoutMs);
        connect(sslServer, &QSslServer::sslErrors, this,
                [](QSslSocket* socket, const QList<QSslError>& errors) {
                    for (const QSslError& sslError : errors) {
                        qWarning().noquote()
                            << "TLS handshake error:" << sslError.errorString();
                    }
                    if (socket) {
                        socket->abort();
                    }
                });
        m_server = sslServer;
    } else {
        m_server = new QTcpServer(this);
    }

    // newConnection() срабатывает на голое TCP-подключение, а у QSslServer
    // сокет попадает в очередь только после завершения TLS-handshake.
    // pendingConnectionAvailable() одинаково работает для обоих серверов.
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

bool Server::configureTls(QString* error)
{
    const QList<QSslCertificate> certificates =
        QSslCertificate::fromPath(m_config.tls.certPath, QSsl::Pem);
    if (certificates.isEmpty()) {
        m_error = QStringLiteral("cannot load TLS certificate: %1")
                      .arg(m_config.tls.certPath);
        if (error) {
            *error = m_error;
        }
        return false;
    }

    QFile keyFile(m_config.tls.keyPath);
    if (!keyFile.open(QIODevice::ReadOnly)) {
        m_error = QStringLiteral("cannot open TLS key %1: %2")
                      .arg(m_config.tls.keyPath, keyFile.errorString());
        if (error) {
            *error = m_error;
        }
        return false;
    }

    const QSslKey key(&keyFile, QSsl::Rsa, QSsl::Pem);
    if (key.isNull()) {
        m_error = QStringLiteral("cannot load TLS key: %1")
                      .arg(m_config.tls.keyPath);
        if (error) {
            *error = m_error;
        }
        return false;
    }

    m_sslConfig = QSslConfiguration::defaultConfiguration();
    m_sslConfig.setLocalCertificate(certificates.first());
    m_sslConfig.setPrivateKey(key);
    m_sslConfig.setProtocol(QSsl::TlsV1_2OrLater);
    m_sslConfig.setPeerVerifyMode(QSslSocket::VerifyNone);
    return true;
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

        auto* connection = new ClientConnection(
            socket, &m_dispatcher, m_config.tls.enabled, this);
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
