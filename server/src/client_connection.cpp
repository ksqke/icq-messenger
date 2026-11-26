#include "icq/server/client_connection.h"

#include "icq/server/dispatcher.h"

#include <QAbstractSocket>
#include <QDateTime>
#include <QDebug>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTimer>

namespace icq::server {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

ClientConnection::ClientConnection(QTcpSocket* socket, Dispatcher* dispatcher,
                                   bool tlsEnabled, QObject* parent)
    : QObject(parent)
    , m_socket(socket)
    , m_dispatcher(dispatcher)
    , m_tlsEnabled(tlsEnabled)
    , m_secure(!tlsEnabled)
    , m_lastActivity(nowMs())
{
    Q_ASSERT(m_socket);
    m_socket->setParent(this);

    connect(m_socket, &QTcpSocket::readyRead,
            this, &ClientConnection::onReadyRead);
    connect(m_socket, &QTcpSocket::disconnected,
            this, &ClientConnection::onDisconnected);
    connect(m_socket, &QTcpSocket::errorOccurred,
            this, [this](QAbstractSocket::SocketError) {
                qWarning().noquote()
                    << "socket error" << peerAddress()
                    << m_socket->errorString();
            });

    if (auto* sslSocket = qobject_cast<QSslSocket*>(m_socket)) {
        connect(sslSocket, &QSslSocket::encrypted,
                this, &ClientConnection::onEncrypted);
        connect(sslSocket, &QSslSocket::sslErrors,
                this, &ClientConnection::onSslErrors);
        m_secure = sslSocket->isEncrypted();
    }

    if (m_tlsEnabled && !m_secure) {
        QTimer::singleShot(10'000, this, [this] {
            if (!m_secure) {
                qWarning().noquote()
                    << "TLS handshake timeout for" << peerAddress();
                abort();
            }
        });
    }
}

ClientConnection::~ClientConnection() = default;

QTcpSocket* ClientConnection::socket() const
{
    return m_socket;
}

bool ClientConnection::isAuthenticated() const
{
    return m_userId > 0;
}

qint64 ClientConnection::userId() const
{
    return m_userId;
}

qint64 ClientConnection::uin() const
{
    return m_uin;
}

QString ClientConnection::status() const
{
    return m_status;
}

void ClientConnection::bindSession(qint64 userId, qint64 uin,
                                   const QString& status)
{
    m_userId = userId;
    m_uin = uin;
    m_status = status;
}

void ClientConnection::clearSession()
{
    m_userId = 0;
    m_uin = 0;
    m_status.clear();
}

void ClientConnection::send(const QJsonObject& frame)
{
    QString error;
    const auto encoded = ProtocolCodec::encode(frame, &error);
    if (!encoded) {
        qWarning().noquote()
            << "cannot encode frame for" << peerAddress() << ":" << error;
        abort();
        return;
    }

    m_socket->write(*encoded);
}

void ClientConnection::sendResponse(quint64 id, const QJsonObject& payload)
{
    send(makeResponse(id, payload));
}

void ClientConnection::sendError(quint64 id, ErrorCode code,
                                 const QString& message)
{
    send(makeErrorResponse(id, code, message));
}

void ClientConnection::sendEvent(const QString& event,
                                 const QJsonObject& payload)
{
    send(makeEvent(event, payload));
}

void ClientConnection::closeAfterFlush()
{
    m_socket->disconnectFromHost();
}

void ClientConnection::abort()
{
    m_socket->abort();
}

QString ClientConnection::peerAddress() const
{
    if (!m_socket) {
        return QStringLiteral("<null>");
    }
    return QStringLiteral("%1:%2")
        .arg(m_socket->peerAddress().toString())
        .arg(m_socket->peerPort());
}

qint64 ClientConnection::lastActivity() const
{
    return m_lastActivity;
}

void ClientConnection::touch()
{
    m_lastActivity = nowMs();
}

void ClientConnection::onReadyRead()
{
    if (m_tlsEnabled && !m_secure) {
        return;
    }

    m_codec.append(m_socket->readAll());
    processBuffer();
}

void ClientConnection::onDisconnected()
{
    emit disconnected(this);
}

void ClientConnection::onEncrypted()
{
    m_secure = true;
    onReadyRead();
}

void ClientConnection::onSslErrors(const QList<QSslError>& errors)
{
    for (const QSslError& error : errors) {
        qWarning().noquote()
            << "TLS error for" << peerAddress() << ":" << error.errorString();
    }
    abort();
}

void ClientConnection::processBuffer()
{
    for (;;) {
        const FrameResult result = m_codec.nextFrame();

        if (result.status == FrameResult::Status::NeedMoreData) {
            return;
        }

        if (result.status == FrameResult::Status::Error) {
            qWarning().noquote()
                << "protocol error from" << peerAddress() << ":"
                << result.error;
            abort();
            return;
        }

        touch();
        if (m_dispatcher) {
            m_dispatcher->dispatch(this, result.frame);
        }

        if (m_socket->state() != QAbstractSocket::ConnectedState) {
            return;
        }
    }
}

} // namespace icq::server
